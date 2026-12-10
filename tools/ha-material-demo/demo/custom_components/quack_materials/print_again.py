"""Inherit a completed Quack material plan for an observed printer repeat."""
import json
from datetime import datetime, timezone

from .consumption import number
from .native_bridge import stamp
from .provider import DEFAULTS


def name_key(value):
    """Bambu may expose the same dispatch name with spaces or underscores."""
    return ' '.join(value.replace('_', ' ').split()) if isinstance(value, str) else ''


def timestamp(value):
    try:
        result = value if isinstance(value, datetime) else datetime.fromisoformat(value.replace('Z', '+00:00'))
        return result.astimezone(timezone.utc) if result.tzinfo else None
    except (AttributeError, ValueError, TypeError):
        return None


def recover_repeat_plan(store, recovery, state, name, telemetry, report):
    """Bootstrap an old unallocated attempt only under the existing policy.

    The recovery gate normally requires a provider plan before considering its
    checkpoint. Installation can encounter an observed repeat with no plan yet.
    Stage its plan in a savepoint and keep it only if the unchanged continuity
    policy can identify this exact active attempt; otherwise undo every change.
    """
    if str(state).lower() not in ('running', 'pause'):
        return False
    with store.connection() as db:
        db.execute('BEGIN IMMEDIATE')
        observation = db.execute('SELECT job_uuid FROM observations WHERE provider=?', (recovery.provider,)).fetchone()
        if not observation or not observation['job_uuid']:
            return False
        record = recovery._load(db, observation['job_uuid'])
        if (not record or not record['pending'] or record['reason'] != 'identity_unproven' or
                record['requires_confirmation'] or not (record.get('observed') or {}).get('fresh')):
            return False
        observed = record['observed']
        if (record.get('session_boot_at') != recovery.boot_at.isoformat() or
                observed['state'] != str(state).strip().lower() or observed['name'] != str(name).strip()[:256] or
                report.get('status_restored') or report.get('name_restored') or
                recovery._progress(telemetry or {}) != observed['progress']):
            return False
        for field in ('status_reported_at', 'name_reported_at'):
            when = timestamp(report.get(field))
            if not when or when < recovery.boot_at or when.isoformat() != observed.get(field):
                return False
        db.execute('SAVEPOINT repeat_plan_bootstrap')
        adopted = adopt_repeat(store, db, observation['job_uuid'], name, telemetry, report)
        quality = recovery._continuity(db, record, record['observed']) if adopted else None
        if not quality:
            db.execute('ROLLBACK TO repeat_plan_bootstrap')
        db.execute('RELEASE repeat_plan_bootstrap')
        return bool(quality)


