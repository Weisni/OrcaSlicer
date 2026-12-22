"""Credential-free, versioned inventory recovery bundles."""
import hashlib
import json
import shutil
import tempfile
from datetime import datetime, timezone
from pathlib import Path

from .store import Store
from .topology import validate_deactivation
from .preheat_storage import (SCHEMAS as PREHEAT_SCHEMAS, INDEXES as PREHEAT_INDEXES, LEGACY_ATTEMPTS,
                              LEGACY_TYPED_ATTEMPTS, PLAN_TABLES)
from .material_journal import SCHEMA as JOURNAL_SCHEMA
from .native_graph import definitions
from .order_details_storage import SCHEMA as ORDER_DETAILS_SCHEMA
from .profile_storage import SCHEMA as PROFILE_SCHEMA
from .profile_families import SCHEMA as FAMILY_SCHEMA
from .typed_records import SCHEMA as RECORD_SCHEMA
from .job_settlements import SCHEMA as SETTLEMENT_SCHEMA
from .order_cost_storage import SCHEMA as ORDER_COST_SCHEMA
from .dispatch_storage import SCHEMA as DISPATCH_SCHEMA
from .receipt_storage import SCHEMA as RECEIPT_SCHEMA
from .assignment_storage import SCHEMA as ASSIGNMENT_SCHEMA, LEGACY_SCHEMA as EXTRA_SCHEMAS
from .ams_storage import SCHEMA as AMS_SCHEMA
from .account_storage import SCHEMA as ACCOUNT_SCHEMA
from .reminder_storage import SCHEMA as REMINDER_SCHEMA
from .billing_storage import SCHEMA as BILLING_SCHEMA
from .filament_catalog_storage import SCHEMA as CATALOG_SCHEMA
from .restart_storage import SCHEMA as REVIEW_SCHEMA

CORE_TABLES = ('spools','slots','jobs','events','observations','joblinks','bridge',
               'receipts','origins','provider_dispatch','material_profiles','material_profile_variants',
               'material_profile_contents','stockless_print_attempts')
MAX_BYTES = 64 * 1024 * 1024
PRIVATE_ACCOUNT_TABLES = set(ACCOUNT_SCHEMA) - {'nfc_roll_labels'}


def relational_tables():
    return {*JOURNAL_SCHEMA, *ORDER_DETAILS_SCHEMA, *PROFILE_SCHEMA, *FAMILY_SCHEMA, *RECORD_SCHEMA, *SETTLEMENT_SCHEMA,
            *ORDER_COST_SCHEMA, *DISPATCH_SCHEMA, *RECEIPT_SCHEMA, *ASSIGNMENT_SCHEMA, *AMS_SCHEMA, *REMINDER_SCHEMA,
            *BILLING_SCHEMA, *CATALOG_SCHEMA, *REVIEW_SCHEMA,
            'nfc_roll_labels',
            'configuration_records',
            'job_allocations', 'material_balances', 'native_schema', 'roll_metadata',
            'roll_rainbow_colors',
            *('native_' + name for name, *_ in definitions())}


def canonical(value):
    return json.dumps(value,sort_keys=True,separators=(',',':'),ensure_ascii=False,allow_nan=False).encode('utf-8')


def checksum(tables):
    return hashlib.sha256(canonical(tables)).hexdigest()


def export_recovery(store):
    """Read one transaction; exclude credentials, HA config and unrelated files."""
    tables={}
    with store.connection() as db:
        db.execute('BEGIN')
        present={r[0] for r in db.execute("SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'")}
        present.difference_update(PRIVATE_ACCOUNT_TABLES)
        if present-set(CORE_TABLES)-set(EXTRA_SCHEMAS)-set(PREHEAT_SCHEMAS)-relational_tables():
            raise ValueError('Update recovery support before exporting this database schema')
        for name in sorted(present):
            columns=[r[1] for r in db.execute('PRAGMA table_info('+name+')')]
            rows=[list(row) for row in db.execute('SELECT * FROM '+name+' ORDER BY rowid')]
            tables[name]={'columns':columns,'rows':rows}
    result={'format':'quack-ha-recovery','version':2,'created_at':datetime.now(timezone.utc).isoformat(),
        'tables':tables,'sha256':checksum(tables)}
    if len(canonical(result)) > MAX_BYTES:
        raise ValueError('Recovery export exceeds 64 MiB; use a consistent HA backup instead')
    return result


