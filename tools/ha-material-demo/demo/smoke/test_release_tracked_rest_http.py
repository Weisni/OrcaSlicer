"""Isolated black-box REST/legacy test against the exact deployed candidate modules."""
import asyncio
from copy import deepcopy
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import re
import sys
import tempfile
from threading import Thread
from types import ModuleType, SimpleNamespace
from urllib.error import HTTPError
from urllib.parse import parse_qs, urlsplit
from urllib.request import Request, urlopen
from unittest.mock import patch
from uuid import uuid4

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
from custom_components.quack_materials import async_setup
from custom_components.quack_materials.store import Store
from custom_components.quack_materials.native_bridge import TABLES

PREFIX = "/api/quack_materials"
V1 = PREFIX + "/v1"
MANAGER = "simulated-quack-inventory"
ADMIN = "simulated-admin"
STAMP = "2026-01-01"
JOB = "Simulated Regaleinlage"


class View:
    def json(self,data,status_code=200):
        return status_code,data


async def integration(root, views):
    async def execute(fn,*args):
        return fn(*args)
    async def register_static(paths):
        pass
    hass=SimpleNamespace(
        data={},config=SimpleNamespace(path=lambda *parts:str(root.joinpath(*parts))),
        states=SimpleNamespace(async_set=lambda *args:None),
        http=SimpleNamespace(register_view=views.append,async_register_static_paths=register_static),
        async_add_executor_job=execute,
        bus=SimpleNamespace(async_listen_once=lambda *args:None),
    )
    notifications = SimpleNamespace(async_create=lambda *args, **kwargs: None, async_dismiss=lambda *args: None)
    sys.modules["homeassistant.exceptions"] = SimpleNamespace(HomeAssistantError=RuntimeError)
    sys.modules["homeassistant.components"] = SimpleNamespace(persistent_notification=notifications)
    sys.modules["homeassistant.components.persistent_notification"] = notifications
    modules={
        "homeassistant":ModuleType("homeassistant"),
        "homeassistant.components":ModuleType("homeassistant.components"),
        "homeassistant.components.frontend":SimpleNamespace(add_extra_js_url=lambda *args:None),
        "homeassistant.components.http":SimpleNamespace(HomeAssistantView=View,StaticPathConfig=lambda *args:args),
        "homeassistant.helpers":ModuleType("homeassistant.helpers"),
        "homeassistant.helpers.event":SimpleNamespace(
            async_track_time_interval=lambda *args:None,async_track_state_change_event=lambda *args:None),
    }
    settings={"mode":"release","database":"quack_material_inventory.sqlite3","nfc_enabled":False,
              "allowed_sync_users":[MANAGER],"provider_printer_id":"P2S-simulator"}
    with patch.dict(sys.modules,modules):
        assert await async_setup(hass,{"quack_materials":settings})
    return hass.data["quack_materials"]


def route_handler(views):
    routes=[]
    for view in views:
        for path in (view.url,*getattr(view,"extra_urls",())):
            for method in ("get","post"):
                fn=getattr(view,method,None)
                if fn:
                    assert view.requires_auth, (method,path)
                    pattern=re.compile(re.sub(r"\{(\w+)\}",r"(?P<\1>[^/]+)",path))
                    routes.append((method.upper(),pattern,fn))
    class Handler(BaseHTTPRequestHandler):
        def log_message(self,*_):
            pass
        def request(self):
            path=urlsplit(self.path)
            for verb,pattern,fn in routes:
                identity=pattern.fullmatch(path.path)
                if self.command==verb and identity:
                    account=self.headers.get("X-Test-Account")
                    if not account:
                        result=(401,{"reason":"No authenticated test account"})
                        break
                    content_length=int(self.headers.get("Content-Length","0"))
                    body=json.loads(self.rfile.read(content_length)) if content_length else None
                    class HARequest(dict):
                        async def json(self):
                            return body
                    req=HARequest(hass_user=SimpleNamespace(id=account,is_admin=account==ADMIN,
                                is_owner=False,is_active=True,system_generated=False))
                    req.query={k:v[-1] for k,v in parse_qs(path.query).items()}
                    req.content_length=content_length
                    result=asyncio.run(fn(req,**identity.groupdict()))
                    break
            else:
                result=(404,{"reason":"No route"})
            status, response=result
            raw=json.dumps(response).encode()
            self.send_response(status)
            self.send_header("Content-Type","application/json")
            self.send_header("Content-Length",str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)
        do_GET=do_POST=request
    print(f"Registered {len(routes)} protected HTTP verb/path pairs from exact build.")
    return Handler


