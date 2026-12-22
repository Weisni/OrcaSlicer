"""Local fault injection on real release API routes and temp stock, no printer."""
from copy import deepcopy
from datetime import datetime,timezone
from http.server import ThreadingHTTPServer
import asyncio,json,socket,tempfile
from pathlib import Path
from threading import Event,Thread
from urllib.error import HTTPError
from urllib.request import Request,urlopen
from uuid import uuid4

from test_release_tracked_rest_http import HERE, MANAGER, STAMP, V1, PREFIX, integration, route_handler
from serve_gui_smoke import seed

JOB = "Local Regaleinlage fault regression"
LIFE = V1 + "/print-jobs"
DELTA = V1 + "/inventory/commands/provider_delta"
LEGACY_DELTA = PREFIX + "/action/provider_delta"

def run(base,store,stalled,release):
    trace=[]
    def req(method,path,expect,body=None,token=MANAGER,timeout=4,fault=None):
        headers={"X-Test-Account":token} if token else {}
        if body is not None: headers["Content-Type"]="application/json"
        if fault is not None: headers["X-Fault"]=fault
        req=Request(base+path,data=None if body is None else json.dumps(body).encode(),
                    headers=headers,method=method)
        try:
            response=urlopen(req,timeout=timeout)
        except HTTPError as error:
            response=error
        except (TimeoutError,socket.timeout):
            assert expect=="timeout",(method,path,expect)
            trace.append((method,path,"simulated timeout"))
            return None
        with response:
            result=json.load(response)
            trace.append((method,path,response.status))
            assert response.status==expect,(method,path,response.status,expect,result)
            return result
    initial=store.snapshot()
    slot=next(s for s in initial["slots"] if s["id"]=="HT1")
    roll=slot["spool_uuid"]
    def stock(snapshot):
        row=next(s for s in snapshot["spools"] if s["uuid"]==roll)
        return row["remaining_mg"],row["reserved_mg"],row["available_mg"]
    def snap():
        return req("GET",V1+"/materials?view=provider",200)
    def create(name,weight):
        job,alloc=str(uuid4()),str(uuid4())
        return job,{"request_key":f"fault-reserve-{job}","revision":snap()["revision"],"changes":[
            {"table":"print_jobs","before":None,"after":dict(id=job,idempotency_key=f"test-{job}",
                job_name=name,printer_id="P2S-simulator",state="reserved",created_at=STAMP,updated_at=STAMP)},
            {"table":"allocations","before":None,"after":dict(id=alloc,job_id=job,spool_id=roll,
             filament_index=0,estimated_weight_mg=weight,actual_weight_mg=None,
             filament_preset_id="Generic PLA @BBL P2S 0.4 nozzle",color_hex="#7B4F38")}]}
    def finish(state,name,percent):
        when=datetime.now(timezone.utc)
        store.observe_printer(state,name,telemetry={"printer_job_id":"dummy-task", "identity_observed_at":when.isoformat(),
           "progress_percent":percent,"progress_observed_at":when.isoformat()},status_reported_at=when,name_reported_at=when)
    def timed_post(path,payload):
        stalled.clear(); release.clear()
        req("POST",path,"timeout",payload,timeout=0.25,fault="stall-after-commit")
        assert stalled.wait(4),"server did not commit and enter injected stall"
    start=(899095,0,899095)
    assert stock(snap())==start
    # Authorization failure must have no partial job, receipt or reservation.
    job,delta=create("401 rejected reservation",19795)
    req("POST",DELTA,401,delta,token=None)
    req("POST",DELTA,403,delta,token="not-a-delegated-quack-user")
    after=store.snapshot()
    assert after["revision"]==initial["revision"] and stock(after)==start
    assert not any(j["uuid"]==job for j in after["jobs"])
    print("401/403 before mutation: no job, receipt, stock change or reservation.")
    with store.connection() as db:
        assert not db.execute("select 1 from operation_receipts where request_key=?",(delta["request_key"],)).fetchone()

    # Authenticated stock reservation commits, but the client never receives the response.
    job,delta=create("Cancel before physical send",19795)
    timed_post(DELTA,delta)
    before_discard=store.snapshot()
    assert stock(before_discard)==(899095,19795,879300)
    # While an original response is stalled, receipt replay can complete using another request.
    replay=req("POST",DELTA,200,delta)
    release.set()
    again=req("POST",LEGACY_DELTA,200,delta)
    assert replay["accepted_revision"]==again["accepted_revision"]==before_discard["revision"]
    assert stock(snap())==(899095,19795,879300)
    native=next(j for j in store.snapshot()["native_bundle"]["tables"]["print_jobs"] if j["id"]==job)
    inverse={"request_key":"fault-cancel","revision":snap()["revision"],"changes":[
        {"table":"print_jobs","before":native,"after":{**native,"state":"discarded",
          "updated_at":"2026-01-02","completed_at":"2026-01-02"}}]}
    timed_post(DELTA,inverse)
    assert stock(snap())==start
    revised=req("POST",DELTA,200,inverse)
    release.set()
    assert revised["accepted_revision"]==req("POST",LEGACY_DELTA,200,inverse)["accepted_revision"]
    assert stock(snap())==start and next(j for j in store.snapshot()["jobs"] if j["uuid"]==job)["state"]=="discarded"
    with store.connection() as db:
        assert not db.execute("select 1 from provider_dispatch").fetchone()
        assert not db.execute("select 1 from events where kind='job_settlement'").fetchone()
    print("Cancel before send: reserve ack timeout + release ack timeout replayed; 1 discarded attempt, 0 reservation, 0 consumption, 0 physical dispatch.")

    # Another reservation advances the global revision, but same-row CAS still applies.
    j1,d1=create("CAS target 1",100)
    req("POST",DELTA,200,d1)
    def row(j):
        return next(r for r in store.snapshot()["native_bundle"]["tables"]["print_jobs"] if r["id"]==j)
    def discard(j,k):
        r=row(j)
        return {"request_key":k,"revision":snap()["revision"],"changes":[
            {"table":"print_jobs","before":r,"after":{**r,"state":"discarded","completed_at":r["updated_at"]}}]}
    older=discard(j1,"cas-unchanged-row")
    j2,d2=create("Unrelated job",100)
    req("POST",DELTA,200,d2)
    assert snap()["revision"]>older["revision"]
    req("POST",DELTA,200,older)
    req("POST",DELTA,200,discard(j2,"discard-unrelated-fixture"))
    assert stock(snap())==start
    # Another writer edits the reserved attempt without starting it. The original
    # inverse fails row CAS; replacing its key/body after the rejection succeeds.
    j1,d1=create("CAS target 2",100)
    req("POST",DELTA,200,d1)
    stale=discard(j1,"cas-changed-row")
    original=row(j1)
    req("POST",DELTA,200,{"request_key":"cas-touch-target","revision":snap()["revision"],"changes":[
        {"table":"print_jobs","before":original,"after":{**original,"project_path":"\\demo\\parallel.3mf"}}]})
    conflict=req("POST",DELTA,409,stale)
    assert conflict["error"]=="Selected provider row changed; refresh before editing"
    assert stock(snap())==(899095,100,898995)
    with store.connection() as db:
        assert not db.execute("select 1 from operation_receipts where request_key=?",(stale["request_key"],)).fetchone()
    refreshed=discard(j1,f"cas-changed-row:r{snap()['revision']}")
    timed_post(DELTA,refreshed)
    assert stock(snap())==start
    replayed=req("POST",DELTA,200,refreshed)
    release.set()
    unrelated_job,unrelated_delta=create("Unrelated change after lost inverse reply",100)
    req("POST",DELTA,200,unrelated_delta)
    assert replayed["accepted_revision"]==req("POST",DELTA,200,refreshed)["accepted_revision"]
    req("POST",DELTA,200,discard(unrelated_job,"discard-after-replay"))
    assert stock(snap())==start
    print("CAS: unrelated revision accepted; same-row 409 rejected without receipt; refreshed inverse committed, lost ACK replayed after another revision.")
    # Ambiguous send acknowledgement retries must not dispatch twice or book twice.
    job,delta=create(JOB,19795)
    req("POST",DELTA,200,delta)
    bindings=[dict(filament_index=0,spool_uuid=roll,slot="HT1",revision=slot["revision"])]
    def transition(command,payload,expect=200,user=MANAGER):
        path=f"{LIFE}/{job}/transitions/{command}"
        return req("POST",path,expect,{"request_key":f"fault-{command}","response":"provider","data":payload},token=user)
    prep={"printer_id":"P2S-simulator","print_name":JOB,"allocations":bindings}
    transition("prepare_print",prep,401,user=None)
    assert transition("prepare_print",prep)["provider_job"]["status"]=="prepared"
    accepted={"request_key":"fault-dispatch_result","response":"provider","data":{"outcome":"accepted"}}
    path=f"{LIFE}/{job}/transitions/dispatch_result"
    timed_post(path,accepted)
    assert req("POST",path,200,accepted)["provider_job"]["status"]=="accepted"
    release.set()
    finish("running",JOB,1)
    finish("finish",JOB,100)
    revision=store.snapshot()["revision"]
    finish("finish",JOB,100)
    assert store.snapshot()["revision"]==revision
    assert stock(snap())==(879300,0,879300)
    canonical=store.snapshot()
    projected=[r for r in canonical["native_bundle"]["tables"]["stock_events"] if r["event_type"]=="consumption"]
    assert len(projected)==1 and projected[0]["job_id"]==job and projected[0]["delta_mg"]==-19795
    with store.connection() as db:
        assert db.execute("select count(*) from provider_dispatch").fetchone()[0]==1
        assert db.execute("select count(*) from events where kind='job_settlement'").fetchone()[0]==1
        assert db.execute("PRAGMA integrity_check").fetchone()[0]=="ok"
    print("Dispatch ack timeout retried by original key: one intent, duplicate FINISH produces one -19.795 g row, zero reservation, integrity OK.")
    print(json.dumps(trace, indent=2))

if __name__=="__main__":
    with tempfile.TemporaryDirectory(prefix="fault-sim-") as directory:
        root=Path(directory);(root/".storage").mkdir()
        views=[];store=asyncio.run(integration(root,views));seed(store)
        Original=route_handler(views)
        stalled,release=Event(),Event()
        class Fault(Original):
            def send_response(self,status,message=None):
                if self.headers.get("X-Fault")=="stall-after-commit":
                    assert status==200,status
                    stalled.set()
                    assert release.wait(5),"test never released stalled response"
                super().send_response(status,message)
            def request(self):
                try:
                    super().request()
                except (ConnectionAbortedError,ConnectionResetError,BrokenPipeError):
                    if self.headers.get("X-Fault")!="stall-after-commit":
                        raise
            do_GET=do_POST=request
        with ThreadingHTTPServer(("127.0.0.1",0),Fault) as server:
            listener=Thread(target=server.serve_forever,daemon=True);listener.start()
            try:
                run(f"http://127.0.0.1:{server.server_port}",store,stalled,release)
            finally:
                release.set(); server.shutdown(); listener.join()
