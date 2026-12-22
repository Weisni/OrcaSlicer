"""Replay identities with typed revisions and original response fields."""
import json

from .typed_records import get_record, put_record


LEGACY = 'CREATE TABLE receipts(request_key TEXT PRIMARY KEY,payload TEXT NOT NULL,result TEXT NOT NULL)'
SCHEMA = {
    'operation_receipts': """CREATE TABLE operation_receipts(
        request_key TEXT PRIMARY KEY, fingerprint TEXT NOT NULL,
        receipt_kind TEXT, accepted_revision INTEGER
    ) STRICT""",
    'import_receipts': """CREATE TABLE import_receipts(
        source_id TEXT PRIMARY KEY, fingerprint TEXT
    ) STRICT""",
}


def receipt_fingerprint(db, key):
    row = db.execute('SELECT fingerprint FROM operation_receipts WHERE request_key=?', (key,)).fetchone()
    return row[0] if row else None


def read_receipt(db, key):
    row = db.execute('SELECT * FROM operation_receipts WHERE request_key=?', (key,)).fetchone()
    if not row:
        return None
    result = get_record(db, 'receipt_results', key, {})
    if row['receipt_kind'] is not None:
        result['receipt_kind'] = row['receipt_kind']
    if row['accepted_revision'] is not None:
        result['accepted_revision'] = row['accepted_revision']
    return {'payload':row['fingerprint'], 'result':result}


def insert_receipt(db, key, fingerprint, result):
    from .receipts import digest
    if not fingerprint.startswith('sha256:v1:'):
        fingerprint = digest(fingerprint)
    extra = result.copy() if isinstance(result, dict) else result
    kind = revision = None
    if isinstance(extra, dict):
        if isinstance(extra.get('receipt_kind'), str):
            kind = extra.pop('receipt_kind')
        if type(extra.get('accepted_revision')) is int:
            revision = extra.pop('accepted_revision')
    db.execute('INSERT INTO operation_receipts VALUES (?,?,?,?)', (key,fingerprint,kind,revision))
    if extra != {}:
        put_record(db, 'receipt_results', key, extra)


def import_receipt(db, source_id='production-import'):
    row = db.execute('SELECT fingerprint FROM import_receipts WHERE source_id=?', (source_id,)).fetchone()
    if row is None:
        return None
    info = get_record(db, 'import_receipt_fields', source_id, {})
    if row[0] is not None:
        info['fingerprint'] = row[0]
    return info


def save_import_receipt(db, source_id, info):
    db.execute('INSERT INTO import_receipts VALUES (?,?)', (source_id,info.get('fingerprint')))
    put_record(db, 'import_receipt_fields', source_id, {key:value for key,value in info.items() if key != 'fingerprint'})


def migrate_receipts(db):
    from .receipts import canonical_request
    for sql in SCHEMA.values():
        db.execute(sql.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
    if not db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='receipts'").fetchone():
        return
    for key, payload, response in db.execute('SELECT request_key,payload,result FROM receipts ORDER BY rowid'):
        if key == 'production-import':
            save_import_receipt(db, key, json.loads(payload))
            continue
        value = json.loads(response)
        if payload.startswith('{"action": "native_apply",'):
            request = json.loads(payload)
            if (isinstance(request.get('data'), dict) and canonical_request('native_apply',request['data']) == payload
                    and isinstance(value,dict) and value.get('schema_version') == 1
                    and type(value.get('revision')) is int and value['revision'] >= 0 and 'native_bundle' in value):
                value = dict(receipt_kind='native_apply_v1', accepted_revision=value['revision'])
        insert_receipt(db, key, payload, value)
        if read_receipt(db, key)['result'] != value:
            raise ValueError('Typed receipt migration changed a replay response')
    db.execute('DROP TABLE receipts')
