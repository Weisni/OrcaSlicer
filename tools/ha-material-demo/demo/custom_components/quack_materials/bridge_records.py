"""Namespaced typed storage for document preferences and immutable snapshots."""
import json

from .typed_records import get_record, put_record


TABLE = 'configuration_records'
SCHEMA = """CREATE TABLE configuration_records(
    record_key TEXT PRIMARY KEY, category TEXT NOT NULL, recognized INTEGER NOT NULL CHECK(recognized IN (0,1))
) STRICT"""
LEGACY = 'CREATE TABLE bridge(id TEXT PRIMARY KEY,data TEXT NOT NULL)'
KEYS = {
    'invoice_defaults': 'invoice_defaults', 'consumption-grouping': 'consumption_grouping',
    'filament-properties': 'filament_properties', 'order_reminder_schedule': 'reminder_schedule',
    'order_reminder_deliveries': 'reminder_deliveries', 'order_reminder_recipient': 'reminder_recipient',
}
PREFIXES = {'invoice:': 'invoices', 'order-payment:': 'payments', 'restart_review:': 'restart_reviews'}


def _category(key):
    return KEYS.get(key) or next((kind for prefix,kind in PREFIXES.items() if key.startswith(prefix)),
                                 'unmapped_legacy_data')


def read_record(db, key, fallback=None):
    return get_record(db, _category(key), key, fallback)


def write_record(db, key, value):
    category = _category(key)
    db.execute('INSERT OR IGNORE INTO configuration_records VALUES (?,?,?)',
               (key, category, category != 'unmapped_legacy_data'))
    put_record(db, category, key, value)


def list_records(db, prefix):
    keys = db.execute('SELECT record_key FROM configuration_records WHERE substr(record_key,1,?)=? '
                      'ORDER BY rowid', (len(prefix), prefix)).fetchall()
    return [(row[0], read_record(db, row[0])) for row in keys]


def migrate_bridge(db):
    db.execute(SCHEMA.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
    if not db.execute("SELECT 1 FROM sqlite_master WHERE name='bridge' AND type='table'").fetchone():
        return
    for row in db.execute('SELECT id,data FROM bridge ORDER BY rowid'):
        decoded = json.loads(row['data'])
        write_record(db, row['id'], decoded)
        if read_record(db, row['id']) != decoded:
            raise ValueError('Typed configuration migration changed the stored record')
    db.execute('DROP TABLE bridge')
