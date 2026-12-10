"""Local-only release-API fixture for a fresh QuackSlicer GUI smoke profile."""
import argparse
import asyncio
from functools import partial
from pathlib import Path
import tempfile
from uuid import UUID

from test_release_tracked_rest_http import HERE, MANAGER, TABLES, integration, route_handler, ThreadingHTTPServer

# A test-only credential, accepted solely by the fixture shim. Never a real HA token.
DEMO_TOKEN = "quack-local-smoke-test-token-not-a-real-credential"
FIXTURES = (
    ("A1", "Synthetic copper orange", "#B87333", 9000),
    ("A2", "Synthetic purple", "#7546AB", 300000),
    ("A3", "Synthetic ice blue", "#84D8EA", 250000),
    ("HT1", "Synthetic copper dark", "#7B4F38", 899095),
)

def seed(store):
    tables={t:[] for t in TABLES}
    for i,(_,name,color,remaining) in enumerate(FIXTURES,1):
        spool=str(UUID(int=i)); stamp="2026-01-01"
        tables["spools"].append(dict(id=spool,name=name,manufacturer="Demo (no physical printer)",material_type="PLA",
            filament_preset_id="Generic PLA @BBL P2S 0.4 nozzle",color_hex=color,diameter_mm=1.75,density_g_cm3=1.24,
            nominal_capacity_mg=1000000,status="active",warning_mode="none",warning_value=0,
            material_price_per_kg_micros=20000000,price_currency="EUR",created_at=stamp,updated_at=stamp))
        tables["stock_events"].append(dict(id=str(UUID(int=100+i)),spool_id=spool,
            job_id=None,allocation_id=None,event_type="initial",delta_mg=remaining,balance_after_mg=remaining,
            operation_key=f"seed-{i}",note="Synthetic fixture",created_at=stamp))
    store.sync_native({"revision":store.snapshot()["revision"],"bundle":{"schema_version":8,"tables":tables}})
    for i,(slot,*_) in enumerate(FIXTURES,1):
        store.assign(slot,str(UUID(int=i)),0)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port",type=int,default=0,help="Local port; 0 selects a free port")
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="gui-demo-") as directory:
        root=Path(directory);(root/".storage").mkdir()
        views=[]
        store=asyncio.run(integration(root,views))
        seed(store)
        Original=route_handler(views)
        class Handler(Original):
            def command(self):
                if "X-Test-Account" in self.headers:
                    del self.headers["X-Test-Account"]
                if self.headers.get("Authorization")==f"Bearer {DEMO_TOKEN}":
                    self.headers.add_header("X-Test-Account",MANAGER)
                super().request()
            do_GET=do_POST=command
            def log_request(self,code="-",size="-"):
                # Wrapped status and path are enough to audit the route; no token or payload.
                print(f"{self.command} {self.path.split('?',1)[0]} -> {code}",flush=True)
        with ThreadingHTTPServer(("127.0.0.1",args.port),Handler) as server:
            base=f"http://127.0.0.1:{server.server_port}"
            print("Synthetic printer: P2S-simulator (no actual connection)",flush=True)
            print(f"REST: {base}/api/quack_materials/v1/materials",flush=True)
            print(f"Legacy-compatible setup URL: {base}/api/quack_materials/materials",flush=True)
            print(f"Fake local demo bearer: {DEMO_TOKEN}",flush=True)
            print(f"Fixture database: {root / '.storage' / 'quack_material_inventory.sqlite3'}",flush=True)
            try:
                server.serve_forever()
            except KeyboardInterrupt:
                pass

if __name__=="__main__":
    main()
