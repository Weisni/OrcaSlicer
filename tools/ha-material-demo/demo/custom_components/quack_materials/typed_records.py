"""Typed child rows for variable telemetry and historical response extensions."""
import math


SCHEMA = {
    'record_headers': """CREATE TABLE record_headers(
        scope TEXT NOT NULL, owner TEXT NOT NULL, PRIMARY KEY(scope,owner)
    ) STRICT""",
    'record_values': """CREATE TABLE record_values(
        scope TEXT NOT NULL, owner TEXT NOT NULL,
        node INTEGER NOT NULL, parent INTEGER, member TEXT,
        kind TEXT NOT NULL CHECK(kind IN ('object','array','null','boolean','integer','wide_integer','real','text')),
        integer_value INTEGER, real_value REAL, text_value TEXT,
        PRIMARY KEY(scope,owner,node),
        FOREIGN KEY(scope,owner) REFERENCES record_headers(scope,owner) ON DELETE CASCADE,
        FOREIGN KEY(scope,owner,parent) REFERENCES record_values(scope,owner,node) ON DELETE CASCADE,
        CHECK ((node=0 AND parent IS NULL AND member IS NULL) OR (node>0 AND parent>=0 AND parent<node)),
        CHECK (
            (kind IN ('object','array','null') AND integer_value IS NULL AND real_value IS NULL AND text_value IS NULL)
            OR (kind='boolean' AND integer_value IN (0,1) AND real_value IS NULL AND text_value IS NULL)
            OR (kind='integer' AND integer_value IS NOT NULL AND real_value IS NULL AND text_value IS NULL)
            OR (kind='real' AND integer_value IS NULL AND real_value IS NOT NULL AND text_value IS NULL)
            OR (kind IN ('wide_integer','text') AND integer_value IS NULL AND real_value IS NULL AND text_value IS NOT NULL)
        )
    ) STRICT""",
}


def create_record_schema(db):
    for sql in SCHEMA.values():
        db.execute(sql.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))


def _encoded(value):
    kind = type(value)
    if kind is dict:
        return 'object', None, None, None
    if kind is list:
        return 'array', None, None, None
    if value is None:
        return 'null', None, None, None
    if kind is bool:
        return 'boolean', int(value), None, None
    if kind is int and -(2**63) <= value < 2**63:
        return 'integer', value, None, None
    if kind is int:
        return 'wide_integer', None, None, str(value)
    if kind is float and math.isfinite(value):
        return 'real', None, value, None
    if kind is str:
        return 'text', None, None, value
    raise ValueError(f'Unsupported typed record value: {kind.__name__}')


def _rows(scope, owner, value):
    rows = []
    stack = [(None, None, value)]
    while stack:
        parent, member, item = stack.pop()
        index = len(rows)
        rows.append((scope, owner, index, parent, member, *_encoded(item)))
        if type(item) is dict:
            stack.extend((index, name, child) for name, child in reversed(item.items()))
        elif type(item) is list:
            stack.extend((index, None, child) for child in reversed(item))
    return rows


def put_record(db, scope, owner, value):
    rows = _rows(scope, owner, value)
    db.execute('INSERT OR IGNORE INTO record_headers VALUES (?,?)', (scope, owner))
    db.execute('DELETE FROM record_values WHERE scope=? AND owner=?', (scope, owner))
    db.executemany('INSERT INTO record_values VALUES (?,?,?,?,?,?,?,?,?)', rows)


def delete_record(db, scope, owner):
    db.execute('DELETE FROM record_headers WHERE scope=? AND owner=?', (scope, owner))


def get_record(db, scope, owner, default=None):
    values = {}
    factories = {
        'object': lambda i, r, t: {}, 'array': lambda i, r, t: [],
        'null': lambda i, r, t: None, 'boolean': lambda i, r, t: bool(i),
        'integer': lambda i, r, t: i, 'wide_integer': lambda i, r, t: int(t),
        'real': lambda i, r, t: r, 'text': lambda i, r, t: t,
    }
    for index, parent, member, kind, i, r, t in db.execute(
        'SELECT node,parent,member,kind,integer_value,real_value,text_value FROM record_values '
        'WHERE scope=? AND owner=? ORDER BY node', (scope, owner),
    ):
        value = values[index] = factories[kind](i, r, t)
        if parent is not None:
            target = values[parent]
            if isinstance(target, list) and member is None:
                target.append(value)
            elif isinstance(target, dict) and isinstance(member, str) and member not in target:
                target[member] = value
            else:
                raise ValueError('Typed record contains an invalid child')
    return values.get(0, default)
