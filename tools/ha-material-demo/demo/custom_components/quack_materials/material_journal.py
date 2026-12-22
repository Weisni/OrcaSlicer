"""Versioned stock ledger and indexed material holds."""
from contextlib import closing
from datetime import datetime, timezone
from pathlib import Path
import sqlite3
import uuid


SCHEMA = {
    "material_schema": """CREATE TABLE material_schema (
        version INTEGER PRIMARY KEY CHECK(version = 1)) STRICT""",
    "material_journal": """CREATE TABLE material_journal (
        id INTEGER PRIMARY KEY,
        spool_uuid TEXT NOT NULL REFERENCES spools(uuid),
        job_uuid TEXT REFERENCES jobs(uuid),
        allocation_key TEXT,
        operation_key TEXT NOT NULL UNIQUE,
        kind TEXT NOT NULL,
        delta_mg INTEGER NOT NULL,
        quality TEXT NOT NULL,
        created_at TEXT NOT NULL,
        note TEXT NOT NULL DEFAULT ''
    ) STRICT""",
    "material_reservations": """CREATE TABLE material_reservations (
        job_uuid TEXT NOT NULL REFERENCES jobs(uuid),
        position INTEGER NOT NULL CHECK(position >= 0),
        spool_uuid TEXT NOT NULL REFERENCES spools(uuid),
        weight_mg INTEGER NOT NULL CHECK(weight_mg > 0),
        PRIMARY KEY(job_uuid, position)
    ) STRICT""",
}

INDEXES = (
    "CREATE INDEX material_journal_roll ON material_journal(spool_uuid, id)",
    "CREATE INDEX material_journal_job ON material_journal(job_uuid, allocation_key)",
    "CREATE INDEX material_journal_time ON material_journal(kind, created_at)",
    "CREATE INDEX material_reservation_roll ON material_reservations(spool_uuid)",
)
BALANCES = """CREATE TABLE material_balances (
    spool_uuid TEXT PRIMARY KEY REFERENCES spools(uuid),
    balance_mg INTEGER NOT NULL,
    revision INTEGER NOT NULL REFERENCES material_journal(id)
) STRICT"""

RESERVE = """INSERT INTO material_reservations(job_uuid, position, spool_uuid, weight_mg)
    SELECT jobs.uuid, item.key, item.value->>'spool_uuid', item.value->>'weight_mg'
    FROM jobs JOIN json_each(jobs.allocations) AS item
    WHERE jobs.settlement IS NULL AND (item.value->>'weight_mg') > 0"""


def stamp():
    return datetime.now(timezone.utc).isoformat()


def book_balance(db, spool):
    row = db.execute('SELECT balance_mg, revision FROM material_balances WHERE spool_uuid=?', (spool,)).fetchone()
    return tuple(row) if row else (0, 0)


def reserved(db, spool, excluding=None):
    return db.execute("""SELECT COALESCE(SUM(weight_mg), 0) FROM material_reservations
        WHERE spool_uuid = ? AND (? IS NULL OR job_uuid <> ?)""", (spool, excluding, excluding)).fetchone()[0]


def move(db, spool, delta, kind, quality, *, job=None, allocation=None,
         key=None, at=None, note=""):
    db.execute("""INSERT INTO material_journal
        (spool_uuid, job_uuid, allocation_key, operation_key, kind, delta_mg, quality, created_at, note)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)""",
        (spool, job, allocation, key or str(uuid.uuid4()), kind, delta, quality, at or stamp(), note))


def target(db, spool, amount, kind, quality, **details):
    balance, _ = book_balance(db, spool)
    if kind == "sync":
        if amount == max(0, balance):
            return balance
    move(db, spool, amount - balance, kind, quality, **details)
    return amount


def book_consumption(db, job, allocations, quantities, quality, native_allocations=()):
    for spool, amount in quantities.items():
        if not amount:
            continue
        matches = [(index, row) for index, row in enumerate(allocations)
                   if row["spool_uuid"] == spool and row["weight_mg"] > 0]
        if not matches:
            move(db, spool, -amount, "consumption", quality, job=job,
                 key=f"consumption:{job}:adjusted:{spool}")
            continue
        total = sum(row["weight_mg"] for _, row in matches)
        previous = 0
        for index, row in matches:
            current = previous + row["weight_mg"]
            used = amount * current // total - amount * previous // total
            previous = current
            identity = next((native["id"] for native in native_allocations
                             if native["job_id"] == job and native["spool_id"] == spool
                             and native["filament_index"] == row.get("filament_index", index)), str(index))
            move(db, spool, -used, "consumption", quality, job=job,
                 allocation=identity, key=f"consumption:{job}:{identity}")