def adopt_repeat(store, db, ident, name, telemetry, report):
    """Enrich this UUID atomically; leave uncertain observations unallocated."""
    physical = store.settings.get('provider_printer_id')
    if store.settings.get('track_print_again', True) is False or not physical:
        return False
    key = name_key(name)
    if not key or key.lower() in ('observed p2s print', 'observed printer job', 'unknown', 'unavailable'):
        return False
    job = db.execute('SELECT * FROM jobs WHERE uuid=?', (ident,)).fetchone()
    origin = db.execute('SELECT source FROM origins WHERE job_uuid=?', (ident,)).fetchone()
    if (not job or job['state'] not in ('printing', 'paused') or job['settlement'] or
            json.loads(job['allocations']) or not origin or origin['source'] != 'printer_observation'):
        return False
    if db.execute('SELECT 1 FROM provider_dispatch WHERE job_uuid=?', (ident,)).fetchone():
        return False
    start = timestamp(job['created_at'])
    telemetry = telemetry if isinstance(telemetry, dict) else {}
    percent = number(telemetry.get('progress_percent'), 100)
    if percent is None or not 0 < percent < 100:
        return False
    for field, data in (('progress_observed_at', telemetry), ('name_reported_at', report), ('status_reported_at', report)):
        if data.get(field) is not None:
            when = timestamp(data[field])
            if not when or not start or when < start or not -5 <= (datetime.now(timezone.utc)-when).total_seconds() <= 90:
                return False
    if report.get('name_restored') or report.get('status_restored'):
        return False

    candidates = db.execute('''SELECT j.*, d.print_name, d.bindings FROM jobs j
        JOIN provider_dispatch d ON d.job_uuid=j.uuid
        WHERE j.uuid<>? AND d.printer_id=? AND d.status='terminal'
          AND j.state='completed' AND j.settlement IS NOT NULL
        ORDER BY j.created_at DESC, j.rowid DESC''', (ident, physical)).fetchall()
    template = None
    for candidate in candidates:
        # A generic project label may cover several plates. The actual dispatch
        # filename is stronger evidence and must not be overridden by that label.
        if key != name_key(candidate['print_name']):
            continue
        settlement = json.loads(candidate['settlement'])
        if settlement.get('outcome') != 'completed':
            continue
        # updated_at also changes on later cost/consumption corrections. Only
        # immutable lifecycle evidence establishes completion before this start.
        terminal = db.execute('''SELECT created_at FROM events
            WHERE json_extract(data,'$.uuid')=? AND
              ((kind='observed_terminal' AND json_extract(data,'$.outcome')='finish') OR
               (kind='job_settlement' AND json_extract(data,'$.settlement.outcome')='completed'))
            ORDER BY id LIMIT 1''', (candidate['uuid'],)).fetchone()
        completed = timestamp(terminal['created_at']) if terminal else None
        if not completed:
            return False  # Do not silently fall back to an older unknown plan.
        if not start or completed > start:
            continue
        template = candidate
        break
    if template is None:
        return False
    planned = json.loads(template['allocations'])
    bindings = json.loads(template['bindings'])
    if not planned or not bindings:
        return False
    allocations, totals, indices = [], {}, set()
    other = [json.loads(r['allocations']) for r in db.execute('SELECT allocations FROM jobs WHERE settlement IS NULL AND uuid<>?', (ident,))]
    for old in planned:
        amount, index = old.get('weight_mg'), old.get('filament_index')
        if type(amount) is not int or not 0 < amount <= 10**10 or type(index) is not int or index < 0 or index in indices:
            return False
        indices.add(index)
        slot = db.execute('SELECT * FROM slots WHERE id=?', (old.get('slot'),)).fetchone()
        if (not slot or slot['id'] not in store.active_slots or slot['spool_uuid'] != old.get('spool_uuid') or
                slot['revision'] != old.get('binding_revision')):
            return False
        matches = [b for b in bindings if b.get('filament_index') == index]
        if len(matches) != 1 or any(matches[0].get(k) != v for k, v in
                (('slot', slot['id']), ('spool_uuid', slot['spool_uuid']), ('revision', slot['revision']))):
            return False
        if any(a.get('slot') == slot['id'] for group in other for a in group):
            return False
        roll = db.execute('SELECT * FROM spools WHERE uuid=?', (slot['spool_uuid'],)).fetchone()
        if not roll:
            return False
        metadata = json.loads(roll['data'])
        if metadata.get('status') in ('archived', 'empty'):
            return False
        total = totals.get(roll['uuid'], 0) + amount
        reserved = sum(a['weight_mg'] for group in other for a in group if a['spool_uuid'] == roll['uuid'])
        if total > roll['remaining_mg']-reserved:
            return False
        totals[roll['uuid']] = total
        allocations.append({k: old[k] for k in ('slot', 'spool_uuid', 'weight_mg', 'binding_revision', 'material_preset', 'color', 'filament_index')})

    # Inherit only plan/rate configuration; projection creates new allocation IDs.
    row = db.execute("SELECT data FROM bridge WHERE id='native'").fetchone()
    bundle = json.loads(row['data']) if row else None
    if bundle is not None:
        rows = bundle['tables']['print_jobs']
        source = next((r for r in rows if r['id'] == template['uuid']), {})
        native = next((r for r in rows if r['id'] == ident), None)
        if native is None:
            native = dict(DEFAULTS['print_jobs'], id=ident, idempotency_key='ha:'+ident,
                          job_name=name, state=job['state'], created_at=job['created_at'], updated_at=stamp())
            rows.append(native)
        for field in ('project_path', 'printer_id', 'cost_currency', 'electricity_price_per_kwh_micros',
                      'machine_power_watts', 'estimated_runtime_seconds', 'machine_wear_per_hour_micros',
                      'maintenance_per_hour_micros', 'repair_reserve_per_hour_micros'):
            if field in source:
                native[field] = source[field]
        db.execute("UPDATE bridge SET data=? WHERE id='native'", (json.dumps(bundle),))
    db.execute('UPDATE jobs SET allocations=?,name=?,updated_at=? WHERE uuid=?', (json.dumps(allocations), name, stamp(), ident))
    # Quack supplied the inherited material plan; the audit retains panel origin.
    db.execute("UPDATE origins SET source='quack_provider' WHERE job_uuid=?", (ident,))
    db.execute('INSERT INTO provider_dispatch VALUES (?,?,?,?,?,?)', (ident, physical, 'observing', name, json.dumps(bindings), stamp()))
    # This attempt was already observed before its plan became known. Preserve
    # that start boundary so the accepted sensor sample is not older than a
    # newly invented provider start and lost from cancellation estimation.
    db.execute('INSERT INTO events(kind,data,created_at) VALUES (?,?,?)',
        ('observed_provider_start', json.dumps(dict(uuid=ident, provider='duck-poop',
         identity_quality='completed_template_and_slot_bindings')), job['created_at']))
    store.event(db, 'observed_repeat_adopted', dict(uuid=ident, template_uuid=template['uuid'],
        trigger='printer_panel_repeat', name=name, planned_mg=totals, consumption_quality='estimated', printer_commands_sent=False))
    return True
