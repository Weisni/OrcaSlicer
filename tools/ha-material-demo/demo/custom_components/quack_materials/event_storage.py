"""Indexed audit identities and typed historical event details."""
import json

from .typed_records import get_record, put_record


FIELDS = ('subject_uuid','outcome','settled_outcome')


def _fields(data):
    if not isinstance(data, dict):
        return (None,None,None)
    settlement = data.get('settlement')
    return tuple(value if isinstance(value, str) else None for value in (
        data.get('uuid'), data.get('outcome'), settlement.get('outcome') if isinstance(settlement,dict) else None))


def append_event(db, kind, data, created_at):
    ident = db.execute('INSERT INTO events(kind,created_at,subject_uuid,outcome,settled_outcome) '
                       'VALUES (?,?,?,?,?)', (kind,created_at,*_fields(data))).lastrowid
    put_record(db, 'events', str(ident), data)
    return ident


def event_details(db, ident):
    return get_record(db, 'events', str(ident))


def migrate_events(db):
    columns = {row['name'] for row in db.execute('PRAGMA table_info(events)')}
    if 'data' not in columns:
        return
    for field in FIELDS:
        db.execute(f'ALTER TABLE events ADD COLUMN {field} TEXT')
    for ident, encoded in db.execute('SELECT id,data FROM events ORDER BY id'):
        decoded = json.loads(encoded)
        db.execute('UPDATE events SET subject_uuid=?,outcome=?,settled_outcome=? WHERE id=?', (*_fields(decoded),ident))
        put_record(db, 'events', str(ident), decoded)
        if event_details(db, ident) != decoded:
            raise ValueError('Typed event migration changed the audit record')
    db.execute('ALTER TABLE events DROP COLUMN data')
    db.execute('CREATE INDEX event_subject ON events(kind, subject_uuid, id)')
    db.execute('CREATE INDEX event_time ON events(kind, created_at)')