def matrix(base,store,material_slot="HT1"):
    def req(method,path,expect,account=MANAGER,body=None):
        headers={"X-Test-Account":account} if account else {}
        if body is not None:
            headers["Content-Type"]="application/json"
        request=Request(base+path,data=None if body is None else json.dumps(body).encode(),
                        headers=headers,method=method)
        try:
            response=urlopen(request,timeout=10)
        except HTTPError as e:
            response=e
        with response:
            result=json.load(response)
            assert response.status==expect,(method,path,response.status,expect,result)
            return result
    def incoming(amount, stamp, spool, name=JOB):
        job,alloc=str(uuid4()),str(uuid4())
        before=store.snapshot()
        delta={"request_key":"reserve-"+job,"revision":before["revision"],"changes":[
             {"table":"print_jobs","before":None,"after":dict(id=job,idempotency_key="demo-"+job,
                 job_name=name,printer_id="P2S-simulator",state="reserved",created_at=stamp,updated_at=stamp)},
             {"table":"allocations","before":None,"after":dict(id=alloc,job_id=job,spool_id=spool,
                 filament_index=0,estimated_weight_mg=amount,actual_weight_mg=None,
                 filament_preset_id="PLA exact",color_hex="#B87333")}]}
        return job,delta
    def balances(s,seq):
        r=next(r for r in s["spools"] if r["uuid"]==seq)
        return r["remaining_mg"],r["reserved_mg"],r["available_mg"]
    def read(prefix=V1):
        query = "/materials?view=provider"
        if material_slot == "B2":
            query += "&slot_topology=ams"
        return req("GET",prefix+query,200)
    def transition(job,name,data,expected=200,key=None):
        return req("POST",V1+f"/print-jobs/{job}/transitions/{name}",expected,
                   body={"request_key":key or f"{job}-{name}","response":"provider","data":data})
    def assert_no_changes(before, spool, tracked_job=None):
        after=store.snapshot()
        assert before["revision"]==after["revision"]
        assert balances(before,spool)==balances(after,spool)
        if tracked_job is not None:
            assert not any(j["uuid"]==tracked_job for j in after["jobs"])
    endpoints={"/reserve":V1+"/inventory/commands/provider_delta","/legacy_reserve":PREFIX+"/action/provider_delta"}
    roll=str(uuid4())
    tables={t:[] for t in TABLES}
    tables["spools"]=[dict(id=roll,name="Dummy Copper Filled",manufacturer="TEST",material_type="PLA",
        filament_preset_id="PLA exact",color_hex="#B87333",diameter_mm=1.75,density_g_cm3=1.24,
        nominal_capacity_mg=1000000,status="active",warning_mode="none",warning_value=0,
        material_price_per_kg_micros=20000000,price_currency="EUR",created_at=STAMP,updated_at=STAMP)]
    tables["stock_events"]=[dict(id=str(uuid4()),spool_id=roll,job_id=None,allocation_id=None,event_type="initial",
        delta_mg=899095,balance_after_mg=899095,operation_key="seed",note="",created_at=STAMP)]
    store.sync_native({"revision":store.snapshot()["revision"],"bundle":{"schema_version":8,"tables":tables}})
    a1_roll = None
    if material_slot == "B2":
        from custom_components.quack_materials.ams import AmsTopology
        record = {"device_id":"test-ams-b","slots":{f"B{i}":f"sensor.test_b{i}" for i in range(1,5)}}
        store.set_managed_ams(1,record,store.snapshot()["revision"])
        topology = AmsTopology(None,store,"sensor.test_printer",{}, {1:record})
        probe = {"command":"prepare_print","data":{"allocations":[{"slot":"B2"}]}}
        with patch.object(topology,"detected",return_value={1:record}):
            topology.check_print_bindings(probe)
        from custom_components.quack_materials.store import Conflict
        with patch.object(topology,"detected",return_value={}):
            try:
                topology.check_print_bindings(probe)
            except Conflict:
                pass
            else:
                raise AssertionError("A disconnected second AMS must reject new preparation")
        # A distinguishable spool in bank A must never be selected or debited.
        a1_roll = str(uuid4())
        tables["spools"].append({**tables["spools"][0],"id":a1_roll,"name":"A1 decoy"})
        tables["stock_events"].append({**tables["stock_events"][0],"id":str(uuid4()),
            "spool_id":a1_roll,"operation_key":"seed-a1"})
        store.sync_native({"revision":store.snapshot()["revision"],"bundle":{"schema_version":8,"tables":tables}})
        a1 = next(s for s in store.snapshot()["slots"] if s["id"]=="A1")
        store.assign("A1",a1_roll,a1["revision"])
    slot=next(s for s in store.snapshot()["slots"] if s["id"]==material_slot)
    store.assign(material_slot,roll,slot["revision"])
    before=store.snapshot()
    caps=req("GET",V1+"/capabilities",200)
    assert caps["api_version"]==1 and caps["legacy_routes"]
    if material_slot == "B2":
        base_view=req("GET",V1+"/sync",200)
        assert base_view["snapshot"]["capabilities"]["ams_topology_v1"]
        assert not any(s["id"]=="B2" for s in base_view["snapshot"]["slots"])
        base_cursor=f"generation={base_view['generation']}&revision={base_view['revision']}"
        ams_view=req("GET",V1+"/sync?"+base_cursor+"&slot_topology=ams",200)
        assert ams_view["reset"] and ams_view["generation"] != base_view["generation"]
        assert any(s["id"]=="B2" and s["spool_uuid"]==roll for s in ams_view["snapshot"]["slots"])
        ams_cursor=f"generation={ams_view['generation']}&revision={ams_view['revision']}"
        assert req("GET",V1+"/sync?"+ams_cursor+"&slot_topology=ams",200)["unchanged"]
    assert balances(read(),roll)==balances(read(PREFIX),roll)==(899095,0,899095)
    job,delta=incoming(19023,STAMP,roll)
    req("POST",endpoints["/reserve"],401,None,delta)
    req("POST",endpoints["/reserve"],403,"test-outsider",delta)
    req("POST",endpoints["/reserve"],400,body={**delta,"bad":"field"})
    req("POST",endpoints["/reserve"],409,body={**delta,"revision":before["revision"]+100})
    assert_no_changes(before,roll,job)
    accepted=req("POST",endpoints["/reserve"],200,body=delta)
    assert accepted["accepted"] and accepted["request_key"]==delta["request_key"]
    for path in endpoints.values():
        reply=req("POST",path,200,body=delta)
        assert reply["accepted_revision"]==accepted["accepted_revision"]
    assert balances(read(),roll)==(899095,19023,880072)
    after_reserve=store.snapshot()
    assert len([j for j in after_reserve["jobs"] if j["uuid"]==job])==1
    conflicting=deepcopy(delta)
    conflicting["changes"][1]["after"]["estimated_weight_mg"]+=1
    req("POST",endpoints["/reserve"],409,body=conflicting)
    assert_no_changes(after_reserve,roll)
    shortage_job,too_much=incoming(880073,STAMP,roll,"Real shortage by 1 mg")
    err=req("POST",endpoints["/reserve"],409,body=too_much)
    assert "exceed" in str(err).lower(),err
    assert_no_changes(after_reserve,roll,shortage_job)
    preview=req("POST",V1+"/stock-plans/preview",409,body={"revision":after_reserve["revision"],
                "mode":"tracked","estimated_mg":880073,"primary_spool_uuid":roll})
    assert preview["code"] == "reserved_stock"
    assert_no_changes(after_reserve,roll)
    print("reserve 200; no-token/outsider/bad-body/invalid-revision 401/403/400/409; REST+legacy replay one reservation; real shortage 409 and no partial mutation.")
    slot=next(s for s in read()["slots"] if s["id"]==material_slot)
    bindings=[dict(filament_index=0,spool_uuid=roll,slot=material_slot,revision=slot["revision"])]
    prepare={"printer_id":"P2S-simulator","print_name":JOB,"allocations":bindings}
    stale=deepcopy(prepare);stale["allocations"][0]["revision"]+=1
    transition(job,"prepare_print",stale,409,key="mismatched-slot")
    assert transition(job,"prepare_print",prepare)["provider_job"]["status"]=="prepared"
    assert transition(job,"prepare_print",prepare)["provider_job"]["status"]=="prepared"
    assert transition(job,"dispatch_result",{"outcome":"accepted"})["provider_job"]["status"]=="accepted"
    assert transition(job,"dispatch_result",{"outcome":"accepted"})["provider_job"]["status"]=="accepted"
    assert transition(job,"bind_external_id",{"provider":"bambu","kind":"job_id","value":"demo-1"})["provider_job"]["status"]=="accepted"
    def observe(state, name, progress=0):
        fresh=datetime.now(timezone.utc)
        telemetry={"printer_job_id":"demo-1","identity_observed_at":fresh.isoformat(),
                   "progress_percent":progress,"progress_observed_at":fresh.isoformat()}
        store.observe_printer(state,name,telemetry=telemetry,status_reported_at=fresh,name_reported_at=fresh)
    # A previous printer job must not consume this reservation.
    observe("finish","Previous unrelated plate",100)
    assert balances(read(),roll)==(899095,19023,880072)
    observe("running",JOB,1)
    assert next(j for j in store.snapshot()["jobs"] if j["uuid"]==job)["state"]=="printing"
    observe("finish",JOB,100)
    completed=store.snapshot()
    observe("finish",JOB,100)
    assert store.snapshot()["revision"]==completed["revision"]
    assert balances(read(),roll)==balances(read(PREFIX),roll)==(880072,0,880072), (balances(read(),roll),completed["jobs"])
    finished=next(j for j in completed["jobs"] if j["uuid"]==job)
    assert finished["state"]=="completed" and finished["settlement"]["consumption"]=={roll:19023}
    with store.connection() as db:
        assert db.execute("PRAGMA integrity_check").fetchone()[0]=="ok"
        assert not db.execute("PRAGMA foreign_key_check").fetchall()
        assert db.execute("select count(*) from events where kind='job_settlement'").fetchone()[0]==1
        evt=completed["native_bundle"]["tables"]["stock_events"]
        assert len([e for e in evt if e["event_type"]=="consumption" and e["job_id"]==job and e["delta_mg"]==-19023])==1
    print("prepare/accepted/bind external ID via v1 passed; other-job FINISH harmless; exact RUNNING/FINISH/FINISH triggers one -19.023 g ledger row; 899.095 -> 880.072 g. SQLite integrity OK.")
    short, delta=incoming(880073,STAMP,roll,"Exceeds physical stock by exactly 1 mg")
    req("POST",endpoints["/reserve"],409,body=delta)
    preview=req("POST",V1+"/stock-plans/preview",409,body={"revision":completed["revision"],
                "mode":"tracked","estimated_mg":880073,"primary_spool_uuid":roll})
    assert preview["code"]=="successor_required"
    assert_no_changes(completed,roll,short)
    preview=req("POST",V1+"/stock-plans/preview",200,body={"revision":completed["revision"],
                "mode":"untracked","estimated_mg":880073})
    assert preview["reserved"] is False and not preview["allocations"]
    assert_no_changes(completed,roll,short)
    print("Physical stock 1 mg short: tracked reservation blocked, successor required, untracked preview safe and read-only.")
    retry, delta=incoming(1000,STAMP,roll,"Cancelled before physical send")
    req("POST",endpoints["/reserve"],200,body=delta)
    slot=next(s for s in read()["slots"] if s["id"]==material_slot)
    prep=deepcopy(prepare);prep["print_name"]="Cancelled before physical send";prep["allocations"][0]["revision"]=slot["revision"]
    transition(retry,"prepare_print",prep)
    assert transition(retry,"dispatch_result",{"outcome":"rejected"})["provider_job"]["status"]=="rejected"
    assert next(j for j in store.snapshot()["jobs"] if j["uuid"]==retry)["state"]=="discarded"
    assert balances(read(),roll)==(880072,0,880072)
    print("Prepared/rejected dummy dispatch: discarded, no remaining reservation, no consumption.")
    if a1_roll is not None:
        final = read()
        by_slot = {s["id"]:s["spool_uuid"] for s in final["slots"]}
        assert by_slot["B1"] is None and by_slot["B2"] == roll and by_slot["A1"] == a1_roll
        assert balances(final,a1_roll) == (899095,0,899095)
        print("AMS B: A1 untouched, B1 empty, B2 debited once; disconnected AMS rejected.")


if __name__=="__main__":
    import argparse
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--slot", choices=("HT1","B2"), default="HT1")
    args = cli.parse_args()
    with tempfile.TemporaryDirectory(prefix="sim-") as directory:
        root=Path(directory);(root/".storage").mkdir()
        views=[]
        store=asyncio.run(integration(root,views))
        with ThreadingHTTPServer(("127.0.0.1",0),route_handler(views)) as server:
            listener=Thread(target=server.serve_forever,daemon=True);listener.start()
            try:
                matrix(f"http://127.0.0.1:{server.server_port}",store,args.slot)
            finally:
                server.shutdown()
                listener.join()
