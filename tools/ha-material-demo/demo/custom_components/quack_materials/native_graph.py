"""Relational persistence of version 8 native inventory rows."""
import json


REFERENCES = {
    'spool_identifiers': {'spool_id': 'spools'},
    'customer_orders': {'customer_id': 'customers'},
    'print_jobs': {'customer_order_id': 'customer_orders'},
    'allocations': {'job_id': 'print_jobs', 'spool_id': 'spools'},
    'job_identifiers': {'job_id': 'print_jobs'},
    'stock_events': {'job_id': 'print_jobs', 'spool_id': 'spools', 'allocation_id': 'allocations'},
    'print_job_manual_overrides': {'job_id': 'print_jobs'},
}


def definitions():
    from .provider import COLUMNS, KEYS, NUMBERS
    for table, names in COLUMNS.items():
        fields = names.split()
        keys = KEYS.get(table, ('id',))
        declarations = []
        for field in fields:
            if field in ('diameter_mm', 'density_g_cm3'):
                data_type = 'REAL'
            elif (field in NUMBERS or field.endswith(('_micros', '_seconds', '_watts', '_basis_points'))
                  or field.startswith('bill_') or table == 'inventory_settings' and field == 'id'):
                data_type = 'INTEGER'
            else:
                data_type = 'TEXT'
            required = ' NOT NULL' if field in keys else ''
            declarations.append(field + ' ' + data_type + required)
        relations = [f'FOREIGN KEY({field}) REFERENCES native_{target}(id) DEFERRABLE INITIALLY DEFERRED'
                     for field, target in REFERENCES.get(table, {}).items()]
        yield table, fields, keys, [
            'position INTEGER NOT NULL', 'present INTEGER NOT NULL', *declarations,
            f"PRIMARY KEY({','.join(keys)})", *relations,
        ]


def create_schema(db):
    db.execute('CREATE TABLE native_schema (version INTEGER PRIMARY KEY CHECK(version=8)) STRICT')
    for table, _, _, declaration in definitions():
        db.execute(f"CREATE TABLE native_{table} ({','.join(declaration)}) STRICT")
        for field in REFERENCES.get(table, {}):
            db.execute(f'CREATE INDEX native_{table}_by_{field} ON native_{table}({field})')


def load_graph(db):
    header = db.execute('SELECT version FROM native_schema').fetchone()
    if not header:
        return None
    result = {}
    for table, fields, _, _ in definitions():
        result[table] = table_rows(db, table, fields)
    return {'schema_version': header[0], 'tables': result}


def table_rows(db, table, fields=None):
    if fields is None:
        from .provider import COLUMNS
        fields = COLUMNS[table].split()
    rows = db.execute(f"SELECT present,{','.join(fields)} FROM native_{table} ORDER BY position")
    masks = tuple(1 << bit for bit in range(len(fields)))
    return [{field: value for field, mask, value in zip(fields, masks, values) if present & mask}
            for present, *values in rows]


def save_graph(db, graph):
    db.execute('INSERT OR IGNORE INTO native_schema VALUES (?)', (graph['schema_version'],))
    for table, fields, keys, _ in definitions():
        name = f'native_{table}'
        incoming = {tuple(row[field] for field in keys): (position, row)
                    for position, row in enumerate(graph['tables'][table])}
        current = {tuple(row[field] for field in keys): tuple(row)
                   for row in db.execute(f'SELECT * FROM {name}')}
        db.executemany(f"DELETE FROM {name} WHERE {' AND '.join(field + '=?' for field in keys)}",
                       current.keys() - incoming.keys())
        columns = ('position', 'present', *fields)
        sql = (f"INSERT INTO {name} ({','.join(columns)}) VALUES ({','.join('?' for _ in columns)})"
               f" ON CONFLICT({','.join(keys)}) DO UPDATE SET "
               + ','.join(f'{field}=excluded.{field}' for field in columns if field not in keys))
        for identity, (position, row) in incoming.items():
            present = sum(1 << bit for bit, field in enumerate(fields) if field in row)
            values = (position, present, *(row.get(field) for field in fields))
            if values != current.get(identity):
                db.execute(sql, values)


def migrate_graph(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='native_schema'").fetchone():
        return
    create_schema(db)
    old = db.execute("SELECT data FROM bridge WHERE id='native'").fetchone()
    if not old:
        return
    graph = json.loads(old[0])
    for order in graph['tables']['customer_orders']:
        if type(order.get('archived')) is bool:
            order['archived'] = int(order['archived'])
    save_graph(db, graph)
    if load_graph(db) != graph:
        raise ValueError('Relational inventory migration changed native rows')
    db.execute("DELETE FROM bridge WHERE id='native'")
