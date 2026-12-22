"""Durable heater leases, typed targets and ordered temperature samples."""
import json
from uuid import NAMESPACE_URL, uuid5

from .typed_records import delete_record, get_record, put_record


LEGACY_ATTEMPTS = """CREATE TABLE job_preheat(job_uuid TEXT PRIMARY KEY,
    printer_id TEXT NOT NULL, active INTEGER NOT NULL, data TEXT NOT NULL)"""
HEADER = ('instance_id','version','phase','reason','generation','expires_at')
TARGETS = ('enabled','chamber_target','print_bed_target','preheat_bed_target')
SCOPE = 'preheat_extensions'
STATE = {
    'extended': 'INTEGER', 'skipped': 'INTEGER', 'stable': 'INTEGER', 'conditioning': 'INTEGER',
    'door_open_count': 'INTEGER', 'expected_bed_target': 'REAL', 'previous_bed_target': 'REAL',
    'air_owned': 'INTEGER', 'last_sent_at': 'REAL', 'air_changed_at': 'REAL',
    'air_confirmed': 'INTEGER', 'bed_changed_at': 'REAL', 'bed_owned': 'INTEGER', 'bed_reset_sent': 'INTEGER',
    'bed_reset_started_at': 'REAL', 'bed_target_confirmed': 'INTEGER', 'last_chamber_temp': 'REAL',
    'recovery_temperature': 'REAL', 'skip_conditioning': 'INTEGER', 'successor_job_uuid': 'TEXT',
    'target_conditioning': 'INTEGER',
}
FLAGS = {key for key, kind in STATE.items() if kind == 'INTEGER'} - {'door_open_count'}
STATE_BITS = {key: 1 << bit for bit, key in enumerate(STATE)}
HEADER_SCHEMA = """CREATE TABLE job_preheat(
        job_uuid TEXT PRIMARY KEY, printer_id TEXT NOT NULL, active INTEGER NOT NULL CHECK(active IN (0,1)),
        instance_id TEXT NOT NULL, version INTEGER NOT NULL, phase TEXT NOT NULL, reason TEXT NOT NULL,
        generation TEXT NOT NULL, expires_at REAL NOT NULL"""
LEGACY_TYPED_ATTEMPTS = HEADER_SCHEMA + """, enabled INTEGER NOT NULL CHECK(enabled IN (0,1)),
        chamber_target INTEGER NOT NULL, print_bed_target INTEGER NOT NULL, preheat_bed_target INTEGER NOT NULL
    ) STRICT"""
SCHEMAS = {
    'job_preheat': HEADER_SCHEMA + ') STRICT',
    'job_preheat_plans': """CREATE TABLE job_preheat_plans(
        plan_id TEXT PRIMARY KEY, job_uuid TEXT NOT NULL UNIQUE REFERENCES job_preheat(job_uuid) ON DELETE CASCADE,
        enabled INTEGER NOT NULL CHECK(enabled IN (0,1)),
        chamber_target INTEGER NOT NULL, print_bed_target INTEGER NOT NULL, preheat_bed_target INTEGER NOT NULL
    ) STRICT""",
    'job_preheat_commands': """CREATE TABLE job_preheat_commands(
        command_id TEXT PRIMARY KEY, plan_id TEXT NOT NULL UNIQUE REFERENCES job_preheat_plans(plan_id) ON DELETE CASCADE,
        printer_id TEXT NOT NULL, version INTEGER NOT NULL, generation TEXT NOT NULL,
        kind TEXT NOT NULL CHECK(kind IN ('bed_target','air_mode')), value ANY NOT NULL,
        CHECK ((kind='bed_target' AND typeof(value)='integer') OR (kind='air_mode' AND value='internal'))
    ) STRICT""",
    'job_preheat_runtime_state': """CREATE TABLE job_preheat_runtime_state(
        plan_id TEXT PRIMARY KEY REFERENCES job_preheat_plans(plan_id) ON DELETE CASCADE,
        present INTEGER NOT NULL, pending_known INTEGER NOT NULL CHECK(pending_known IN (0,1)), """
        + ','.join(f'{key} {kind}' for key, kind in STATE.items()) + ') STRICT',
    'job_preheat_samples': """CREATE TABLE job_preheat_samples(
        job_uuid TEXT NOT NULL REFERENCES job_preheat(job_uuid) ON DELETE CASCADE,
        sequence INTEGER NOT NULL, observed_at REAL NOT NULL, temperature REAL NOT NULL,
        PRIMARY KEY(job_uuid,sequence)
    ) STRICT""",
    'manual_preheat_attempts': """CREATE TABLE manual_preheat_attempts(
        job_uuid TEXT PRIMARY KEY, printer_id TEXT NOT NULL, created_at REAL NOT NULL
    ) STRICT""",
    'job_preheat_receipts': """CREATE TABLE job_preheat_receipts(
        request_key TEXT PRIMARY KEY, fingerprint TEXT NOT NULL, job_uuid TEXT NOT NULL
    ) STRICT""",
}
INDEXES = {
    'job_preheat_printer': 'CREATE UNIQUE INDEX job_preheat_printer ON job_preheat(printer_id) WHERE active=1',
}
PLAN_TABLES = {'job_preheat_plans','job_preheat_commands','job_preheat_runtime_state'}


