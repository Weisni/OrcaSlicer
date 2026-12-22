"""Persistent, isolated demo inventory. Never controls a printer."""
import json
import sqlite3
import uuid
import time
from collections import OrderedDict
from threading import RLock
from contextlib import contextmanager, nullcontext
from datetime import datetime, timezone
from pathlib import Path

from .roll_metadata import migrate_rolls, roll_records, save_roll
from .native_graph import load_graph, migrate_graph
from .topology import (ADDITIONAL_AMS, SLOTS, combined_slots, enabled_slots,
                       managed_ams, validate_ams_record, validate_deactivation)
from .material_journal import backup, book_consumption, migrate, target
from .job_allocations import migrate_allocations, save_allocations
from .profile_storage import LEGACY_SCHEMA as LEGACY_PROFILES, migrate_profiles
from .order_details_storage import migrate_order_details
from .typed_records import create_record_schema
from .job_settlements import load_settlement, migrate_settlements, save_settlement
from .preheat_storage import migrate_preheat
from .order_cost_storage import migrate_costs
from .bridge_records import LEGACY as LEGACY_BRIDGE, migrate_bridge
from .dispatch_storage import migrate_dispatch, stockless_details
from .receipt_storage import LEGACY as LEGACY_RECEIPTS, migrate_receipts
from .assignment_storage import migrate_assignments
from .ams_storage import migrate_ams, save_units
from .event_storage import append_event, event_details, migrate_events
from .account_storage import create_account_schema


class Conflict(ValueError):
    """Stale revision, insufficient stock or contradictory operation."""


def weight(value):
    if type(value) is not int or not 0 <= value <= 10**10:
        raise ValueError('Weight must be nonnegative integral milligrams')
    return value


def now():
    return datetime.now(timezone.utc).isoformat()


from .lifecycle import Lifecycle
from .native_bridge import NativeBridge
from .pilot import Pilot
from .explicit_sync import ExplicitSync
from .provider import Provider
from .consumption import Consumption