def backup(source, destination):
    """Create and verify a new online SQLite backup; never overwrite a file."""
    destination = Path(destination)
    with destination.open("xb"):
        pass
    try:
        with closing(sqlite3.connect(source)) as src, closing(sqlite3.connect(destination)) as dst:
            src.backup(dst)
            if dst.execute("PRAGMA integrity_check").fetchone()[0] != "ok":
                raise ValueError("Invalid SQLite backup")
    except BaseException:
        destination.unlink()
        raise


def initialize_balances(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE name='material_balances' AND type='table'").fetchone():
        return
    db.execute(BALANCES)
    db.execute("""INSERT INTO material_balances
        SELECT spool_uuid, SUM(delta_mg), MAX(id) FROM material_journal GROUP BY spool_uuid""")
    db.execute("DROP TRIGGER IF EXISTS material_journal_project_balance")
    db.execute("""CREATE TRIGGER material_journal_project_balance AFTER INSERT ON material_journal BEGIN
        INSERT INTO material_balances VALUES(NEW.spool_uuid, NEW.delta_mg, NEW.id)
            ON CONFLICT(spool_uuid) DO UPDATE SET balance_mg=balance_mg + NEW.delta_mg, revision=NEW.id;
        UPDATE spools SET remaining_mg = MAX(0, (SELECT balance_mg FROM material_balances
            WHERE spool_uuid = NEW.spool_uuid)) WHERE uuid = NEW.spool_uuid;
    END""")


def migrate(store, db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='material_schema'").fetchone():
        if db.execute("SELECT version FROM material_schema").fetchone()[0] != 1:
            raise ValueError("Unsupported material journal schema")
        initialize_balances(db)
        return
    rolls = list(db.execute("SELECT uuid, remaining_mg FROM spools"))
    snapshot = store.snapshot(db, legacy_stock=True) if rolls else {}
    for statement in (*SCHEMA.values(), *INDEXES):
        db.execute(statement)
    db.execute(RESERVE)
    db.execute(f"""CREATE TRIGGER reserve_material_after_insert AFTER INSERT ON jobs BEGIN
        {RESERVE} AND jobs.uuid = NEW.uuid;
    END""")
    db.execute(f"""CREATE TRIGGER reserve_material_after_change
        AFTER UPDATE OF allocations, settlement ON jobs BEGIN
        DELETE FROM material_reservations WHERE job_uuid = NEW.uuid;
        {RESERVE} AND jobs.uuid = NEW.uuid;
    END""")
    graph = snapshot.get("native_bundle")
    if graph:
        existing_jobs = {job["uuid"] for job in snapshot["jobs"]}
        for row in graph["tables"]["stock_events"]:
            move(db, row["spool_id"], row["delta_mg"], row["event_type"], "legacy",
                 job=row.get("job_id") if row.get("job_id") in existing_jobs else None,
                 allocation=row.get("allocation_id"), key="migration:" + row["operation_key"],
                 at=row["created_at"], note=row.get("note", ""))
    else:
        for job in snapshot.get("jobs", []):
            settlement = job["settlement"]
            if settlement:
                book_consumption(db, job["uuid"], job["allocations"],
                    settlement.get("consumption", {}), settlement["quality"])
    initialize_balances(db)
    for spool, amount in rolls:
        if amount != book_balance(db, spool)[0]:
            target(db, spool, amount, "migration", "legacy", note="Reconcile with the recorded legacy balance.")
    for verb in ("UPDATE", "DELETE"):
        db.execute(f"""CREATE TRIGGER material_journal_no_{verb.lower()} BEFORE {verb} ON material_journal
            BEGIN SELECT RAISE(ABORT, 'Material journal is append-only'); END""")
    db.execute("INSERT INTO material_schema VALUES (1)")
    if db.execute("PRAGMA foreign_key_check").fetchone():
        raise ValueError("Material journal migration contains broken references")
