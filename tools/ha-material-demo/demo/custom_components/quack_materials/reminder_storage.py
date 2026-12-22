"""Persist global reminder plans, rules, recipients and deliveries by identity."""
from uuid import NAMESPACE_URL, uuid5

from .bridge_records import read_record
from .typed_records import delete_record


SCHEDULE_KEY = 'order_reminder_schedule'
DELIVERY_KEY = 'order_reminder_deliveries'
RECIPIENT_KEY = 'order_reminder_recipient'
SCHEMA = {
    'order_reminder_plans': """CREATE TABLE order_reminder_plans(
        plan_id TEXT PRIMARY KEY, revision INTEGER, recipient_user_id TEXT,
        has_recipient INTEGER NOT NULL DEFAULT 0, has_deliveries INTEGER NOT NULL DEFAULT 0
    ) STRICT""",
    'global_reminder_rules': """CREATE TABLE global_reminder_rules(
        rule_id TEXT PRIMARY KEY, plan_id TEXT NOT NULL REFERENCES order_reminder_plans(plan_id),
        position INTEGER NOT NULL, start_date TEXT, end_date TEXT, at_time TEXT NOT NULL,
        repeat_type TEXT NOT NULL, interval_days INTEGER NOT NULL CHECK(interval_days BETWEEN 1 AND 365),
        UNIQUE(plan_id, position)
    ) STRICT""",
    'global_reminder_weekdays': """CREATE TABLE global_reminder_weekdays(
        rule_id TEXT NOT NULL REFERENCES global_reminder_rules(rule_id) ON DELETE CASCADE,
        weekday INTEGER NOT NULL CHECK(weekday BETWEEN 0 AND 6), PRIMARY KEY(rule_id, weekday)
    ) STRICT""",
    'order_reminder_deliveries': """CREATE TABLE order_reminder_deliveries(
        notification_id TEXT PRIMARY KEY, occurrence TEXT NOT NULL,
        visible INTEGER NOT NULL CHECK(visible IN (0,1))
    ) STRICT""",
}
PLAN = 'open_orders'
RULE_FIELDS = ('start_date', 'end_date', 'time', 'repeat', 'interval')


def read_setting(db, key, fallback):
    plan = db.execute('SELECT * FROM order_reminder_plans WHERE plan_id=?', (PLAN,)).fetchone()
    if not plan:
        return fallback
    if key == RECIPIENT_KEY:
        return {'user_id': plan['recipient_user_id']} if plan['has_recipient'] else fallback
    if key == DELIVERY_KEY:
        return {ident: {'at': occurrence, 'visible': bool(visible)} for ident, occurrence, visible in db.execute(
            'SELECT * FROM order_reminder_deliveries')} if plan['has_deliveries'] else fallback
    if plan['revision'] is None:
        return fallback
    weekdays = {}
    for rule_id, day in db.execute('SELECT rule_id,weekday FROM global_reminder_weekdays ORDER BY weekday'):
        weekdays.setdefault(rule_id, []).append(day)
    entries = [dict(zip(RULE_FIELDS, rule[1:]), weekdays=weekdays.get(rule[0], [])) for rule in db.execute(
        'SELECT rule_id,start_date,end_date,at_time,repeat_type,interval_days FROM global_reminder_rules '
        'WHERE plan_id=? ORDER BY position', (PLAN,))]
    return {'revision': plan['revision'], 'entries': entries}


def write_setting(db, key, value):
    db.execute('INSERT OR IGNORE INTO order_reminder_plans(plan_id) VALUES (?)', (PLAN,))
    if key == RECIPIENT_KEY:
        db.execute('UPDATE order_reminder_plans SET recipient_user_id=?,has_recipient=1 WHERE plan_id=?',
                   (value['user_id'], PLAN))
    elif key == DELIVERY_KEY:
        db.execute('UPDATE order_reminder_plans SET has_deliveries=1 WHERE plan_id=?', (PLAN,))
        db.execute('DELETE FROM order_reminder_deliveries')
        db.executemany('INSERT INTO order_reminder_deliveries VALUES (?,?,?)',
                       ((ident, record['at'], record['visible']) for ident, record in value.items()))
    else:
        db.execute('UPDATE order_reminder_plans SET revision=? WHERE plan_id=?', (value['revision'], PLAN))
        db.execute('DELETE FROM global_reminder_rules WHERE plan_id=?', (PLAN,))
        for position, entry in enumerate(value['entries']):
            ident = str(uuid5(NAMESPACE_URL, f'quack-materials/global-reminder/{PLAN}/{position}'))
            db.execute('INSERT INTO global_reminder_rules VALUES (?,?,?,?,?,?,?,?)',
                       (ident, PLAN, position, *(entry[field] for field in RULE_FIELDS)))
            db.executemany('INSERT INTO global_reminder_weekdays VALUES (?,?)', ((ident, day) for day in entry['weekdays']))


def migrate_reminders(db):
    for statement in SCHEMA.values():
        db.execute(statement.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
    for key, scope in ((SCHEDULE_KEY, 'reminder_schedule'), (DELIVERY_KEY, 'reminder_deliveries'),
                       (RECIPIENT_KEY, 'reminder_recipient')):
        original = read_record(db, key)
        if original is not None:
            write_setting(db, key, original)
            if read_setting(db, key, None) != original:
                raise ValueError(f'Legacy reminder fields require mapping: {key}')
            delete_record(db, scope, key)
            db.execute('DELETE FROM configuration_records WHERE record_key=?', (key,))
