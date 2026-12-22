"""Central pilot management, preserving the existing schema-8 mirror."""
import copy
import json
import uuid
from urllib.parse import urlsplit
from .receipt_storage import import_receipt, insert_receipt, read_receipt, save_import_receipt
from .roll_metadata import save_roll
from .native_graph import load_graph, save_graph, table_rows
from .native_bridge import TABLES, stamp
from .material_journal import book_consumption
from .job_allocations import save_allocations
from .job_settlements import save_settlement
from .order_intake import intake_title, order_intake_details, order_intake_payload, text as intake_text
from .order_details_storage import due_dates, save_details
from .order_reminders import DEFAULT_SCHEDULE, SCHEDULE_KEY, read_setting
from .receipts import canonical_request, digest, matches

def empty_bundle():
    return {'schema_version':8,'tables':{k:[] for k in TABLES}}


class Pilot:
    def management_snapshot(self, include_published_profiles=False):
        with self.connection() as db:
            db.execute('BEGIN')
            data=self.snapshot(db);bundle=data.pop('native_bundle',None) or empty_bundle()
            tables=bundle['tables']
            dates = due_dates(db)
            orders = [dict(order, due_date=dates.get(order['id'])) for order in tables['customer_orders']]
            data.update(customers=tables['customers'],orders=orders,stock_events=tables['stock_events'],
                        order_reminder_schedule=read_setting(db, SCHEDULE_KEY, DEFAULT_SCHEDULE),
                        inventory_settings=tables['inventory_settings'],mode=self.settings.get('mode','demo'),
                        printer_commands_enabled=False,physical_printer_id=self.settings.get('provider_printer_id'),profile_catalog=self.settings.get('profile_catalog',[]),
                        observer_status=self.settings.get('printer_state_entity','Not configured'))
            imported=import_receipt(db)
            last=db.execute("SELECT created_at FROM events WHERE kind IN ('native_sync','native_apply','provider_apply','provider_delta') ORDER BY id DESC LIMIT 1").fetchone()
            data['import_source']=imported
            data['last_quack_sync']=last['created_at'] if last else None
            terminal={}
            for event in db.execute("SELECT subject_uuid,outcome FROM events WHERE kind='observed_terminal' ORDER BY id"):
                terminal[event['subject_uuid']]=event['outcome']
            dispatch={r['job_uuid']:r['status'] for r in db.execute('SELECT job_uuid,status FROM provider_dispatch')}
            for job in data['jobs']:
                from .dispatch_review import can_discard_provider
                inventory_job={**job,'state':job.get('inventory_state',job['state'])}
                job['can_discard_provider']=can_discard_provider(db,inventory_job)
                job['observed_outcome']=terminal.get(job['uuid'])
                job['can_reconcile_provider']=bool(job['source']=='quack_provider' and inventory_job['state']=='needs_review' and
                    not job['settlement'] and job['allocations'] and dispatch.get(job['uuid'])=='terminal' and
                    job['observed_outcome'] in ('failed','finish'))
            if include_published_profiles:
                from .profiles import published_profiles
                data['published_material_profiles'] = published_profiles(db)
        recovery=getattr(self,'restart_recovery',None)
        data['restart_reviews']=recovery.reviews() if recovery is not None else []
        return data

    def import_inventory(self,bundle,fingerprint,profiles=None):
        from .store import Conflict
        if self.settings.get('mode') not in ('pilot','release'): raise Conflict('Production import requires release mode')
        with self.connection() as db:
            prior=import_receipt(db)
            if prior:
                if prior.get('fingerprint')==fingerprint: return self.management_snapshot()
                raise Conflict('Another inventory was imported; preserve it and reconcile')
            if any(db.execute('SELECT 1 FROM ' + table + ' LIMIT 1').fetchone()
                   for table in ('spools','jobs','native_schema','configuration_records')):
                raise Conflict('Import requires a fresh staging database')
        # This is an offline staging operation; activate only after complete audit.
        self.sync_native({'bundle':copy.deepcopy(bundle),'revision':self.snapshot()['revision']})
        profiles=profiles or {}
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            for row in db.execute('SELECT uuid,data FROM spool_state').fetchall():
                item=json.loads(row['data']);legacy=item['material_preset']
                item.update(legacy_preset_id=legacy,material_preset=profiles.get(legacy,''),profile_unresolved=not bool(profiles.get(legacy)),demo=False)
                save_roll(db, row['uuid'], item)
            info={'fingerprint':fingerprint,'schema_version':8,'imported_at':stamp(),'counts':{t:len(bundle['tables'][t]) for t in TABLES}}
            save_import_receipt(db, 'production-import', info)
            self.event(db,'production_import',info)
        return self.management_snapshot()

    def manage_record(self,kind,request,*,quick=False):
        from .store import Conflict
        if kind not in ('customer','order'): raise ValueError('Invalid record kind')
        if quick:
            fields = {'request_key', 'customer_id', 'new_customer_name', 'notes', 'components', 'sketch',
                      'uuid', 'expected_updated_at', 'due_date', 'reminder'}
            if kind != 'order' or not isinstance(request, dict) or set(request) - fields:
                raise ValueError('Invalid quick order request')
            key = intake_text(request.get('request_key'), 128, 'request key')
            if not key:
                raise ValueError('A request key is required')
            fingerprint = canonical_request('quick_order', request)
        else:
            key=request.get('request_key');fingerprint=json.dumps({'kind':kind,'data':request},sort_keys=True)
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            if key:
                prior=read_receipt(db, key)
                if prior:
                    if not matches(prior['payload'],fingerprint): raise Conflict('Request key reused for another record')
                    return prior['result']
            if 'revision' in request and request['revision']!=self._revision(db): raise Conflict('HA changed; reload before saving')
            bridge=load_graph(db)
            bundle=bridge if bridge else empty_bundle();t=bundle['tables'];table='customers' if kind=='customer' else 'customer_orders'
            ident=request.get('uuid') or str(uuid.uuid4());record=next((r for r in t[table] if r['id']==ident),None)
            if request.get('uuid') and record is None: raise ValueError('Unknown record UUID')
            created=record is None
            intake = None
            if quick:
                previous = None if created else order_intake_details(db, ident)
                intake = order_intake_payload(request, previous)
                changes = {'notes': intake_text(request.get('notes', ''), 4000, 'order notes')}
                if created:
                    customer_id = intake_text(request.get('customer_id', ''), 256, 'customer ID')
                    name = intake_text(request.get('new_customer_name', ''), 256, 'customer name')
                    if bool(customer_id) == bool(name):
                        raise ValueError('Select a customer or enter a new name')
                    if name:
                        customer_id = str(uuid.uuid4())
                        timestamp = stamp()
                        t['customers'].append(dict(id=customer_id, name=name, contact_name='', email='',
                            phone='', notes='', archived=0, created_at=timestamp, updated_at=timestamp))
                        self.event(db, 'customer', {'uuid': customer_id, 'created': True, 'archived': 0})
                    changes.update(customer_id=customer_id, title=intake_title(intake, ident))
                elif record.get('archived') or record.get('updated_at') != request.get('expected_updated_at'):
                    raise Conflict('Der Auftrag wurde inzwischen geändert. Bitte öffne ihn vor dem Speichern erneut.')
                request = changes
            if created:
                record={'id':ident,'archived':0,'created_at':stamp(),'updated_at':stamp()}
                if kind=='customer':record.update(name='',contact_name='',email='',phone='',notes='')
                else:
                    record.update(customer_id='',order_number='',title='',notes='',quoted_price_micros=None,invoice_amount_micros=None,currency='EUR',
                        design_time_seconds=0,design_hourly_rate_micros=45000000,other_cost_micros=0,discount_basis_points=0,
                        **{'bill_'+k:1 for k in ('material','electricity','machine_wear','maintenance','repair_reserve','design','other')},status='active')
                t[table].append(record)
            strings=('name','contact_name','email','phone','notes') if kind=='customer' else ('customer_id','order_number','title','notes','currency')
            for field in strings:
                if field in request:
                    value=request[field]
                    if not isinstance(value,str) or len(value)>(4000 if field=='notes' else 256):raise ValueError('Invalid '+field)
                    record[field]=value.strip()
            if request.get('archive') is not None:record['archived']=int(bool(request['archive']))
            if request.get('restore'):record['archived']=0
            if kind=='customer':
                if not record['name']:raise ValueError('Customer name required')
            else:
                customer=next((c for c in t['customers'] if c['id']==record['customer_id']),None)
                if customer is None or (customer.get('archived') and created):raise Conflict('Select an existing active customer')
                if not record['title']:raise ValueError('Order title required')
                if 'status' in request:
                    if request['status'] not in ('draft','active','completed','cancelled'):raise ValueError('Invalid order status')
                    record['status']=request['status']
                for field in ('quoted_price_micros','invoice_amount_micros','design_time_seconds','design_hourly_rate_micros','other_cost_micros','discount_basis_points'):
                    if field in request:
                        value=request[field]
                        if value is None and field in ('quoted_price_micros','invoice_amount_micros'):record[field]=None;continue
                        if type(value)!=int or value<0 or value>10**12:raise ValueError('Invalid '+field)
                        if field=='discount_basis_points' and value>10000:raise ValueError('Discount exceeds 100%')
                        record[field]=value
                for field in ('bill_material','bill_electricity','bill_machine_wear','bill_maintenance','bill_repair_reserve','bill_design','bill_other'):
                    if field in request:record[field]=int(bool(request[field]))
            record['updated_at']=stamp()
            if kind=='order':
                from .order_costs import sync_order_cost_totals
                sync_order_cost_totals(db,t['customer_orders'])
            save_graph(db, bundle)
            if intake is not None:
                save_details(db, ident, intake)
            self.event(db,kind,{'uuid':ident,'created':created,'archived':record['archived']})
            result={'uuid':ident,'revision':self._revision(db)}
            if key:insert_receipt(db, key, digest(fingerprint) if quick else fingerprint, result)
            return result

    def reconcile_observed(self,request):
        from .store import Conflict,weight
        key = request['request_key']
        # Legacy single-roll callers could include an unused confirmation
        # marker. Normalize it for new receipts and accept either historical form.
        is_rollover = 'successor_spool_uuid' in request or 'successor_consumed_mg' in request
        canonical = request if is_rollover else {k:v for k,v in request.items() if k != 'confirmed'}
        fingerprint = json.dumps(canonical,sort_keys=True)
        amount = weight(request['consumed_mg'])
        outcome, quality = request['outcome'], request['quality']
        if outcome not in ('completed','failed') or quality not in ('estimated','measured'):
            raise ValueError('Explicit outcome and quantity quality required')
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            prior = read_receipt(db, key)
            if prior:
                stored = prior['payload']
                compatible = (not is_rollover and any(matches(stored, json.dumps(
                    dict(canonical, confirmed=confirmed), sort_keys=True)) for confirmed in (True,False,None)))
                if not matches(stored, fingerprint) and not compatible:
                    raise Conflict('Reconciliation key reused')
                return prior['result']
            if request.get('revision') != self._revision(db):
                raise Conflict('HA changed; reload before reconciliation')
            job = db.execute('SELECT * FROM job_state WHERE uuid=?',(request['job_uuid'],)).fetchone()
            origin = db.execute('SELECT source FROM origins WHERE job_uuid=?',(request['job_uuid'],)).fetchone()
            stockless = db.execute('SELECT 1 FROM stockless_print_attempts WHERE job_uuid=?',
                                   (request['job_uuid'],)).fetchone()
            if stockless:
                dispatch = db.execute('SELECT status FROM provider_dispatch WHERE job_uuid=?',
                                      (request['job_uuid'],)).fetchone()
                seen = db.execute("SELECT 1 FROM events WHERE kind='observed_terminal' AND subject_uuid=? "
                                  "AND outcome IN ('finish','failed') LIMIT 1", (request['job_uuid'],)).fetchone()
                stockless = bool(dispatch and dispatch['status'] == 'terminal' and seen)
            if (not job or not origin or (origin['source'] != 'printer_observation' and not stockless)
                    or job['state'] != 'needs_review' or job['settlement']):
                raise Conflict('Only an unsettled terminal observed attempt can be reconciled')
            selections = [(request['spool_uuid'], amount)]
            if 'successor_spool_uuid' in request or 'successor_consumed_mg' in request:
                if request.get('confirmed') is not True:
                    raise ValueError('Explicitly confirm consumption from both rolls')
                second = request.get('successor_spool_uuid')
                if ('successor_consumed_mg' not in request or not isinstance(second, str)
                        or not second or second == request['spool_uuid']):
                    raise ValueError('The successor must be a different physical roll')
                selections.append((second,weight(request['successor_consumed_mg'])))
            rows = []
            for ident, consumed in selections:
                stock = db.execute('SELECT * FROM spool_state WHERE uuid=?',(ident,)).fetchone()
                if not stock:
                    raise ValueError('Unknown roll UUID')
                meta = json.loads(stock['data'])
                if consumed > 0 or len(selections) == 1:
                    self._assert_unreserved(db,ident)
                if meta.get('status') == 'archived' or consumed > stock['remaining_mg']:
                    raise Conflict('Archived roll or insufficient stock')
                rows.append((stock, meta, consumed))
            if len(rows) == 2:
                from decimal import Decimal, InvalidOperation
                def material(meta):
                    try:
                        return meta['material_type'].strip().casefold(), Decimal(str(meta.get('diameter_mm',0)))
                    except (AttributeError, InvalidOperation):
                        raise ValueError('Stored filament material or diameter is invalid') from None
                first_material, second_material = [material(meta) for _,meta,_ in rows]
                if (first_material != second_material or not first_material[1].is_finite()
                        or first_material[1] <= 0):
                    raise Conflict('Use the same filament type and diameter for the successor')
            order = request.get('customer_order_uuid')
            if order:
                if not any(o['id'] == order for o in table_rows(db, 'customer_orders')):
                    raise ValueError('Unknown order')
                db.execute('INSERT OR REPLACE INTO joblinks VALUES (?,?)',(job['uuid'],order))
            allocations, consumption = [], {}
            for stock, meta, consumed in rows:
                ident = stock['uuid']
                allocations.append(dict(slot=request.get('slot','unassigned'), spool_uuid=ident,
                    weight_mg=consumed, material_preset=meta['material_preset'], color=meta['color'],
                    binding_revision=0))
                consumption[ident] = consumed
                if consumed == 0 and len(rows) == 2:
                    continue
                remaining = stock['remaining_mg'] - consumed
                meta['weight_quality'] = quality
                if not remaining:
                    meta['status'] = 'empty'
                    db.execute('UPDATE slots SET spool_uuid=NULL,revision=revision+1 WHERE spool_uuid=?',(ident,))
                save_roll(db, ident, meta)
            book_consumption(db, job['uuid'], allocations, consumption, quality)
            settlement = dict(outcome=outcome,quality=quality,consumption=consumption)
            db.execute('UPDATE jobs SET state=?,updated_at=? WHERE uuid=?', (outcome,stamp(),job['uuid']))
            save_settlement(db, job['uuid'], settlement)
            save_allocations(db, job['uuid'], allocations)
            self.event(db,'job_settlement',dict(uuid=job['uuid'],settlement=settlement))
            result = dict(uuid=job['uuid'],state=outcome)
            insert_receipt(db, key, fingerprint, result)
            return result

    def label_payload(self,spool_uuid,target='web'):
        if target=='app':
            return 'homeassistant://navigate/dashboard-filament/rolls?spool='+spool_uuid
        if target!='web':raise ValueError('Invalid label target')
        base=self.settings.get('base_url','').rstrip('/')
        if base:
            parts=urlsplit(base)
            if parts.scheme not in ('http','https') or not parts.netloc or parts.username or parts.password or parts.query or parts.fragment:raise ValueError('Invalid label base URL')
            return base+'/dashboard-filament/rolls?spool='+spool_uuid
        return 'quackslicer://spool/'+spool_uuid