class Store(Lifecycle, NativeBridge, Pilot, ExplicitSync, Provider, Consumption):
    def __init__(self, path, seed_demo=True, settings=None, *, _restore_legacy=False):
        self.settings = settings or {}
        self.base_slots = enabled_slots(self.settings)
        # Only native read pages use this cache; write transactions always project
        # their own snapshot so staged changes cannot observe a cached old graph.
        self._native_page_lock = RLock()
        self._native_page_cache = None
        # History belongs to this running component. Restart/restore therefore
        # invalidates old cursors even if the database revision is reused.
        self._sync_generation = str(uuid.uuid4())
        self._sync_lock = RLock()
        self._sync_history = OrderedDict()
        self._sync_history_bytes = 0
        self._sync_revision = -1
        self.path = str(path)
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        with self.connection() as db:
            db.executescript('''
                CREATE TABLE IF NOT EXISTS spools(uuid TEXT PRIMARY KEY, data TEXT NOT NULL,
                    remaining_mg INTEGER NOT NULL CHECK(remaining_mg >= 0));
                CREATE TABLE IF NOT EXISTS slots(id TEXT PRIMARY KEY,
                    spool_uuid TEXT UNIQUE REFERENCES spools(uuid), revision INTEGER NOT NULL);
                CREATE TABLE IF NOT EXISTS jobs(uuid TEXT PRIMARY KEY, request_key TEXT UNIQUE NOT NULL,
                    name TEXT NOT NULL, state TEXT NOT NULL, allocations TEXT NOT NULL,
                    settlement TEXT, created_at TEXT NOT NULL, updated_at TEXT NOT NULL);
                CREATE TABLE IF NOT EXISTS events(id INTEGER PRIMARY KEY, kind TEXT NOT NULL,
                    data TEXT NOT NULL, created_at TEXT NOT NULL);
                CREATE TABLE IF NOT EXISTS observations(provider TEXT PRIMARY KEY, state TEXT NOT NULL,
                    job_uuid TEXT REFERENCES jobs(uuid));
                CREATE TABLE IF NOT EXISTS joblinks(job_uuid TEXT PRIMARY KEY,order_uuid TEXT);
                CREATE TABLE IF NOT EXISTS origins(job_uuid TEXT PRIMARY KEY REFERENCES jobs(uuid), source TEXT NOT NULL);
                CREATE TABLE IF NOT EXISTS provider_dispatch(job_uuid TEXT PRIMARY KEY REFERENCES jobs(uuid),
                    printer_id TEXT NOT NULL,status TEXT NOT NULL,print_name TEXT NOT NULL,
                    bindings TEXT NOT NULL,updated_at TEXT NOT NULL);
                CREATE TABLE IF NOT EXISTS stockless_print_attempts(
                    job_uuid TEXT PRIMARY KEY REFERENCES jobs(uuid), bindings TEXT NOT NULL);
            ''')
            db.execute('BEGIN IMMEDIATE')
            existing_tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            relational_tables = {'account_migrations', 'order_reminder_plans', 'billing_documents',
                                 'filament_catalog', 'print_restart_reviews', 'profile_members', 'profile_variants'}
            if 'job_preheat' in existing_tables:
                relational_tables.add('job_preheat_plans')
            if not _restore_legacy:
                location = Path(self.path)
                # The writer reservation excludes competing migrations. Take the
                # backup before conversion can spill dirty pages and block its reader.
                if 'material_schema' not in existing_tables:
                    if db.execute('SELECT EXISTS(SELECT 1 FROM spools) OR EXISTS(SELECT 1 FROM events)').fetchone()[0]:
                        backup(location, location.with_name(location.name + '.before-material-journal-' + uuid.uuid4().hex))
                elif not relational_tables <= existing_tables:
                    backup(location, location.with_name(location.name + '.before-relational-completion-' + uuid.uuid4().hex))
            if _restore_legacy or not db.execute("SELECT 1 FROM sqlite_master WHERE name='configuration_records'").fetchone():
                db.execute(LEGACY_BRIDGE.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
            if _restore_legacy:
                db.execute(LEGACY_RECEIPTS.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
            if _restore_legacy:
                for statement in LEGACY_PROFILES.values():
                    db.execute(statement)
            else:
                migrate_profiles(db)
                migrate_graph(db)
                db.execute("CREATE INDEX IF NOT EXISTS native_consumption_events ON native_stock_events(job_id,spool_id) "
                           "WHERE event_type='consumption' AND delta_mg<0")
                create_record_schema(db)
                migrate_events(db)
                migrate(self, db)
                migrate_allocations(db)
                migrate_settlements(db)
                migrate_dispatch(db)
                from .profile_families import migrate as migrate_families
                migrate_families(db)
                migrate_rolls(db)
                migrate_order_details(db)
                migrate_costs(db)
                if db.execute("SELECT 1 FROM sqlite_master WHERE name='job_preheat'").fetchone():
                    migrate_preheat(db)
                migrate_bridge(db)
                from .reminder_storage import migrate_reminders
                from .billing_storage import migrate_billing
                from .filament_catalog_storage import migrate_filament_catalog
                from .restart_storage import migrate_reviews
                migrate_reminders(db)
                migrate_billing(db)
                migrate_filament_catalog(db)
                migrate_reviews(db)
                migrate_receipts(db)
                migrate_assignments(db)
                migrate_ams(db)
                create_account_schema(db)
            for slot in SLOTS:
                db.execute('INSERT OR IGNORE INTO slots VALUES (?, NULL, 0)', (slot,))
            if not _restore_legacy:
                validate_deactivation(db, self.active_slots_for(db))
            if seed_demo and not db.execute('SELECT 1 FROM spool_state').fetchone():
                for index, (material, color) in enumerate((('PLA', '#367AF5'), ('PETG', '#FFFFFF'), ('PLA', '#367AF5'))):
                    ident = str(uuid.uuid5(uuid.NAMESPACE_URL, f'quack-ha-demo/spool/{index}'))
                    data = dict(uuid=ident, manufacturer='Demo manufacturer', product=f'Demo {material} roll {index + 1}',
                                material_type=material, color=color, diameter_mm=1.75,
                                density_g_cm3=1.24 if material == 'PLA' else 1.27,
                                material_preset=f'Generic {material} @BBL P2S', preset_revision='installed-local',
                                bambu_material=f'Bambu {material}', weight_quality='estimated', demo=True)
                    save_roll(db, ident, data, amount=800000)
                    target(db, ident, 800000, 'opening', 'estimated')

    @property
    def active_slots(self):
        with self.connection() as db:
            return self.active_slots_for(db)

    def active_slots_for(self, db):
        return combined_slots(self.base_slots, managed_ams(db))

    def ams_configuration(self):
        with self.connection() as db:
            db.execute('BEGIN')
            return self._revision(db), managed_ams(db)

    def set_managed_ams(self, index, record, revision):
        validate_ams_record(index, record)
        if type(revision) is not int or revision < 0:
            raise ValueError('Ungültige Bestandsrevision.')
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            if self._revision(db) != revision:
                raise Conflict('Der Bestand wurde zwischenzeitlich geändert. Bitte erneut prüfen.')
            units = managed_ams(db)
            previous = units.get(index)
            if record == previous:
                return units
            if record and previous:
                raise Conflict('Deaktiviere die alte AMS-Zuordnung, bevor du ein anderes Gerät zuordnest.')
            if record:
                all_records = [*units.values(), record]
                entities = [entity for unit in all_records for entity in unit['slots'].values()]
                if (len(set(entities)) != len(entities)
                        or any(record['device_id'] == unit['device_id'] for unit in units.values())):
                    raise ValueError('Ein AMS-Gerät und seine Sensoren dürfen nur einmal zugeordnet sein.')
                units[index] = record
            else:
                units.pop(index)
                try:
                    validate_deactivation(db, combined_slots(self.base_slots, units))
                except ValueError as error:
                    raise Conflict('Löse zuerst Rollenbindungen, Reservierungen und offene Zuordnungen dieses AMS.') from error
            for slot in ADDITIONAL_AMS[index]:
                db.execute('INSERT OR IGNORE INTO slots VALUES (?, NULL, 0)', (slot,))
                db.execute('UPDATE slots SET revision=revision+1 WHERE id=?', (slot,))
            save_units(db, units)
            self.event(db, 'ams_topology', {str(index): value for index,value in units.items()})
            return units

    @contextmanager
    def connection(self):
        db = sqlite3.connect(self.path, timeout=10)
        db.row_factory = sqlite3.Row
        db.execute('PRAGMA foreign_keys=ON')
        try:
            yield db
            db.commit()
        except BaseException:
            db.rollback()
            raise
        finally:
            db.close()

    def event(self, db, kind, data):
        append_event(db, kind, data, now())

    def snapshot(self, db=None, *, provider=False, workspace_stock=False, legacy_stock=False):
        from .rainbow import projected_preview
        with self.connection() if db is None else nullcontext(db) as db:
            if not db.in_transaction:
                db.execute('BEGIN')
            short = provider or workspace_stock
            job_table = 'jobs' if legacy_stock else 'job_state'
            job_query = (f'SELECT allocations,settlement FROM {job_table} WHERE settlement IS NULL' if short
                         else f'SELECT * FROM {job_table} ORDER BY created_at DESC')
            jobs = [] if short and not legacy_stock else [dict(row) for row in db.execute(job_query)]
            edited_states = {} if short else {
                data['uuid']: data['state'] for event in db.execute(
                    "SELECT id FROM events WHERE kind='print_status_edited' ORDER BY id")
                for data in (event_details(db, event['id']),)}
            reserved = {} if legacy_stock else dict(db.execute(
                'SELECT spool_uuid, SUM(weight_mg) FROM material_reservations GROUP BY spool_uuid').fetchall())
            for job in jobs:
                if not short:
                    source = db.execute('SELECT source FROM origins WHERE job_uuid=?', (job['uuid'],)).fetchone()
                    job['source'] = source['source'] if source else 'simulation'
                    attempt = stockless_details(db, job['uuid'], legacy=legacy_stock)
                    if attempt:
                        job['stockless_attempt'] = True
                        successor = attempt.get('successor')
                        if successor:
                            job['primary_spool_uuid'] = successor['primary_spool_uuid']
                            job['successor_spool_uuid'] = successor['spool_uuid']
                    link=db.execute('SELECT order_uuid FROM joblinks WHERE job_uuid=?',(job['uuid'],)).fetchone()
                    job['customer_order_uuid']=link['order_uuid'] if link else None
                job['allocations'] = json.loads(job['allocations'])
                if job['settlement'] is not None:
                    job['settlement'] = json.loads(job['settlement']) if legacy_stock else load_settlement(db, job['uuid'])
                if legacy_stock and job['settlement'] is None:
                    for allocation in job['allocations']:
                        roll = allocation['spool_uuid']
                        reserved[roll] = reserved.get(roll, 0) + allocation['weight_mg']
            spools = []
            balances = {} if (legacy_stock or provider) else {row[0]: (row[1], row[2]) for row in db.execute(
                'SELECT spool_uuid,balance_mg,revision FROM material_balances')}
            roll_rows = ((row['uuid'], row['remaining_mg'], json.loads(row['data']))
                         for row in db.execute('SELECT * FROM spools ORDER BY rowid')) if legacy_stock else roll_records(db)
            for ident, remaining, data in roll_rows:
                data['rainbow_preview'] = projected_preview(data.get('rainbow_preview'))
                data.update(remaining_mg=remaining, reserved_mg=reserved.get(ident, 0))
                data['available_mg'] = max(0, data['remaining_mg'] - data['reserved_mg'])
                if not provider:
                    data['book_balance_mg'], data['stock_revision'] = balances.get(ident, (0, 0))
                spools.append(data)
            active_slots = self.active_slots_for(db)
            slot_rows = {row['id']: dict(row) for row in db.execute('SELECT * FROM slots')}
            slots = [slot_rows[slot] for slot in active_slots]
            from .profiles import attach_profiles
            attach_profiles(db,spools)
            revision=self._revision(db)
            result = dict(schema_version=1, demo_mode=True, printer_id='duck-poop-demo', revision=revision,
                        integration_domain='quack_materials',integration_mode=self.settings.get('mode','demo'),
                        provider_api_version=1,provider_printer_id=self.settings.get('provider_printer_id'),
                        manual_external_mapping=bool(self.settings.get('provider_printer_id')) and 'EXT' in active_slots,
                        job_preheat_enabled=getattr(self,'preheat',None) is not None,
                        stockless_print_enabled=bool(self.settings.get('provider_printer_id')),
                        manual_preheat_enabled=getattr(self,'preheat_guard',None) is not None and self.settings.get('manual_preheat_enabled',False) is True,
                        captured_at=now(), captured_unix=int(time.time()), spools=spools, slots=slots)
            if provider:
                from .read_api import provider_view
                return provider_view(result)
            if workspace_stock:
                return result
            native=self.project_native(db,spools,jobs,revision)
            # Display corrections must not change the native stock lifecycle:
            # open allocations stay reserved until their consumption is settled.
            for job in jobs:
                if job['uuid'] in edited_states:
                    job['inventory_state']=job['state']
                    job['state']=edited_states[job['uuid']]
                    job['status_manually_set']=True
            result.update(jobs=jobs, native_bundle=native, orders=native['tables']['customer_orders'] if native else [])
            return result

    def set_profile(self, spool_uuid, material_preset):
        if not isinstance(material_preset, str) or len(material_preset) > 256:
            raise ValueError('Provide a material preset name or leave it empty for standard selection')
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            row = db.execute('SELECT data FROM spool_state WHERE uuid=?', (spool_uuid,)).fetchone()
            if row is None:
                raise ValueError('Unknown spool')
            for job in db.execute('SELECT allocations FROM job_state WHERE settlement IS NULL'):
                if any(a['spool_uuid'] == spool_uuid for a in json.loads(job['allocations'])):
                    raise Conflict('Spool has an unsettled job')
            data = json.loads(row['data'])
            data['material_preset'] = material_preset.strip()
            data['profile_unresolved'] = not bool(data['material_preset'])
            save_roll(db, spool_uuid, data)
            db.execute('UPDATE slots SET revision=revision+1 WHERE spool_uuid=?', (spool_uuid,))
            self.event(db, 'profile', dict(spool_uuid=spool_uuid, material_preset=material_preset))
            return dict(spool_uuid=spool_uuid, material_preset=material_preset)

    def observe_printer(self, state, name, provider='duck-poop', telemetry=None, **report):
        """Log printer attempts; settle estimates only for an exactly correlated dispatch."""
        recovery=getattr(self,'restart_recovery',None)
        if recovery is not None and provider==recovery.provider and not recovery.ingest(state,name,telemetry,**report):
            from .print_again import recover_repeat_plan
            if not recover_repeat_plan(self, recovery, state, name, telemetry, report):return
            if not recovery.ingest(state,name,telemetry,**report):return
        state = str(state).lower()
        name = str(name)[:256] or 'Observed printer job'
        if state not in ('prepare', 'running', 'pause', 'finish', 'failed', 'idle'):
            return  # unavailable/unknown is not a terminal state.
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            previous = db.execute('SELECT * FROM observations WHERE provider=?', (provider,)).fetchone()
            job_uuid = previous['job_uuid'] if previous else None
            active=state in ('prepare','running','pause')
            pending=db.execute("SELECT * FROM provider_dispatch WHERE status IN ('prepared','accepted','uncertain')").fetchall() if provider=='duck-poop' else []
            exact=[intent for intent in pending if intent['print_name']==name]
            prior_active=previous and previous['state'] in ('prepare','running','pause')
            # Bambu's name sensor may lag PREPARE. Wait for its update instead
            # of creating a second anonymous job that strands the reservation.
            if active or job_uuid is None and prior_active and pending:
                if job_uuid is None:
                    if len(exact)==1:
                        job_uuid=exact[0]['job_uuid']
                        db.execute("UPDATE provider_dispatch SET status='observing',updated_at=? WHERE job_uuid=?",(now(),job_uuid))
                        self.event(db,'observed_provider_start',dict(uuid=job_uuid,provider=provider,identity_quality='dispatch_and_exact_name'))
                    elif not pending or not active:
                        job_uuid = str(uuid.uuid4())
                        db.execute('INSERT INTO jobs VALUES (?,?,?,?,?,?)',
                                   (job_uuid, 'observed:' + job_uuid, name, 'printing', now(), now()))
                        db.execute('INSERT INTO origins VALUES (?,?)', (job_uuid, 'printer_observation'))
                        self.event(db, 'observed_start', dict(uuid=job_uuid, provider=provider, initial_state=state,
                                   identity_quality='lifecycle_only', allocations_known=False))
                if active and job_uuid is not None:
                    job_state = 'paused' if state == 'pause' else 'printing'
                    changed = db.execute('UPDATE jobs SET state=?,updated_at=? WHERE uuid=? AND '
                                         'NOT EXISTS (SELECT 1 FROM job_settlements WHERE job_uuid=jobs.uuid) AND state!=?',
                                         (job_state, now(), job_uuid, job_state)).rowcount
                    if changed:
                        self.event(db, 'observed_state', dict(uuid=job_uuid, provider=provider, state=job_state))
            if provider == 'duck-poop' and job_uuid is not None and state in ('running', 'pause') and not pending:
                from .print_again import adopt_repeat
                adopt_repeat(self, db, job_uuid, name, telemetry, report)
            if job_uuid is not None and state in ('running','pause','failed'):
                intent=db.execute('SELECT print_name FROM provider_dispatch WHERE job_uuid=?',(job_uuid,)).fetchone()
                if intent and intent['print_name']==name:
                    self.record_print_progress(db,job_uuid,telemetry)
            if not active and job_uuid is not None:
                db.execute('UPDATE jobs SET state=?,updated_at=? WHERE uuid=? AND '
                           'NOT EXISTS (SELECT 1 FROM job_settlements WHERE job_uuid=jobs.uuid)', ('needs_review', now(), job_uuid))
                self.event(db, 'observed_terminal', dict(uuid=job_uuid, provider=provider, outcome=state,
                           consumption_quality='unknown'))
                if state=='finish':self._settle_provider_finish(db,job_uuid,name)
                if state=='failed':self._settle_provider_cancelled(db,job_uuid)
                db.execute("UPDATE provider_dispatch SET status='terminal',updated_at=? WHERE job_uuid=?",(now(),job_uuid))
                job_uuid = None
            db.execute('INSERT INTO observations VALUES (?,?,?) ON CONFLICT(provider) DO UPDATE SET state=excluded.state,job_uuid=excluded.job_uuid',
                       (provider, state, job_uuid))

    def assign(self, slot, spool_uuid, revision):
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            return self.assign_in_transaction(db, slot, spool_uuid, revision)

    def assign_in_transaction(self, db, slot, spool_uuid, revision, validate_only=False):
        if slot not in self.active_slots_for(db) or type(revision) is not int:
            raise ValueError('Invalid slot or revision')
        with nullcontext(db):
            current = db.execute('SELECT * FROM slots WHERE id=?', (slot,)).fetchone()
            if current['revision'] != revision:
                raise Conflict('Assignment changed; refresh before retrying')
            if spool_uuid is not None and not db.execute('SELECT 1 FROM spool_state WHERE uuid=?', (spool_uuid,)).fetchone():
                raise Conflict('Unknown roll UUID; register the roll before assigning')
            if spool_uuid is not None:
                roll=db.execute('SELECT data,remaining_mg FROM spool_state WHERE uuid=?',(spool_uuid,)).fetchone()
                if json.loads(roll['data']).get('status')=='archived': raise Conflict('Archived roll UUID; restore it explicitly before assigning')
                if roll['remaining_mg']==0: raise Conflict('Roll is empty; select another roll or reconcile weight')
            for job in db.execute('SELECT allocations FROM job_state WHERE settlement IS NULL'):
                if any(a['slot'] == slot for a in json.loads(job['allocations'])):
                    raise Conflict('Slot has an unsettled job; reconcile it first')
            if spool_uuid is not None and db.execute('SELECT 1 FROM slots WHERE spool_uuid=? AND id<>?', (spool_uuid, slot)).fetchone():
                raise Conflict('Spool is already assigned to another slot')
            if validate_only:
                return
            try:
                db.execute('UPDATE slots SET spool_uuid=?,revision=revision+1 WHERE id=?', (spool_uuid, slot))
            except sqlite3.IntegrityError as error:
                raise Conflict('Spool is already assigned to another slot') from error
            self.event(db, 'assignment', dict(slot=slot, spool_uuid=spool_uuid, revision=revision + 1))
            return dict(slot=slot, spool_uuid=spool_uuid, revision=revision + 1,
                        printer_write='simulated', device_command_sent=False)

    def start_job(self, name, allocations, request_key, customer_order_uuid=None):
        if not isinstance(name, str) or not name.strip() or len(name) > 256:
            raise ValueError('A short job name is required')
        if not isinstance(request_key, str) or not request_key or len(request_key) > 128:
            raise ValueError('A unique request key is required')
        if not isinstance(allocations, list) or len(allocations) > len(self.active_slots):
            raise ValueError('Provide at most one allocation per enabled slot')
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            if customer_order_uuid:
                bridge=load_graph(db)
                orders=bridge['tables']['customer_orders'] if bridge else []
                if not any(o['id']==customer_order_uuid and not o.get('archived') for o in orders): raise ValueError('Unknown or archived customer order')
            existing = db.execute('SELECT * FROM job_state WHERE request_key=?', (request_key,)).fetchone()
            if existing:
                previous = json.loads(existing['allocations'])
                request = [{'slot': a['slot'], 'weight_mg': a['weight_mg']} for a in previous]
                link=db.execute('SELECT order_uuid FROM joblinks WHERE job_uuid=?',(existing['uuid'],)).fetchone()
                prior_order=link['order_uuid'] if link else None
                if name != existing['name'] or allocations != request or prior_order!=customer_order_uuid:
                    raise Conflict('Request key was already used for different job data')
                return dict(uuid=existing['uuid'], state=existing['state'])
            mapped = []
            seen = set()
            for allocation in allocations:
                slot = allocation['slot']
                if slot not in self.active_slots_for(db):raise ValueError('Printer slot is disabled')
                amount = weight(allocation['weight_mg'])
                if slot in seen:
                    raise ValueError('Duplicate slot allocation')
                seen.add(slot)
                row = db.execute('SELECT * FROM slots WHERE id=?', (slot,)).fetchone()
                if row is None or row['spool_uuid'] is None:
                    raise Conflict('Slot is not assigned')
                stock = db.execute('SELECT * FROM spool_state WHERE uuid=?', (row['spool_uuid'],)).fetchone()
                reserved = sum(a['weight_mg'] for job in db.execute('SELECT allocations FROM job_state WHERE settlement IS NULL')
                               for a in json.loads(job['allocations']) if a['spool_uuid'] == row['spool_uuid'])
                if amount > stock['remaining_mg'] - reserved:
                    raise Conflict('Insufficient available filament')
                data = json.loads(stock['data'])
                if data.get('status')=='archived': raise Conflict('Archived roll cannot be used')
                mapped.append(dict(slot=slot, spool_uuid=row['spool_uuid'], binding_revision=row['revision'],
                                   weight_mg=amount, material_preset=data['material_preset'], color=data['color']))
            ident = str(uuid.uuid4())
            db.execute('INSERT INTO jobs VALUES (?,?,?,?,?,?)',
                       (ident, request_key, name, 'printing', now(), now()))
            save_allocations(db, ident, mapped)
            if customer_order_uuid: db.execute('INSERT INTO joblinks VALUES (?,?)',(ident,customer_order_uuid))
            self.event(db, 'job_start', dict(uuid=ident, allocations=mapped))
            return dict(uuid=ident, state='printing')

    def finish_job(self, job_uuid, outcome, consumption, quality):
        if outcome not in ('completed', 'failed') or quality not in ('estimated', 'measured', 'unknown'):
            raise ValueError('Invalid outcome or measurement quality')
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            job = db.execute('SELECT * FROM job_state WHERE uuid=?', (job_uuid,)).fetchone()
            if job is None:
                raise ValueError('Unknown job UUID')
            allocations = json.loads(job['allocations'])
            if consumption is None and (outcome == 'failed' or quality == 'unknown' or not allocations):
                if job['settlement']:
                    raise Conflict('Job was already settled')
                db.execute('UPDATE jobs SET state=?,updated_at=? WHERE uuid=?', ('needs_review', now(), job_uuid))
                self.event(db, 'job_review', dict(uuid=job_uuid, outcome=outcome))
                return dict(uuid=job_uuid, state='needs_review')
            if consumption is None:
                consumption = {a['spool_uuid']: a['weight_mg'] for a in allocations}
                quality = 'estimated'
            if quality == 'unknown' or not isinstance(consumption, dict):
                raise ValueError('Settlement requires known quantities and provenance')
            keys = {a['spool_uuid'] for a in allocations}
            if set(consumption) != keys or not keys:
                raise ValueError('Consumption must cover exactly the allocated spools')
            consumption = {key: weight(value) for key, value in consumption.items()}
            settlement = dict(outcome=outcome, quality=quality, consumption=consumption)
            if job['settlement']:
                if settlement != load_settlement(db, job_uuid):
                    raise Conflict('Job was already settled with different quantities')
                return dict(uuid=job_uuid, state=job['state'])
            book_consumption(db, job_uuid, json.loads(job['allocations']), consumption, quality)
            for key in consumption:
                material=db.execute('SELECT data,remaining_mg FROM spool_state WHERE uuid=?',(key,)).fetchone()
                metadata=json.loads(material['data']); metadata['weight_quality']=quality
                if material['remaining_mg']==0: metadata['status']='empty'
                save_roll(db, key, metadata)
            db.execute('UPDATE jobs SET state=?,updated_at=? WHERE uuid=?', (outcome, now(), job_uuid))
            save_settlement(db, job_uuid, settlement)
            self.event(db, 'job_settlement', dict(uuid=job_uuid, settlement=settlement))
            return dict(uuid=job_uuid, state=outcome)

    def dispatch(self, action, data):
        if not isinstance(data, dict):
            raise ValueError('Request must be an object')
        if action == 'customer': return self.manage_record('customer',data)
        if action == 'quick_order': return self.manage_record('order', data, quick=True)
        if action == 'order_status':
            from .order_status import save_order_status
            return save_order_status(self, data)
        if action == 'order_reminder_schedule':
            from .order_reminders import save_reminder_schedule
            return save_reminder_schedule(self, data)
        if action == 'order': return self.manage_record('order',data) if self.settings.get('mode') in ('pilot','release') else self.order_action(data)
        if action in ('job_order','create_invoice'):
            from .accounting import job_order, create_invoice
            return (job_order if action=='job_order' else create_invoice)(self,data)
        if action == 'order_cost_items':
            from .order_costs import save_order_cost_items
            return save_order_cost_items(self,data)
        if action == 'order_paid':
            from .payment import mark_order_paid
            return mark_order_paid(self,data)
        if action == 'restart_confirmation':
            recovery=getattr(self,'restart_recovery',None)
            if recovery is None:raise ValueError('Restart recovery is not configured')
            return recovery.resolve(data)
        if action == 'reconcile_observed': return self.reconcile_observed(data)
        if action == 'reconcile_provider': return self.reconcile_provider(data)
        if action == 'set_print_status': return self.set_print_status(data)
        if action == 'edit_print_status': return self.edit_print_status(data)
        if action == 'discard_provider':
            from .dispatch_review import discard_provider
            return discard_provider(self,data)
        if action == 'correct_consumption': return self.correct_consumption(data)
        if action == 'label':
            import io
            import qrcode
            import qrcode.image.svg
            spool=next((s for s in self.snapshot()['spools'] if s['uuid']==data['spool_uuid']),None)
            if spool is None: raise ValueError('Unknown roll UUID')
            target=data.get('target','web');payload=self.label_payload(spool['uuid'],target)
            svg=io.BytesIO(); qrcode.make(payload,image_factory=qrcode.image.svg.SvgPathImage).save(svg)
            return dict(uuid=spool['uuid'],payload=payload,target=target,native_payload='quackslicer://spool/'+spool['uuid'],svg=svg.getvalue().decode(),status=spool.get('status','active'))
        if action in ('create','archive','restore','weigh','edit','rainbow_preview'):
            return self.lifecycle(action,data)
        if action == 'native_sync': return self.sync_native(data)
        if action == 'native_apply': return self.apply_native(data)
        if action == 'provider_apply': return self.provider_apply(data)
        if action == 'provider_delta': return self.provider_delta(data)
        if action == 'provider_job': return self.provider_job(data)
        if action == 'profile_variant':
            from .profiles import manage_profile_variant
            return manage_profile_variant(self, data)
        if action == 'profile':
            return self.set_profile(data['spool_uuid'], data['material_preset'])
        if action == 'assign':
            return self.assign(data['slot'], data.get('spool_uuid'), data['revision'])
        if action == 'start':
            return self.start_job(data['name'], data.get('allocations', []), data['request_key'], data.get('customer_order_uuid'))
        if action == 'finish':
            return self.finish_job(data['job_uuid'], data['outcome'], data.get('consumption'), data.get('quality', 'unknown'))
        raise ValueError('Unknown demo action')
