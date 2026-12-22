"""Named cost positions as integer-money rows."""
import json


SCHEMA = {
    'order_cost_baselines': """CREATE TABLE order_cost_baselines(
        order_uuid TEXT PRIMARY KEY, schema_version INTEGER NOT NULL,
        currency TEXT NOT NULL, legacy_cost_micros INTEGER NOT NULL
    ) STRICT""",
    'order_cost_positions': """CREATE TABLE order_cost_positions(
        order_uuid TEXT NOT NULL REFERENCES order_cost_baselines(order_uuid) ON DELETE CASCADE,
        id TEXT NOT NULL, position INTEGER NOT NULL, description TEXT NOT NULL, quantity_milli INTEGER NOT NULL,
        unit_price_micros INTEGER NOT NULL, total_micros INTEGER NOT NULL,
        PRIMARY KEY(order_uuid,id), UNIQUE(order_uuid,position)
    ) STRICT""",
}
ITEM = ('id','description','quantity_milli','unit_price_micros','total_micros')


def load_costs(db, ident):
    row = db.execute('SELECT * FROM order_cost_baselines WHERE order_uuid=?', (ident,)).fetchone()
    if row is None:
        return None
    result = dict(row)
    result['items'] = [{field: item[field] for field in ITEM} for item in db.execute(
        'SELECT * FROM order_cost_positions WHERE order_uuid=? ORDER BY position', (ident,))]
    return result


def save_costs(db, value):
    ident = value['order_uuid']
    if value.keys() != {'order_uuid','schema_version','currency','legacy_cost_micros','items'}:
        raise ValueError(f'Unmapped order cost fields: {sorted(value)}')
    db.execute('INSERT INTO order_cost_baselines VALUES (?,?,?,?) ON CONFLICT(order_uuid) DO UPDATE SET '
               'legacy_cost_micros=excluded.legacy_cost_micros',
               (ident,value['schema_version'],value['currency'],value['legacy_cost_micros']))
    rows = []
    for position, item in enumerate(value['items']):
        if item.keys() != set(ITEM):
            raise ValueError(f'Unmapped order cost position fields: {sorted(item)}')
        rows.append((ident,item['id'],position,*(item[field] for field in ITEM[1:])))
    db.execute('DELETE FROM order_cost_positions WHERE order_uuid=?', (ident,))
    db.executemany('INSERT INTO order_cost_positions VALUES (?,?,?,?,?,?,?)', rows)


def migrate_costs(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='order_cost_baselines'").fetchone():
        return
    for statement in SCHEMA.values():
        db.execute(statement)
    for row in db.execute("SELECT id,data FROM bridge WHERE id GLOB 'order-costs:*'").fetchall():
        value = json.loads(row['data'])
        if row['id'] != 'order-costs:' + value['order_uuid']:
            raise ValueError('Legacy cost record has a mismatched order identity')
        save_costs(db, value)
        if load_costs(db, value['order_uuid']) != value:
            raise ValueError('Relational order cost migration changed named costs')
        db.execute('DELETE FROM bridge WHERE id=?', (row['id'],))