def load_preheat(db, ident, *, old_typed=False):
    row = db.execute('SELECT * FROM job_preheat WHERE job_uuid=?', (ident,)).fetchone()
    if not row:
        return None
    job = {key: row[key] for key in ('job_uuid', 'printer_id', *HEADER)}
    plan = row if old_typed else db.execute('SELECT * FROM job_preheat_plans WHERE job_uuid=?', (ident,)).fetchone()
    job['parameters'] = {key: plan[key] for key in TARGETS}
    job['parameters']['enabled'] = bool(plan['enabled'])
    job['samples'] = [list(row) for row in db.execute(
        'SELECT observed_at,temperature FROM job_preheat_samples WHERE job_uuid=? ORDER BY sequence', (ident,))]
    job.update(get_record(db, SCOPE, ident, {}))
    if not old_typed:
        runtime = db.execute('SELECT * FROM job_preheat_runtime_state WHERE plan_id=?', (plan['plan_id'],)).fetchone()
        if runtime:
            for key, bit in STATE_BITS.items():
                if runtime['present'] & bit:
                    value = runtime[key]
                    job[key] = bool(value) if key in FLAGS and value is not None else value
            if runtime['pending_known']:
                command = db.execute('SELECT command_id,printer_id,version,generation,kind,value '
                                     'FROM job_preheat_commands WHERE plan_id=?', (plan['plan_id'],)).fetchone()
                job['pending'] = dict(command, job_uuid=ident) if command else None
    return job


