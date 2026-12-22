"""Durable restart review identities and state; keep variable observation evidence typed."""
from .bridge_records import list_records
from .typed_records import delete_record, get_record, put_record


PREFIX = 'restart_review:'
FIELDS = {
    'job_uuid': 'TEXT', 'provider': 'TEXT', 'name': 'TEXT', 'reason': 'TEXT', 'session_boot_at': 'TEXT',
    'last_active_report_at': 'TEXT', 'identity_quality': 'TEXT', 'blocks_observation': 'INTEGER',
    'pending': 'INTEGER', 'requires_confirmation': 'INTEGER', 'consumption_pending': 'INTEGER',
}
BOOLEANS = {key for key, column in FIELDS.items() if column == 'INTEGER'}
SCHEMA = {'print_restart_reviews': """CREATE TABLE print_restart_reviews(
    review_id TEXT PRIMARY KEY, printer_provider TEXT NOT NULL, present INTEGER NOT NULL,
    """ + ','.join(f'{key} {column}' for key,column in FIELDS.items()) + ') STRICT'}


def read_review(db, ident):
    row = db.execute('SELECT * FROM print_restart_reviews WHERE review_id=?', (ident,)).fetchone()
    if not row:
        return None
    result = {key: bool(row[key]) if key in BOOLEANS and row[key] is not None else row[key]
              for index,key in enumerate(FIELDS) if row['present'] & (1 << index)}
    result.update(get_record(db, 'restart_review_evidence', ident, {}))
    return result


def list_reviews(db, provider):
    return [read_review(db, row[0]) for row in db.execute(
        'SELECT review_id FROM print_restart_reviews WHERE printer_provider=? ORDER BY rowid', (provider,))]


def write_review(db, ident, record):
    provider, separator, job = ident.removeprefix(PREFIX).rpartition(':')
    if not ident.startswith(PREFIX) or not separator or job != record['job_uuid'] or record.get('provider', provider) != provider:
        raise ValueError('Restart review identity and provider do not match')
    mask = sum(1 << index for index,key in enumerate(FIELDS) if key in record)
    fields = ('present', *FIELDS)
    db.execute(f"""INSERT INTO print_restart_reviews VALUES ({','.join('?' for _ in range(2 + len(fields)))})
        ON CONFLICT(review_id) DO UPDATE SET {','.join(f'{key}=excluded.{key}' for key in fields)}""",
        (ident, provider, mask, *(record.get(key) for key in FIELDS)))
    evidence = {key:value for key,value in record.items() if key not in FIELDS}
    if evidence:
        put_record(db, 'restart_review_evidence', ident, evidence)
    else:
        delete_record(db, 'restart_review_evidence', ident)


def migrate_reviews(db):
    db.execute(SCHEMA['print_restart_reviews'].replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
    db.execute('CREATE INDEX IF NOT EXISTS restart_review_printer ON print_restart_reviews(printer_provider)')
    for key, value in list_records(db, PREFIX):
        write_review(db, key, value)
        if read_review(db, key) != value:
            raise ValueError('Legacy restart review fields require mapping')
        delete_record(db, 'restart_reviews', key)
        db.execute('DELETE FROM configuration_records WHERE record_key=?', (key,))
