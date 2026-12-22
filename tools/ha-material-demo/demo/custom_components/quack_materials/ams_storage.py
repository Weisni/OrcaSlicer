"""Configured AMS units and their sensor-to-slot mapping."""


SCHEMA = {
    'managed_ams_units': """CREATE TABLE managed_ams_units(
        unit INTEGER PRIMARY KEY, device_id TEXT NOT NULL UNIQUE
    ) STRICT""",
    'managed_ams_slots': """CREATE TABLE managed_ams_slots(
        slot TEXT PRIMARY KEY, unit INTEGER NOT NULL REFERENCES managed_ams_units(unit) ON DELETE CASCADE,
        sensor TEXT NOT NULL UNIQUE
    ) STRICT""",
}


def load_units(db):
    units = {row['unit']: {'device_id':row['device_id'],'slots':{}} for row in db.execute(
        'SELECT unit,device_id FROM managed_ams_units ORDER BY unit')}
    for row in db.execute('SELECT slot,unit,sensor FROM managed_ams_slots'):
        units[row['unit']]['slots'][row['slot']] = row['sensor']
    return units


def save_units(db, units):
    db.execute('DELETE FROM managed_ams_units')
    db.executemany('INSERT INTO managed_ams_units VALUES (?,?)',
                   ((index,record['device_id']) for index,record in units.items()))
    db.executemany('INSERT INTO managed_ams_slots VALUES (?,?,?)',
                   ((slot,index,sensor) for index,record in units.items() for slot,sensor in record['slots'].items()))


def migrate_ams(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE name='managed_ams_units'").fetchone():
        return
    from .topology import managed_ams
    units = managed_ams(db)
    for sql in SCHEMA.values():
        db.execute(sql)
    save_units(db, units)
    if load_units(db) != units:
        raise ValueError('Relational AMS migration changed unit bindings')
