"""Terminal quantities and provenance, with typed child rows per roll."""
import json

from .typed_records import delete_record, get_record, put_record


SCHEMA = {
    'job_settlements': """CREATE TABLE job_settlements(
        job_uuid TEXT PRIMARY KEY REFERENCES jobs(uuid), outcome TEXT, quality TEXT,
        confirmation TEXT, corrected INTEGER CHECK(corrected IN (0,1)),
        has_consumption INTEGER NOT NULL CHECK(has_consumption IN (0,1))
    ) STRICT""",
    'job_consumed_material': """CREATE TABLE job_consumed_material(
        job_uuid TEXT NOT NULL REFERENCES job_settlements(job_uuid) ON DELETE CASCADE,
        spool_uuid TEXT NOT NULL REFERENCES spools(uuid), weight_mg INTEGER NOT NULL CHECK(weight_mg>=0),
        PRIMARY KEY(job_uuid,spool_uuid)
    ) STRICT""",
}

SCOPE = 'settlement_extensions'
HEADER = ('outcome', 'quality', 'confirmation', 'corrected')


def load_settlement(db, ident):
    row = db.execute('SELECT * FROM job_settlements WHERE job_uuid=?', (ident,)).fetchone()
    if row is None:
        return None
    result = {key: row[key] for key in HEADER if row[key] is not None}
    if 'corrected' in result:
        result['corrected'] = bool(result['corrected'])
    if row['has_consumption']:
        result['consumption'] = dict(db.execute(
            'SELECT spool_uuid,weight_mg FROM job_consumed_material WHERE job_uuid=?', (ident,)))
    result.update(get_record(db, SCOPE, ident, {}))
    return result


def save_settlement(db, ident, settlement):
    if settlement is None:
        delete_record(db, SCOPE, ident)
        db.execute('DELETE FROM job_settlements WHERE job_uuid=?', (ident,))
        return
    columns = {key: settlement.get(key) for key in HEADER}
    has_consumption = 'consumption' in settlement and isinstance(settlement['consumption'], dict)
    db.execute("""INSERT INTO job_settlements VALUES (?,?,?,?,?,?) ON CONFLICT(job_uuid) DO UPDATE SET
        outcome=excluded.outcome,quality=excluded.quality,confirmation=excluded.confirmation,
        corrected=excluded.corrected,has_consumption=excluded.has_consumption""",
        (ident, *(columns.values()), has_consumption))
    db.execute('DELETE FROM job_consumed_material WHERE job_uuid=?', (ident,))
    if has_consumption:
        db.executemany('INSERT INTO job_consumed_material VALUES (?,?,?)',
                       ((ident, spool, amount) for spool, amount in settlement['consumption'].items()))
    extensions = {key: value for key, value in settlement.items()
                  if (key not in HEADER or value is None) and not (key == 'consumption' and has_consumption)}
    if extensions:
        put_record(db, SCOPE, ident, extensions)
    else:
        delete_record(db, SCOPE, ident)


def migrate_settlements(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='job_settlements'").fetchone():
        return
    for sql in SCHEMA.values():
        db.execute(sql)
    for ident, value in db.execute('SELECT uuid,settlement FROM jobs WHERE settlement IS NOT NULL').fetchall():
        old = json.loads(value)
        save_settlement(db, ident, old)
        if load_settlement(db, ident) != old:
            raise ValueError('Relational settlement migration changed an old settlement')
    db.execute('DROP TRIGGER reserve_material_after_settlement')
    view = db.execute("SELECT sql FROM sqlite_master WHERE name='job_state'").fetchone()[0]
    db.execute('DROP VIEW job_state')
    db.execute('ALTER TABLE jobs DROP COLUMN settlement')
    db.execute(view.replace('j.settlement,', '(SELECT 1 FROM job_settlements WHERE job_uuid=j.uuid) AS settlement,'))
    db.execute("""CREATE TRIGGER reserve_material_on_settlement AFTER INSERT ON job_settlements
        BEGIN DELETE FROM material_reservations WHERE job_uuid=NEW.job_uuid; END""")
    db.execute("""CREATE TRIGGER reserve_material_on_reopen AFTER DELETE ON job_settlements BEGIN
        INSERT INTO material_reservations
        SELECT job_uuid,position,spool_uuid,weight_mg FROM job_allocations
        WHERE job_uuid=OLD.job_uuid AND weight_mg>0;
    END""")
