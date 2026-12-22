"""Editable order components, ordered sketches and reminder schedules."""
import json


PREFIX = 'order_intake:'
SCHEMA = {
    'order_details': """CREATE TABLE order_details(
        order_id TEXT PRIMARY KEY, due_date TEXT, has_sketch INTEGER NOT NULL,
        has_components INTEGER NOT NULL) STRICT""",
    'order_components': """CREATE TABLE order_components(
        order_id TEXT NOT NULL REFERENCES order_details(order_id) ON DELETE CASCADE,
        component_id TEXT NOT NULL, position INTEGER NOT NULL,
        url TEXT, title TEXT, notes TEXT, has_sketch INTEGER NOT NULL,
        PRIMARY KEY(order_id,component_id), UNIQUE(order_id,position)) STRICT""",
    'order_sketch_points': """CREATE TABLE order_sketch_points(
        order_id TEXT NOT NULL REFERENCES order_details(order_id) ON DELETE CASCADE,
        section TEXT NOT NULL, stroke INTEGER NOT NULL, point INTEGER NOT NULL,
        x INTEGER NOT NULL CHECK(x BETWEEN 0 AND 1000), y INTEGER NOT NULL CHECK(y BETWEEN 0 AND 500),
        PRIMARY KEY(order_id,section,stroke,point)) STRICT""",
    'order_reminder_rules': """CREATE TABLE order_reminder_rules(
        order_id TEXT PRIMARY KEY REFERENCES order_details(order_id) ON DELETE CASCADE,
        start_date TEXT, end_date TEXT, at_time TEXT NOT NULL, repeat_type TEXT NOT NULL,
        interval_days INTEGER NOT NULL) STRICT""",
    'order_reminder_weekdays': """CREATE TABLE order_reminder_weekdays(
        order_id TEXT NOT NULL REFERENCES order_reminder_rules(order_id) ON DELETE CASCADE,
        weekday INTEGER NOT NULL CHECK(weekday BETWEEN 0 AND 6), PRIMARY KEY(order_id,weekday)) STRICT""",
}


def due_dates(db):
    return dict(db.execute('SELECT order_id,due_date FROM order_details'))


def load_details(db, ident):
    order = db.execute('SELECT * FROM order_details WHERE order_id=?', (ident,)).fetchone()
    if not order:
        return {'components': [], 'sketch': []}
    drawings = {}
    for row in db.execute('SELECT section,stroke,x,y FROM order_sketch_points '
                          'WHERE order_id=? ORDER BY section,stroke,point', (ident,)):
        strokes = drawings.setdefault(row['section'], [])
        if row['stroke'] == len(strokes):
            strokes.append([])
        strokes[row['stroke']].append([row['x'], row['y']])
    details = {}
    if order['has_sketch']:
        details['sketch'] = drawings.get('', [])
    if order['has_components']:
        details['components'] = []
        for component in db.execute('SELECT * FROM order_components WHERE order_id=? ORDER BY position', (ident,)):
            item = {key: component[key] for key in ('url', 'title', 'notes') if component[key] is not None}
            item['id'] = component['component_id']
            if component['has_sketch']:
                item['sketch'] = drawings.get(item['id'], [])
            details['components'].append(item)
    if order['due_date'] is not None:
        details['due_date'] = order['due_date']
    reminder = db.execute('SELECT * FROM order_reminder_rules WHERE order_id=?', (ident,)).fetchone()
    if reminder:
        weekdays = [row[0] for row in db.execute(
            'SELECT weekday FROM order_reminder_weekdays WHERE order_id=? ORDER BY weekday', (ident,))]
        details['reminder'] = dict(start_date=reminder['start_date'], end_date=reminder['end_date'],
            time=reminder['at_time'], repeat=reminder['repeat_type'], interval=reminder['interval_days'], weekdays=weekdays)
    return details


def save_details(db, ident, details):
    db.execute('DELETE FROM order_details WHERE order_id=?', (ident,))
    db.execute('INSERT INTO order_details VALUES (?,?,?,?)',
               (ident, details.get('due_date'), 'sketch' in details, 'components' in details))
    drawings = {'': details.get('sketch', [])}
    for position, component in enumerate(details.get('components', [])):
        db.execute('INSERT INTO order_components VALUES (?,?,?,?,?,?,?)',
                   (ident, component['id'], position, *(component.get(key) for key in ('url', 'title', 'notes')),
                    'sketch' in component))
        drawings[component['id']] = component.get('sketch', [])
    db.executemany('INSERT INTO order_sketch_points VALUES (?,?,?,?,?,?)',
                   ((ident, section, stroke, point, x, y)
                    for section, strokes in drawings.items() for stroke, points in enumerate(strokes)
                    for point, (x, y) in enumerate(points)))
    if 'reminder' in details:
        rule = details['reminder']
        db.execute('INSERT INTO order_reminder_rules VALUES (?,?,?,?,?,?)',
                   (ident, *(rule[key] for key in ('start_date','end_date','time','repeat','interval'))))
        db.executemany('INSERT INTO order_reminder_weekdays VALUES (?,?)',
                       ((ident, day) for day in rule['weekdays']))
    if load_details(db, ident) != details:
        raise ValueError(f'Unmapped legacy order intake fields: {sorted(details)}')


def migrate_order_details(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='order_details'").fetchone():
        return
    for statement in SCHEMA.values():
        db.execute(statement)
    for row in db.execute("SELECT id,data FROM bridge WHERE id GLOB 'order_intake:*'").fetchall():
        save_details(db, row['id'][len(PREFIX):], json.loads(row['data']))
        db.execute('DELETE FROM bridge WHERE id=?', (row['id'],))
