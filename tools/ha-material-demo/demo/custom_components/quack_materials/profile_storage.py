"""Immutable recipe content and typed roll/nozzle associations."""
import json


LEGACY_SCHEMA = {
    'material_profiles': """CREATE TABLE material_profiles(
        spool_uuid TEXT PRIMARY KEY REFERENCES spools(uuid), payload TEXT NOT NULL)""",
    'material_profile_variants': """CREATE TABLE material_profile_variants(
        spool_uuid TEXT NOT NULL REFERENCES spools(uuid), context_key TEXT NOT NULL,
        payload TEXT NOT NULL, PRIMARY KEY(spool_uuid, context_key))""",
    'material_profile_contents': """CREATE TABLE material_profile_contents(
        sha256 TEXT PRIMARY KEY, payload TEXT NOT NULL)""",
}

SCHEMA = {
    'profile_contents': """CREATE TABLE profile_contents(
        sha256 TEXT PRIMARY KEY, schema_version INTEGER NOT NULL CHECK(schema_version = 1),
        name TEXT NOT NULL, material_type TEXT NOT NULL, inherits TEXT NOT NULL,
        filament_id TEXT NOT NULL, vendor TEXT NOT NULL) STRICT""",
    'profile_settings': """CREATE TABLE profile_settings(
        sha256 TEXT NOT NULL REFERENCES profile_contents(sha256), name TEXT NOT NULL,
        value TEXT NOT NULL, PRIMARY KEY(sha256, name)) STRICT""",
    'profile_roll_bindings': """CREATE TABLE profile_roll_bindings(
        spool_uuid TEXT PRIMARY KEY REFERENCES spools(uuid),
        sha256 TEXT NOT NULL REFERENCES profile_contents(sha256)) STRICT""",
    'profile_nozzle_bindings': """CREATE TABLE profile_nozzle_bindings(
        spool_uuid TEXT NOT NULL REFERENCES spools(uuid), printer_model TEXT NOT NULL,
        nozzle_diameter TEXT NOT NULL, flow_type TEXT NOT NULL CHECK(flow_type IN ('standard','high_flow')),
        sha256 TEXT NOT NULL REFERENCES profile_contents(sha256),
        PRIMARY KEY(spool_uuid, printer_model, nozzle_diameter, flow_type)) STRICT""",
}

CONTEXT_COLUMNS = ('printer_model', 'nozzle_diameter', 'flow_type')


def stored_content(db, sha256):
    row = db.execute('SELECT * FROM profile_contents WHERE sha256=?', (sha256,)).fetchone()
    if not row:
        return None
    settings = dict(db.execute('SELECT name,value FROM profile_settings WHERE sha256=?', (sha256,)))
    return dict(schema_version=row['schema_version'], name=row['name'], material_type=row['material_type'],
                dependencies={key: row[key] for key in ('inherits','filament_id','vendor')},
                settings=settings, sha256=sha256)


def save_content(db, value):
    from .profiles import validate_profile
    validate_profile(value)
    sha256 = value['sha256']
    existing = stored_content(db, sha256)
    if existing is not None:
        if existing != value:
            raise ValueError('Immutable material profile content contradicts its digest')
        return
    dependencies = value['dependencies']
    db.execute('INSERT INTO profile_contents VALUES (?,?,?,?,?,?,?)',
               (sha256, value['schema_version'], value['name'], value['material_type'],
                dependencies['inherits'], dependencies['filament_id'], dependencies['vendor']))
    db.executemany('INSERT INTO profile_settings VALUES (?,?,?)',
                   ((sha256, key, setting) for key, setting in value['settings'].items()))


def binding_digest(db, spool, context=None):
    if context is None:
        row = db.execute('SELECT sha256 FROM profile_roll_bindings WHERE spool_uuid=?', (spool,)).fetchone()
    else:
        from .profile_families import PROJECTION
        row = db.execute('SELECT sha256 FROM (' + PROJECTION + ') WHERE spool_uuid=? AND '
                         'printer_model=? AND nozzle_diameter=? AND flow_type=?',
                         (spool, *context.split('|'))).fetchone()
    return row[0] if row else None


def bind_profile(db, spool, context, sha256):
    if context is None:
        db.execute('INSERT INTO profile_roll_bindings VALUES (?,?) '
                   'ON CONFLICT(spool_uuid) DO UPDATE SET sha256=excluded.sha256', (spool, sha256))
    else:
        db.execute('INSERT INTO profile_nozzle_bindings VALUES (?,?,?,?,?) ON CONFLICT('
                   'spool_uuid,printer_model,nozzle_diameter,flow_type) DO UPDATE SET sha256=excluded.sha256',
                   (spool, *context.split('|'), sha256))


def migrate_profiles(db):
    from .profiles import validate_context_key
    existing = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
    if 'profile_contents' not in existing:
        for statement in SCHEMA.values():
            db.execute(statement)
    if 'material_profile_contents' in existing:
        for row in db.execute('SELECT sha256,payload FROM material_profile_contents'):
            value = json.loads(row['payload'])
            if value.get('sha256') != row['sha256']:
                raise ValueError('Legacy profile content conflicts with its digest')
            save_content(db, value)
    for table in ('material_profiles', 'material_profile_variants'):
        if table not in existing:
            continue
        for row in db.execute('SELECT * FROM ' + table):
            context = validate_context_key(row['context_key']) if table == 'material_profile_variants' else None
            value = json.loads(row['payload'])
            save_content(db, value)
            bind_profile(db, row['spool_uuid'], context, value['sha256'])
    for table in LEGACY_SCHEMA.keys() & existing:
        db.execute('DROP TABLE ' + table)
