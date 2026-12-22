"""User-defined local schedules and durable print-order notification delivery."""

import json
import re
from datetime import date, datetime, time, timedelta, timezone
from .reminder_storage import DELIVERY_KEY, RECIPIENT_KEY, SCHEDULE_KEY, read_setting, write_setting


GLOBAL_NOTICE = 'quack_open_orders'
ORDER_NOTICE_PREFIX = 'quack_order_'
DEFAULT_SCHEDULE = {'revision': 0, 'entries': [
    {'start_date': None, 'end_date': None, 'time': '18:00', 'repeat': 'weekly',
     'interval': 1, 'weekdays': list(range(7))}
]}


def optional_date(value):
    if value in ('', None):
        return None
    if not isinstance(value, str) or date.fromisoformat(value).isoformat() != value:
        raise ValueError('Enter an ISO calendar date')
    return value


def normalize_reminder(value):
    if not isinstance(value, dict):
        raise ValueError('Invalid reminder')
    start = optional_date(value.get('start_date'))
    end = optional_date(value.get('end_date'))
    at = value.get('time')
    if not isinstance(at, str) or not re.fullmatch(r'(?:[01]\d|2[0-3]):[0-5]\d', at, re.ASCII):
        raise ValueError('Invalid reminder time')
    repeat = value.get('repeat')
    interval = value.get('interval', 1)
    if repeat not in ('once', 'daily', 'weekly') or type(interval) is not int or not 1 <= interval <= 365:
        raise ValueError('Invalid reminder frequency')
    if not start and (repeat == 'once' or interval > 1):
        raise ValueError('A start date is required for this frequency')
    if start and end and end < start:
        raise ValueError('Reminder end precedes its start')
    weekdays = value.get('weekdays', []) if repeat == 'weekly' else []
    if not isinstance(weekdays, list) or len(weekdays) > 7 or any(type(day) is not int or day not in range(7) for day in weekdays):
        raise ValueError('Invalid reminder weekdays')
    if repeat == 'weekly' and not weekdays:
        raise ValueError('Select at least one weekday')
    return {'start_date': start, 'end_date': end if repeat != 'once' else None, 'time': at,
            'repeat': repeat, 'interval': interval if repeat != 'once' else 1,
            'weekdays': sorted(set(weekdays))}


def reminder_recipient(store):
    with store.connection() as db:
        value = read_setting(db, RECIPIENT_KEY, {})
    user_id = value.get('user_id') if isinstance(value, dict) else None
    return user_id if isinstance(user_id, str) and user_id else None


def save_reminder_schedule(store, request):
    from .store import Conflict

    entries = request.get('entries')
    revision = request.get('revision')
    if not isinstance(entries, list) or len(entries) > 35 or type(revision) is not int:
        raise ValueError('Invalid reminder schedule')
    normalized = [normalize_reminder(entry) for entry in entries]
    with store.connection() as db:
        db.execute('BEGIN IMMEDIATE')
        previous = read_setting(db, SCHEDULE_KEY, DEFAULT_SCHEDULE)
        if normalized == previous['entries']:
            return previous
        if revision != previous['revision']:
            raise Conflict('Der Erinnerungsplan wurde inzwischen geändert. Bitte öffne ihn erneut.')
        result = {'revision': revision + 1, 'entries': normalized}
        write_setting(db, SCHEDULE_KEY, result)
        return result


def occurs(entry, local_minute):
    day = local_minute.date()
    start = date.fromisoformat(entry['start_date']) if entry['start_date'] else None
    end = date.fromisoformat(entry['end_date']) if entry['end_date'] else None
    if (start and day < start) or (end and day > end) or local_minute.time() != time.fromisoformat(entry['time']):
        return False
    if entry['repeat'] == 'once':
        return day == start
    elapsed = (day - start).days if start else 0
    if entry['repeat'] == 'daily':
        return elapsed % entry['interval'] == 0
    weeks = (elapsed + start.weekday()) // 7 if start else 0
    return day.weekday() in entry['weekdays'] and weeks % entry['interval'] == 0


def open_orders(orders):
    return [order for order in orders if not order.get('archived') and order.get('status') in ('active', 'draft')]


def _due_key(entries, minutes):
    for minute in minutes:
        if any(occurs(entry, minute) for entry in entries):
            return minute.replace(tzinfo=None).isoformat(timespec='minutes')
    return ''


def reminder_plan(store, orders, now):
    from .order_intake import order_intake_details

    # Walk real minutes through DST changes. A repeated local minute has the same
    # delivery key for both offsets, and a skipped minute never occurs.
    minute = now.astimezone(timezone.utc).replace(second=0, microsecond=0)
    minutes = [(minute - timedelta(minutes=offset)).astimezone(now.tzinfo) for offset in range(6)]
    with store.connection() as db:
        db.execute('BEGIN')
        global_schedule = read_setting(db, SCHEDULE_KEY, DEFAULT_SCHEDULE)['entries']
        deliveries = read_setting(db, DELIVERY_KEY, {GLOBAL_NOTICE: {'at': '', 'visible': True}})
        targets = {}
        if orders and global_schedule:
            targets[GLOBAL_NOTICE] = (global_schedule, None, None)
        for order in orders:
            ident = order['id']
            intake = order_intake_details(db, ident)
            if intake.get('reminder'):
                targets[ORDER_NOTICE_PREFIX+ident] = ([intake['reminder']], order, intake.get('due_date'))
    dismiss = [ident for ident, record in deliveries.items() if record['visible'] and ident not in targets]
    due = []
    for ident, (entries, order, due_date) in targets.items():
        occurrence = _due_key(entries, minutes)
        if occurrence <= deliveries.get(ident, {}).get('at', ''):
            continue
        if order:
            title = re.sub(r'([\\`*_{}\[\]<>#!|])', r'\\\1', ' '.join(order['title'].split()))
            message = 'Druckauftrag „'+title+'“ ist offen.'
            if due_date:
                message += ' Fällig am '+date.fromisoformat(due_date).strftime('%d.%m.%Y')+'.'
            message += '\n\n[Auftrag öffnen](/dashboard-filament/orders?open_order='+order['id']+')'
            due.append((ident, occurrence, 'Erinnerung an Druckauftrag', message))
        else:
            count = len(orders)
            message = 'Ein Druckauftrag ist offen.' if count == 1 else f'{count} Druckaufträge sind offen.'
            due.append((ident, occurrence, 'Offene Druckaufträge', message+'\n\n[Aufträge öffnen](/dashboard-filament/orders)'))
    return dismiss, due


def record_delivery(store, ident, occurrence=None, persistent=True):
    with store.connection() as db:
        db.execute('BEGIN IMMEDIATE')
        deliveries = read_setting(db, DELIVERY_KEY, {GLOBAL_NOTICE: {'at': '', 'visible': True}})
        if occurrence is None:
            if ident == GLOBAL_NOTICE:
                deliveries[ident]['visible'] = False
            else:
                deliveries.pop(ident, None)
        else:
            deliveries[ident] = {'at': occurrence, 'visible': persistent}
        write_setting(db, DELIVERY_KEY, deliveries)