def restore_recovery(bundle, destination, settings=None):
    """Validate in isolation, then create a NEW database. Never replace live data."""
    destination=Path(destination)
    if destination.exists():raise FileExistsError('Restore destination already exists')
    if (not isinstance(bundle,dict) or set(bundle)!={'format','version','created_at','tables','sha256'}
            or bundle['format']!='quack-ha-recovery' or type(bundle['version']) is not int or bundle['version'] not in (1, 2)):
        raise ValueError('Unsupported recovery bundle')
    if len(canonical(bundle))>MAX_BYTES or not isinstance(bundle['tables'],dict):
        raise ValueError('Invalid recovery size or tables')
    tables=bundle['tables']
    legacy = bundle['version'] == 1
    expected = set() if legacy else relational_tables()
    for theme in (FAMILY_SCHEMA, REMINDER_SCHEMA, BILLING_SCHEMA, CATALOG_SCHEMA, REVIEW_SCHEMA):
        if not legacy and not theme.keys() & tables.keys():
            expected.difference_update(theme)
    extra = {**EXTRA_SCHEMAS}
    if legacy:
        extra.update((name, sql) for name, sql in PREHEAT_SCHEMAS.items()
                     if name not in PLAN_TABLES | {'job_preheat_samples'})
        extra['job_preheat'] = LEGACY_ATTEMPTS
    elif 'job_preheat' in tables and not PLAN_TABLES & tables.keys():
        extra.update((name, sql) for name, sql in PREHEAT_SCHEMAS.items() if name not in PLAN_TABLES)
        extra['job_preheat'] = LEGACY_TYPED_ATTEMPTS
    else:
        extra.update(PREHEAT_SCHEMAS)
    required = set(CORE_TABLES)-{'material_profiles','material_profile_variants','material_profile_contents','stockless_print_attempts'}
    if not legacy:
        required.difference_update({'bridge','receipts'})
    if not (required | expected) <= set(tables) or set(tables)-set(CORE_TABLES)-set(extra)-expected:
        raise ValueError('Unsupported recovery tables')
    if checksum(tables)!=bundle['sha256']:raise ValueError('Recovery checksum mismatch')
    destination.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='quack-restore-',dir=destination.parent) as temporary:
        staged=Path(temporary)/'inventory.sqlite3'
        restored=Store(staged,seed_demo=False,settings=settings or {'mode':'pilot'}, _restore_legacy=legacy)
        with restored.connection() as db:
            for name,statement in extra.items():
                if name in tables:db.execute(statement)
            if 'job_preheat' in tables:
                for statement in PREHEAT_INDEXES.values():db.execute(statement)
            db.execute('BEGIN IMMEDIATE')
            db.execute('PRAGMA defer_foreign_keys=ON')
            triggers = list(db.execute("SELECT name,sql FROM sqlite_master WHERE type='trigger' AND "
                                       "(name GLOB 'reserve_material_*' OR name GLOB 'material_journal_*')"))
            for name, _ in triggers:
                db.execute('DROP TRIGGER ' + name)
            # Restore SQL comes only from the installed schema and allowlisted
            # identifiers. Exported field values always use bound parameters.
            for name in tables:db.execute('DELETE FROM '+name)
            for name,table in tables.items():
                columns=[r[1] for r in db.execute('PRAGMA table_info('+name+')')]
                if not isinstance(table,dict) or set(table)!={'columns','rows'} or table['columns']!=columns or not isinstance(table['rows'],list):
                    raise ValueError('Recovery schema mismatch')
                for row in table['rows']:
                    if not isinstance(row,list) or len(row)!=len(columns) or any(type(v) not in (str,int,float,type(None)) for v in row):
                        raise ValueError('Invalid recovery row')
                db.executemany('INSERT INTO '+name+' VALUES ('+','.join('?' for _ in columns)+')',table['rows'])
            for _, statement in triggers:
                db.execute(statement)
            if db.execute('PRAGMA foreign_key_check').fetchone():raise ValueError('Recovery references are inconsistent')
            if db.execute('PRAGMA quick_check').fetchone()[0]!='ok':raise ValueError('Recovery database integrity failed')
            if not legacy:
                booked = db.execute("""SELECT spool_uuid, SUM(delta_mg), MAX(id)
                    FROM material_journal GROUP BY spool_uuid ORDER BY spool_uuid""").fetchall()
                cached = db.execute("SELECT * FROM material_balances ORDER BY spool_uuid").fetchall()
                if list(map(tuple, booked)) != list(map(tuple, cached)):
                    raise ValueError('Recovery stock balances do not match the journal')
            # Imported bindings and journals must fit the requested topology
            # before publishing even a new destination database.
            if not legacy:
                validate_deactivation(db, restored.active_slots_for(db))
        restored=Store(staged,seed_demo=False,settings=settings or {'mode':'pilot'})
        snapshot=restored.snapshot()
        if any(s['available_mg']<0 for s in snapshot['spools']):raise ValueError('Recovery reservations exceed stock')
        created=False
        try:
            with destination.open('xb') as output, staged.open('rb') as source:
                created=True
                shutil.copyfileobj(source,output)
        except BaseException:
            if created:destination.unlink()
            raise
    return Store(destination,seed_demo=False,settings=settings or {'mode':'pilot'})
