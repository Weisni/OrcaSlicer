"""Frozen invoice and payment documents with indexed identities and typed cost lines."""
from .bridge_records import list_records, read_record
from .typed_records import delete_record, get_record, put_record


HEADER = ('id','order_uuid','order_title','customer_uuid','currency')
LINE = ('category','description','detail','color_hex','internal_amount_micros','invoice_amount_micros',
        'included','cost_item_uuid','quantity_milli','unit_price_micros')
DEFAULT_FIELDS = ('seller_name','seller_address','seller_contact','tax_identifier','small_business','vat_basis_points')
SCHEMA = {
    'billing_documents': """CREATE TABLE billing_documents(
        kind TEXT NOT NULL CHECK(kind IN ('invoice','payment')), id TEXT NOT NULL,
        order_uuid TEXT NOT NULL, order_title TEXT NOT NULL, customer_uuid TEXT NOT NULL, currency TEXT NOT NULL,
        recorded_at TEXT NOT NULL, revision INTEGER, customer_name TEXT, schema_version INTEGER,
        invoice_number TEXT UNIQUE, internal_cost_micros INTEGER, net_micros INTEGER, tax_micros INTEGER,
        gross_micros INTEGER, amount_micros INTEGER, PRIMARY KEY(kind,id)
    ) STRICT""",
    'billing_cost_lines': """CREATE TABLE billing_cost_lines(
        kind TEXT NOT NULL,id TEXT NOT NULL,position INTEGER NOT NULL,present INTEGER NOT NULL,
        category TEXT,description TEXT,detail TEXT,color_hex TEXT,internal_amount_micros INTEGER,
        invoice_amount_micros INTEGER,included INTEGER,cost_item_uuid TEXT,quantity_milli INTEGER,unit_price_micros INTEGER,
        PRIMARY KEY(kind,id,position), FOREIGN KEY(kind,id) REFERENCES billing_documents(kind,id)
    ) STRICT""",
    'billing_invoice_defaults': """CREATE TABLE billing_invoice_defaults(
        id INTEGER PRIMARY KEY CHECK(id=1),present INTEGER NOT NULL,seller_name TEXT,seller_address TEXT,
        seller_contact TEXT,tax_identifier TEXT,small_business INTEGER,vat_basis_points INTEGER
    ) STRICT""",
}
TOTALS = ('internal_cost_micros','net_micros','tax_micros','gross_micros')


def _present(row, fields):
    return {key: bool(row[key]) if key in {'included','small_business'} else row[key]
            for bit, key in enumerate(fields) if row['present'] & (1 << bit)}


def _mask(fields, value):
    return sum(1 << bit for bit, key in enumerate(fields) if key in value)


def read_document(db, kind, ident):
    row = db.execute('SELECT * FROM billing_documents WHERE kind=? AND id=?', (kind, ident)).fetchone()
    if not row:
        return None
    result = {key: row[key] for key in HEADER[1:]}
    result['lines'] = []
    for line in db.execute('SELECT * FROM billing_cost_lines WHERE kind=? AND id=? ORDER BY position', (kind, ident)):
        restored = _present(line, LINE)
        restored.update(get_record(db, 'billing_line_extensions', f'{kind}:{ident}:{line["position"]}', {}))
        result['lines'].append(restored)
    if kind == 'invoice':
        result.update(id=ident, created_at=row['recorded_at'], revision=row['revision'],
                      totals={key: row[key] for key in TOTALS})
    else:
        result.update(paid_at=row['recorded_at'], schema_version=row['schema_version'],
                      amount_micros=row['amount_micros'], customer_name=row['customer_name'])
    result.update(get_record(db, 'billing_document_extensions', f'{kind}:{ident}', {}))
    return result


def all_invoices(db):
    return [read_document(db, 'invoice', row[0]) for row in db.execute(
        "SELECT id FROM billing_documents WHERE kind='invoice' ORDER BY rowid")]


def write_document(db, kind, ident, value):
    if kind == 'invoice':
        base = {'id','created_at','revision','totals'}
        amounts = [value['totals'][field] for field in TOTALS]
        invoice_number = value['details']['invoice_number']
    else:
        base = {'paid_at','amount_micros','customer_name','schema_version'}
        amounts = [None] * len(TOTALS)
        invoice_number = None
    db.execute('INSERT INTO billing_documents VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)', (
        kind, ident, *(value[field] for field in HEADER[1:]), value['created_at'] if kind == 'invoice' else value['paid_at'],
        value.get('revision'), value.get('customer_name'), value.get('schema_version'), invoice_number,
        *amounts, value.get('amount_micros')))
    for position, line in enumerate(value['lines']):
        db.execute(f"INSERT INTO billing_cost_lines VALUES ({','.join('?' for _ in range(4 + len(LINE)))})",
                   (kind,ident,position,_mask(LINE,line),*(line.get(key) for key in LINE)))
        extra = {key: item for key, item in line.items() if key not in LINE}
        if extra:
            put_record(db, 'billing_line_extensions', f'{kind}:{ident}:{position}', extra)
    extra = {key: item for key, item in value.items() if key not in {*HEADER,'lines',*base}}
    if extra:
        put_record(db, 'billing_document_extensions', f'{kind}:{ident}', extra)
    if read_document(db, kind, ident) != value:
        raise ValueError(f'Unmapped {kind} document fields')


def read_defaults(db):
    row = db.execute('SELECT * FROM billing_invoice_defaults WHERE id=1').fetchone()
    return _present(row, DEFAULT_FIELDS) if row else {}


def write_defaults(db, defaults):
    db.execute('INSERT OR REPLACE INTO billing_invoice_defaults VALUES (1,?,?,?,?,?,?,?)',
               (_mask(DEFAULT_FIELDS, defaults), *(defaults.get(field) for field in DEFAULT_FIELDS)))
    if read_defaults(db) != defaults:
        raise ValueError('Unmapped invoice defaults')


def migrate_billing(db):
    for sql in SCHEMA.values():
        db.execute(sql.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
    for prefix, kind, scope in (('invoice:', 'invoice', 'invoices'), ('order-payment:', 'payment', 'payments')):
        for key, value in list_records(db, prefix):
            write_document(db, kind, key.removeprefix(prefix), value)
            delete_record(db, scope, key)
            db.execute('DELETE FROM configuration_records WHERE record_key=?', (key,))
    defaults = read_record(db, 'invoice_defaults')
    if defaults is not None:
        write_defaults(db, defaults)
        delete_record(db, 'invoice_defaults', 'invoice_defaults')
        db.execute("DELETE FROM configuration_records WHERE record_key='invoice_defaults'")
