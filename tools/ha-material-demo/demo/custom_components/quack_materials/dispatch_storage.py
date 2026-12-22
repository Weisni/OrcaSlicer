"""Persist submitted slot bindings and explicitly untracked stock plans."""
import json


FIELDS = ('filament_index','spool_uuid','slot','revision','manual_external','material_preset','material_type','color')


def _binding_schema(table, parent):
    return f"""CREATE TABLE {table}(
        job_uuid TEXT NOT NULL REFERENCES {parent}(job_uuid) ON DELETE CASCADE,
        position INTEGER NOT NULL, filament_index INTEGER, spool_uuid TEXT REFERENCES spools(uuid),
        slot TEXT, revision INTEGER, manual_external INTEGER CHECK(manual_external IN (0,1)),
        material_preset TEXT, material_type TEXT, color TEXT, PRIMARY KEY(job_uuid,position)
    ) STRICT"""


SCHEMA = {
    'provider_dispatch_bindings': _binding_schema('provider_dispatch_bindings','provider_dispatch'),
    'stockless_bindings': _binding_schema('stockless_bindings','stockless_print_attempts'),
}
STOCKLESS_COLUMNS = {
    'printer_id':'TEXT', 'print_name':'TEXT', 'primary_spool_uuid':'TEXT REFERENCES spools(uuid)',
    'successor_spool_uuid':'TEXT REFERENCES spools(uuid)', 'estimated_mg':'INTEGER',
}


def _save_bindings(db, table, ident, bindings):
    rows = []
    for position, binding in enumerate(bindings):
        if binding.keys() - set(FIELDS):
            raise ValueError(f'Unmapped dispatch binding fields: {sorted(binding.keys() - set(FIELDS))}')
        rows.append((ident,position,*(binding.get(field) for field in FIELDS)))
    db.executemany(f'INSERT INTO {table} VALUES (?,?,?,?,?,?,?,?,?,?)', rows)


def _load_bindings(db, table, ident):
    result = []
    for row in db.execute(f'SELECT * FROM {table} WHERE job_uuid=? ORDER BY position', (ident,)):
        binding = {key: row[key] for key in FIELDS if row[key] is not None}
        if 'manual_external' in binding:
            binding['manual_external'] = bool(binding['manual_external'])
        result.append(binding)
    return result


def dispatch_bindings(db, ident):
    return _load_bindings(db, 'provider_dispatch_bindings', ident)


def insert_dispatch(db, ident, printer, status, print_name, bindings, updated):
    db.execute('INSERT INTO provider_dispatch VALUES (?,?,?,?,?)', (ident,printer,status,print_name,updated))
    _save_bindings(db, 'provider_dispatch_bindings', ident, bindings)


def stockless_details(db, ident, *, legacy=False):
    row = db.execute('SELECT * FROM stockless_print_attempts WHERE job_uuid=?', (ident,)).fetchone()
    if not row:
        return None
    if legacy:
        return json.loads(row['bindings'])
    result = dict(printer_id=row['printer_id'], print_name=row['print_name'],
                  rows=_load_bindings(db, 'stockless_bindings', ident))
    if row['successor_spool_uuid']:
        result['successor'] = dict(primary_spool_uuid=row['primary_spool_uuid'],
            spool_uuid=row['successor_spool_uuid'], estimated_mg=row['estimated_mg'])
    return result


def save_stockless(db, ident, evidence):
    successor = evidence.get('successor', {})
    db.execute('INSERT INTO stockless_print_attempts VALUES (?,?,?,?,?,?)',
               (ident,evidence['printer_id'],evidence['print_name'],successor.get('primary_spool_uuid'),
                successor.get('spool_uuid'),successor.get('estimated_mg')))
    _save_bindings(db, 'stockless_bindings', ident, evidence['rows'])


def migrate_dispatch(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='provider_dispatch_bindings'").fetchone():
        return
    for sql in SCHEMA.values():
        db.execute(sql)
    for row in db.execute('SELECT job_uuid,bindings FROM provider_dispatch').fetchall():
        value = json.loads(row['bindings'])
        _save_bindings(db, 'provider_dispatch_bindings', row['job_uuid'], value)
        if dispatch_bindings(db, row['job_uuid']) != value:
            raise ValueError('Relational dispatch migration changed the stored bindings')
    db.execute('ALTER TABLE provider_dispatch DROP COLUMN bindings')
    prior = db.execute('SELECT job_uuid,bindings FROM stockless_print_attempts').fetchall()
    for field, column in STOCKLESS_COLUMNS.items():
        db.execute(f'ALTER TABLE stockless_print_attempts ADD COLUMN {field} {column}')
    db.execute('ALTER TABLE stockless_print_attempts DROP COLUMN bindings')
    for row in prior:
        ident, encoded = row
        value = json.loads(encoded)
        successor = value.get('successor', {})
        db.execute('UPDATE stockless_print_attempts SET printer_id=?,print_name=?,primary_spool_uuid=?,'
                   'successor_spool_uuid=?,estimated_mg=? WHERE job_uuid=?',
                   (value['printer_id'],value['print_name'],successor.get('primary_spool_uuid'),
                    successor.get('spool_uuid'),successor.get('estimated_mg'),ident))
        _save_bindings(db, 'stockless_bindings', ident, value['rows'])
        if stockless_details(db, ident) != value:
            raise ValueError('Relational stockless migration changed the confirmed evidence')
