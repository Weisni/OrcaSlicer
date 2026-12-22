"""Durable printer-assignment receipts and observed metadata state."""
import json

from .receipts import digest
from .typed_records import delete_record, get_record, put_record


LEGACY_SCHEMA = {
    'printer_assignments': 'CREATE TABLE printer_assignments (request_key TEXT PRIMARY KEY, request TEXT NOT NULL, operation TEXT NOT NULL)',
    'printer_metadata_sync': 'CREATE TABLE printer_metadata_sync (slot TEXT PRIMARY KEY, operation TEXT NOT NULL)',
}
SCHEMA = {
    'assignment_receipts': """CREATE TABLE assignment_receipts(
        request_key TEXT PRIMARY KEY, fingerprint TEXT NOT NULL, slot TEXT NOT NULL,
        spool_uuid TEXT NOT NULL REFERENCES spools(uuid), revision INTEGER NOT NULL,
        inventory_revision INTEGER NOT NULL, status TEXT NOT NULL
    ) STRICT""",
    'metadata_receipts': """CREATE TABLE metadata_receipts(
        slot TEXT PRIMARY KEY, spool_uuid TEXT REFERENCES spools(uuid), revision INTEGER,
        fingerprint TEXT, status TEXT NOT NULL
    ) STRICT""",
}
ASSIGNMENT_FIELDS = ('request_key','slot','spool_uuid','revision','inventory_revision','status')
METADATA_FIELDS = ('slot','spool_uuid','revision','fingerprint','status')


def _read(db, row, fields, scope):
    operation = get_record(db, scope, row[fields[0]], {})
    operation.update({name: row[name] for name in fields if row[name] is not None})
    return operation


def read_assignment(db, key):
    row = db.execute('SELECT * FROM assignment_receipts WHERE request_key=?', (key,)).fetchone()
    if row:
        return row['fingerprint'], _read(db, row, ASSIGNMENT_FIELDS, 'assignment_details')
    return None


def assignments(db, *, pending=False, slot=None):
    return [_read(db, row, ASSIGNMENT_FIELDS, 'assignment_details') for row in db.execute(
        "SELECT * FROM assignment_receipts WHERE (?=0 OR status='pending') AND (? IS NULL OR slot=?) "
        'ORDER BY rowid DESC', (pending,slot,slot))]


def create_assignment(db, request, operation):
    db.execute('INSERT INTO assignment_receipts VALUES (?,?,?,?,?,?,?)',
               (operation['request_key'],digest(request),*(operation[name] for name in ASSIGNMENT_FIELDS[1:])))
    save_assignment(db, operation)


def save_assignment(db, operation):
    db.execute('UPDATE assignment_receipts SET status=? WHERE request_key=?',
               (operation['status'],operation['request_key']))
    put_record(db, 'assignment_details', operation['request_key'],
               {key:value for key,value in operation.items() if key not in ASSIGNMENT_FIELDS})


def list_metadata(db):
    return {row['slot']:_read(db, row, METADATA_FIELDS, 'metadata_details')
            for row in db.execute('SELECT * FROM metadata_receipts')}


def save_metadata(db, operation):
    db.execute("""INSERT INTO metadata_receipts VALUES (?,?,?,?,?) ON CONFLICT(slot) DO UPDATE SET
        spool_uuid=excluded.spool_uuid,revision=excluded.revision,fingerprint=excluded.fingerprint,status=excluded.status""",
        tuple(operation.get(name) for name in METADATA_FIELDS))
    put_record(db, 'metadata_details', operation['slot'],
               {key:value for key,value in operation.items() if key not in METADATA_FIELDS or value is None})


def delete_metadata(db, slot):
    db.execute('DELETE FROM metadata_receipts WHERE slot=?', (slot,))
    delete_record(db, 'metadata_details', slot)


def migrate_assignments(db):
    for sql in SCHEMA.values():
        db.execute(sql.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
    names = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
    if 'printer_assignments' in names:
        for key, request, encoded in db.execute('SELECT * FROM printer_assignments ORDER BY rowid'):
            operation = json.loads(encoded)
            if operation['request_key'] != key:
                raise ValueError('Legacy assignment receipt identity is inconsistent')
            create_assignment(db, request, operation)
            if read_assignment(db, key)[1] != operation:
                raise ValueError('Typed migration changed the assignment receipt')
        db.execute('DROP TABLE printer_assignments')
    if 'printer_metadata_sync' in names:
        for slot, encoded in db.execute('SELECT * FROM printer_metadata_sync ORDER BY rowid'):
            operation = json.loads(encoded)
            if operation['slot'] != slot:
                raise ValueError('Legacy metadata slot identity is inconsistent')
            save_metadata(db, operation)
            if list_metadata(db)[slot] != operation:
                raise ValueError('Typed migration changed the metadata receipt')
        db.execute('DROP TABLE printer_metadata_sync')
