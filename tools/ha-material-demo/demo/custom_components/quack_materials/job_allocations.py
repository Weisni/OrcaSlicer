"""Persist ordered, typed print allocations and their active reservations."""
import json


FIELDS = ('slot', 'spool_uuid', 'weight_mg', 'binding_revision', 'material_preset', 'color', 'filament_index')
SCHEMA = """CREATE TABLE job_allocations (
    job_uuid TEXT NOT NULL REFERENCES jobs(uuid),
    position INTEGER NOT NULL CHECK(position >= 0),
    slot TEXT NOT NULL,
    spool_uuid TEXT NOT NULL REFERENCES spools(uuid),
    weight_mg INTEGER NOT NULL CHECK(weight_mg >= 0),
    binding_revision INTEGER NOT NULL CHECK(binding_revision >= 0),
    material_preset TEXT NOT NULL,
    color TEXT NOT NULL,
    filament_index INTEGER,
    PRIMARY KEY(job_uuid, position)
) STRICT"""

ACTIVE_FOR_JOB = """INSERT INTO material_reservations
    SELECT a.job_uuid, a.position, a.spool_uuid, a.weight_mg
    FROM job_allocations a JOIN jobs j ON j.uuid = a.job_uuid
    WHERE a.job_uuid = ? AND a.weight_mg > 0 AND j.settlement IS NULL"""


def save_allocations(db, job, allocations, *, legacy=False):
    rows = []
    for position, row in enumerate(allocations):
        if not set(FIELDS[:-1]) <= row.keys() <= set(FIELDS):
            raise ValueError('Unknown allocation layout; review this print before migration')
        rows.append((job, position, *(row.get(field) for field in FIELDS)))
    current = [tuple(row) for row in db.execute(
        'SELECT * FROM job_allocations WHERE job_uuid=? ORDER BY position', (job,))]
    if current == rows:
        return
    db.execute('DELETE FROM material_reservations WHERE job_uuid=?', (job,))
    db.execute('DELETE FROM job_allocations WHERE job_uuid=?', (job,))
    db.executemany('INSERT INTO job_allocations VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)', rows)
    query = ACTIVE_FOR_JOB if legacy else ACTIVE_FOR_JOB.replace(
        'j.settlement IS NULL', 'NOT EXISTS (SELECT 1 FROM job_settlements t WHERE t.job_uuid=j.uuid)')
    db.execute(query, (job,))


def migrate_allocations(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='job_allocations'").fetchone():
        return
    db.execute(SCHEMA)
    for row in db.execute('SELECT uuid, allocations FROM jobs').fetchall():
        save_allocations(db, row['uuid'], json.loads(row['allocations']), legacy=True)
    db.execute('DROP TRIGGER reserve_material_after_insert')
    db.execute('DROP TRIGGER reserve_material_after_change')
    db.execute('ALTER TABLE jobs DROP COLUMN allocations')
    db.execute('CREATE INDEX job_allocations_by_roll ON job_allocations(spool_uuid, job_uuid)')
    db.execute(f"""CREATE TRIGGER reserve_material_after_settlement
        AFTER UPDATE OF settlement ON jobs WHEN (NEW.settlement IS NULL) != (OLD.settlement IS NULL) BEGIN
        DELETE FROM material_reservations WHERE job_uuid = NEW.uuid;
        {ACTIVE_FOR_JOB.replace('?', 'NEW.uuid')};
    END""")
    db.execute("""CREATE VIEW job_state AS
        SELECT j.uuid, j.request_key, j.name, j.state,
               (SELECT json_group_array(json(item)) FROM (
                   SELECT json_patch(json_object('slot', slot, 'spool_uuid', spool_uuid,
                           'weight_mg', weight_mg, 'binding_revision', binding_revision,
                           'material_preset', material_preset, 'color', color),
                           CASE WHEN filament_index IS NULL THEN '{}'
                                ELSE json_object('filament_index', filament_index) END) AS item
                   FROM job_allocations a
                   WHERE a.job_uuid = j.uuid ORDER BY a.position
               )) AS allocations, j.settlement, j.created_at, j.updated_at FROM jobs j""")