def save_preheat(db, job, active):
    ident = job['job_uuid']
    if set(job['parameters']) != set(TARGETS):
        raise ValueError(f'Unmapped preheat parameter fields: {sorted(job["parameters"])}')
    columns = ('active', *HEADER)
    values = (active, *(job[key] for key in HEADER))
    db.execute(f"""INSERT INTO job_preheat(job_uuid,printer_id,{','.join(columns)})
        VALUES ({','.join('?' for _ in range(2 + len(columns)))})
        ON CONFLICT(job_uuid) DO UPDATE SET
        {','.join(f'{key}=excluded.{key}' for key in columns)}""", (ident, job['printer_id'], *values))
    plan_id = str(uuid5(NAMESPACE_URL, 'quack-materials/preheat-plan/' + ident))
    db.execute('INSERT OR IGNORE INTO job_preheat_plans VALUES (?,?,?,?,?,?)',
               (plan_id, ident, *(job['parameters'][key] for key in TARGETS)))
    if tuple(db.execute('SELECT enabled,chamber_target,print_bed_target,preheat_bed_target '
                        'FROM job_preheat_plans WHERE plan_id=?', (plan_id,)).fetchone()) != tuple(
                                job['parameters'][key] for key in TARGETS):
        raise ValueError('Preheat planning parameters cannot change for an existing lease')
    pending = job.get('pending')
    db.execute('DELETE FROM job_preheat_commands WHERE plan_id=? AND command_id IS NOT ?',
               (plan_id, pending['command_id'] if pending else None))
    if pending:
        if set(pending) != {'job_uuid','command_id','printer_id','version','generation','kind','value'} or pending['job_uuid'] != ident:
            raise ValueError('Unmapped heater command identity or fields')
        db.execute('INSERT OR IGNORE INTO job_preheat_commands VALUES (?,?,?,?,?,?,?)', (pending['command_id'], plan_id,
            *(pending[key] for key in ('printer_id','version','generation','kind','value'))))
    mask = sum(bit for key,bit in STATE_BITS.items() if key in job)
    db.execute(f"INSERT OR REPLACE INTO job_preheat_runtime_state VALUES ({','.join('?' for _ in range(3 + len(STATE)))})",
               (plan_id, mask, 'pending' in job, *(job.get(key) for key in STATE)))
    old_samples = [list(row) for row in db.execute(
        'SELECT observed_at,temperature FROM job_preheat_samples WHERE job_uuid=? ORDER BY sequence', (ident,))]
    if old_samples != job['samples']:
        db.execute('DELETE FROM job_preheat_samples WHERE job_uuid=?', (ident,))
        db.executemany('INSERT INTO job_preheat_samples VALUES (?,?,?,?)',
                       ((ident, index, *sample) for index, sample in enumerate(job['samples'])))
    extras = {key: value for key, value in job.items()
              if key not in {'job_uuid','printer_id','parameters','samples','pending',*HEADER,*STATE}}
    if extras != get_record(db, SCOPE, ident, {}):
        if extras:
            put_record(db, SCOPE, ident, extras)
        else:
            delete_record(db, SCOPE, ident)


def migrate_preheat(db):
    columns = [row['name'] for row in db.execute('PRAGMA table_info(job_preheat)')]
    if 'data' in columns:
        if columns != ['job_uuid','printer_id','active','data']:
            raise ValueError(f'Unsupported legacy preheat columns: {columns}')
        references = db.execute('PRAGMA foreign_key_list(job_preheat)').fetchall()
        if any(row['table'] != 'jobs' or row['from'] != 'job_uuid' for row in references):
            raise ValueError('Unsupported preheat foreign-key layout')
        attached = [row['sql'] for row in db.execute("SELECT sql FROM sqlite_master WHERE tbl_name='job_preheat' "
            "AND type IN ('index','trigger') AND sql IS NOT NULL AND name!='job_preheat_printer'")]
        if attached:
            raise ValueError('Additional legacy preheat index or trigger requires review')
        old = db.execute('SELECT * FROM job_preheat').fetchall()
        db.execute('DROP TABLE job_preheat')
    elif 'enabled' in columns:
        old_typed = [(row['active'], load_preheat(db, row['job_uuid'], old_typed=True))
                     for row in db.execute('SELECT job_uuid,active FROM job_preheat').fetchall()]
        for column in TARGETS:
            db.execute(f'ALTER TABLE job_preheat DROP COLUMN {column}')
        old = []
    else:
        old = []
    if 'enabled' not in columns:
        old_typed = []
    for sql in SCHEMAS.values():
        db.execute(sql.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
    for sql in INDEXES.values():
        db.execute(sql.replace('CREATE UNIQUE INDEX ', 'CREATE UNIQUE INDEX IF NOT EXISTS ', 1))
    for active, job in old_typed:
        save_preheat(db, job, active)
        if load_preheat(db, job['job_uuid']) != job:
            raise ValueError('Preheat plan migration changed the stored lease')
    for row in old:
        job = json.loads(row['data'])
        if job.get('job_uuid') != row['job_uuid'] or job.get('printer_id') != row['printer_id']:
            raise ValueError('Legacy preheat identity does not match the stored attempt')
        save_preheat(db, job, row['active'])
        if load_preheat(db, row['job_uuid']) != job:
            raise ValueError('Relational preheat migration changed the old lease')
