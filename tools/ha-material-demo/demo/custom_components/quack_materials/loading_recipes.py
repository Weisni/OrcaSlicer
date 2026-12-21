"""Durable AMS plans. Only explicit placement uses the normal assignment coordinator."""
import asyncio
import hashlib
import json
import re
import time
from uuid import uuid4

from .slot_assignment import printer_payload, material_matches
from .store import Conflict, now


def require(condition, message):
    if not condition:
        raise Conflict(message)


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True).encode()).hexdigest()


def label(roll):
    if not roll:
        return 'Unbekannte Rolle'
    return ' · '.join(str(v) for v in (roll.get('manufacturer'), roll.get('material_type'),
        roll.get('product'), roll.get('color'), '#' + roll['uuid'][:8]) if v)


def validate(data):
    rows = data['rows']
    if (not isinstance(data['name'], str) or not re.fullmatch(r'[^/\\\x00-\x1f]{1,96}', data['name'])
            or type(data['plate']) is not int or not 0 <= data['plate'] <= 1024
            or not isinstance(rows, list) or not 1 <= len(rows) <= 128):
        raise ValueError('Invalid recipe')
    seen, indices = set(), set()
    for row in rows:
        uuid, mass = row['spool_uuid'], row['estimated_mg']
        if (not isinstance(uuid, str) or uuid in seen or
                not isinstance(row['indices'], list) or not row['indices'] or
                (data['plate'] == 0 and mass is not None) or
                (data['plate'] and (type(mass) is not int or not 0 < mass <= 10**12))):
            raise ValueError('Invalid recipe line')
        seen.add(uuid)
        for index in row['indices']:
            if type(index) is not int or not 0 <= index < 1024 or index in indices:
                raise ValueError('Invalid filament index')
            indices.add(index)


class Recipes:
    def __init__(self, store, coordinator, printer, execute):
        self.store, self.ams, self.printer, self.run = store, coordinator, printer, execute
        self.lock = asyncio.Lock()
        self.scan = None

    def initialize(self):
        with self.store.connection() as db:
            db.executescript("""
                CREATE TABLE IF NOT EXISTS loading_recipes(
                    id TEXT PRIMARY KEY, creator TEXT, request_key TEXT, signature TEXT,
                    printer TEXT, name TEXT, plate INTEGER, created TEXT, state TEXT,
                    owner TEXT, revision INTEGER, push TEXT, UNIQUE(creator,request_key));
                CREATE UNIQUE INDEX IF NOT EXISTS one_loader ON loading_recipes(printer)
                    WHERE state='active';
                CREATE TABLE IF NOT EXISTS loading_steps(
                    recipe TEXT REFERENCES loading_recipes(id), slot TEXT, spool_uuid TEXT,
                    indices TEXT, estimated_mg INTEGER, entity TEXT, previous TEXT,
                    initial_revision INTEGER, removal INTEGER, method TEXT, actor TEXT,
                    confirmed TEXT, confirmed_revision INTEGER, operation TEXT,
                    PRIMARY KEY(recipe,slot), UNIQUE(recipe,spool_uuid));
            """)

    def read(self, ident=None):
        with self.store.connection() as db:
            if ident is None:
                return [dict(row) for row in db.execute("""SELECT id,name,plate,created,state,revision
                    FROM loading_recipes WHERE printer=? AND state!='cancelled'
                    ORDER BY state='active' DESC, rowid DESC LIMIT 50""", (self.printer,))]
            row = db.execute('SELECT * FROM loading_recipes WHERE id=? AND printer=?',
                             (ident, self.printer)).fetchone()
            require(row, 'Laderezept nicht gefunden.')
            return dict(row, rows=[dict(line) for line in db.execute(
                'SELECT * FROM loading_steps WHERE recipe=? ORDER BY rowid', (ident,))])

    def change(self, plan, **fields):
        with self.store.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            if fields.get('state') == 'active':
                other = db.execute("SELECT id FROM loading_recipes WHERE printer=? AND state='active' AND id<>?",
                                   (self.printer, plan['id'])).fetchone()
                require(not other, 'Zuerst das aktive Rezept pausieren.')
            sets = ','.join(key + '=?' for key in fields)
            changed = db.execute(f'UPDATE loading_recipes SET {sets},revision=revision+1 WHERE id=? AND revision=?',
                                 (*fields.values(), plan['id'], plan['revision']))
            require(changed.rowcount, 'Rezept wurde geändert. Bitte aktualisieren.')

    def record(self, plan, slot, **fields):
        with self.store.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            changed = db.execute('UPDATE loading_recipes SET revision=revision+1 WHERE id=? AND revision=?',
                                 (plan['id'], plan['revision']))
            require(changed.rowcount, 'Rezept wurde geändert. Bitte aktualisieren.')
            sets = ','.join(key + '=?' for key in fields)
            db.execute(f'UPDATE loading_steps SET {sets} WHERE recipe=? AND slot=?',
                       (*fields.values(), plan['id'], slot))

    def lookup(self, user, key, signature):
        with self.store.connection() as db:
            old = db.execute('SELECT id,signature FROM loading_recipes WHERE creator=? AND request_key=?',
                             (user, key)).fetchone()
            if old:
                require(old['signature'] == signature, 'Diese Anfrage gehört zu einem anderen Rezept.')
                return old['id']

    def save(self, data, user, lines):
        ident = str(uuid4())
        with self.store.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            db.execute("INSERT INTO loading_recipes VALUES(?,?,?,?,?,?,?,?,'saved',NULL,1,'pending')",
                       (ident, user, data['key'], digest(data), self.printer, data['name'], data['plate'], now()))
            for line, target in lines:
                db.execute("""INSERT INTO loading_steps(recipe,slot,spool_uuid,indices,estimated_mg,
                    entity,previous,initial_revision,removal) VALUES(?,?,?,?,?,?,?,?,?)""",
                    (ident, line['slot'], line['spool_uuid'], ','.join(map(str, line['indices'])),
                     line['estimated_mg'], target['entity'], target['spool_uuid'], target['revision'],
                     int(target['spool_uuid'] != line['spool_uuid'] and target['present'])))
        return ident

    def inventory(self):
        stock = self.store.snapshot(provider=True)
        return stock, self.ams.pending(), self.ams.metadata_status()

    async def current(self):
        stock, pending, metadata = await self.run(self.inventory)
        rolls = {r['uuid']: r for r in stock['spools']}
        slots = {}
        for binding in stock['slots']:
            slot = binding['id']
            if slot == 'EXT' or slot not in self.ams.config['slots']:
                continue
            sensor = self.ams.read_slot(slot) or {}
            online = bool(sensor.get('available') and type(sensor.get('empty')) is bool)
            slots[slot] = dict(binding, entity=self.ams.config['slots'][slot], sensor=sensor,
                present=online and not sensor['empty'], online=online,
                blocked=bool(pending or slot in self.ams.presence_events or
                    metadata.get(slot, {}).get('status') in ('pending','uncertain')))
        return stock['revision'], rolls, slots

    async def preview(self, data):
        validate(data)
        _, rolls, slots = await self.current()
        rows, used = [], set()
        wanted = {r['spool_uuid'] for r in data['rows']}
        for row in data['rows']:
            uid = row['spool_uuid']
            roll = rolls.get(uid)
            require(roll, 'Rolle fehlt im Bestand. Bitte die Auswahl aktualisieren.')
            mass = row['estimated_mg']
            available = roll['available_mg']
            grams = f'{available/1000:.1f} g verfügbar'
            if mass is not None:
                grams = f'{mass/1000:.1f} g benötigt · ' + grams
                if available < mass:
                    grams += ' · Bestand knapp!'
            options, keep, free = [], None, None
            for slot, target in slots.items():
                if not target['online']:
                    continue
                try:
                    printer_payload(roll, slot, self.ams.config)
                except Conflict:
                    continue
                old = target['spool_uuid']
                replace = old != uid and bool(old or target['present'])
                description = 'frei'
                if old == uid:
                    keep = slot
                    description = 'passt' if target['present'] else 'einlegen'
                elif replace:
                    description = 'ersetzen · ' + (label(rolls.get(old)) if old else 'unbekannt')
                elif slot not in used and old not in wanted and free is None:
                    free = slot
                expected = digest([target['entity'], old, target['revision'], target['present']])
                options.append(dict(slot=slot, label=slot + ' · ' + description, replace=replace, expected=expected))
            pick = keep or free
            used.add(pick)
            rows.append(dict(label=label(roll) + '\n' + grams, slot=pick, choices=options))
        return rows, slots

    async def create(self, data, user):
        if not re.fullmatch(r'[a-z0-9-]{16,64}', data['key']):
            raise ValueError('Invalid recipe request key')
        old = await self.run(self.lookup, user, data['key'], digest(data))
        if old:
            return old, False
        options, slots = await self.preview(data)
        lines, used = [], set()
        for row, option in zip(data['rows'], options):
            slot = row['slot']
            require(slot not in used and any(o['slot'] == slot and o['expected'] == row['expected']
                    for o in option['choices']), 'Slot geändert oder nicht verfügbar. Rezept neu öffnen.')
            used.add(slot)
            lines.append((row, slots[slot]))
        return await self.run(self.save, data, user, lines), True

    def scan_event(self, owner, device, uid, event):
        scan = self.scan
        if not scan or (owner, device) != (scan['user'], scan['device']) or time.time() >= scan['until']:
            return False
        if event.time_fired.timestamp() < scan['start'] or event.context.id in scan['events']:
            return True
        scan['events'].add(event.context.id)
        scan['found'] = uid
        return True

    def evidence(self, plan, client, slot):
        scan = self.scan
        if (scan and scan['id'] == plan['id'] and scan['owner'] == client and scan['slot'] == slot
                and scan['revision'] == plan['revision'] and time.time() < scan['until']):
            return scan

    async def reconcile(self, plan):
        for row in plan['rows']:
            if not row['operation']:
                continue
            request = json.loads(row['operation'])
            receipt = await self.run(self.ams.existing, request)
            if receipt and receipt['status'] == 'pending':
                continue
            fields = dict(operation=None, method=None, actor=None)
            if receipt and receipt['status'] == 'confirmed':
                fields = dict(operation=None, confirmed=receipt.get('confirmed_at', now()),
                              confirmed_revision=request['revision'] + 1)
            await self.run(lambda: self.record(plan, row['slot'], **fields))
            plan = await self.run(self.read, plan['id'])
        return plan

    async def view(self, plan, client):
        revision, rolls, slots = await self.current()
        lines = []
        ready = self.ams.ready()
        for row in plan['rows']:
            slot, uid = row['slot'], row['spool_uuid']
            target, roll = slots.get(slot), rolls.get(uid)
            state, message, done = 'load', '', False
            source = next((s for s, t in slots.items() if s != slot and t['spool_uuid'] == uid), None)
            try:
                require(target and target['entity'] == row['entity'] and target['online'], 'Slot nicht verfügbar.')
                require(roll, 'Rolle fehlt im Bestand.')
                payload = printer_payload(roll, slot, self.ams.config)
                if row['operation']:
                    state, message = 'pending', 'Offene Zuweisung unter „Drucker & Slots“ prüfen.'
                elif target['spool_uuid'] == uid and target['present'] and material_matches(target['sensor'], payload):
                    require(slot not in self.ams.presence_events, 'Entnahme wird verarbeitet.')
                    done, state = True, 'done'
                    message = row['method'] if row['confirmed_revision'] == target['revision'] else 'Bereits zugeordnet'
                else:
                    require(ready, 'Drucker muss online und im Leerlauf sein.')
                    require(not target['blocked'], 'Offene Zuordnung oder Entnahme zuerst prüfen.')
                    require(not roll.get('reserved_mg'), 'Rolle ist für einen Druck reserviert.')
                    if source:
                        state, message = 'remove', f'Rolle zuerst aus {source} entnehmen.'
                    elif target['spool_uuid'] not in (None, uid):
                        require(target['spool_uuid'] == row['previous'] and target['revision'] == row['initial_revision'],
                                'Belegung geändert. Rezept in Quack neu prüfen.')
                        state, message = 'remove', 'Entnehmen · ' + label(rolls.get(row['previous']))
                    elif row['removal'] and not row['previous']:
                        state, message = 'remove', 'Unbekannte Rolle entfernen und leeren Slot bestätigen.'
                    else:
                        message = 'Eingelegt · Zuordnung bestätigen' if target['present'] else 'Rolle einlegen'
            except Conflict as exc:
                state, message = 'blocked', str(exc)
            proof = self.evidence(plan, client, slot)
            found = proof and proof.get('found')
            lines.append(dict(slot=slot, spool_uuid=uid, label=label(roll), color=(roll or {}).get('color'),
                available_mg=(roll or {}).get('available_mg'), estimated_mg=row['estimated_mg'],
                state=state, done=done, message=message, present=bool(target and target['present']),
                slot_revision=target['revision'] if target else None, source=source,
                clearable=bool(state == 'remove' and not source and not target['present'] and not row['previous']),
                scan=('match' if found == uid else 'wrong' if found else 'waiting') if proof else None,
                scanned=label(rolls.get(found)) if found else None))
        count = sum(line['done'] for line in lines)
        result = {k: plan[k] for k in ('id','name','plate','revision','state','push')}
        result.update(rows=lines, mine=bool(client and plan['owner'] == client), ready=ready, slots=list(slots),
                      inventory_revision=revision, complete=count == len(lines),
                      progress=f"{count} von {len(lines)} Rollen bestätigt · " +
                      ' · '.join(r['slot'] + (' ✓' if r['done'] else ' offen') for r in lines))
        return result

    async def control(self, data, user, client, broker, publish):
        plan = await self.reconcile(await self.run(self.read, data['id']))
        action = data['action']
        view = await self.view(plan, client)
        if action == 'status':
            return view
        require(plan['revision'] == data['revision'], 'Rezept wurde geändert. Bitte aktualisieren.')
        require(plan['state'] != 'cancelled', 'Rezept abgebrochen.')
        require(not any(row['operation'] for row in plan['rows']), 'Offene Zuweisung unter „Drucker & Slots“ prüfen.')
        if action in ('open', 'takeover'):
            require(plan['state'] != 'active' or view['mine'] or action == 'takeover',
                    'Anderes Gerät aktiv. Übernahme bestätigen.')
            await self.run(lambda: self.change(plan, state='active', owner=client))
            self.scan = None
        else:
            require(view['mine'] and plan['state'] == 'active', 'Rezept zuerst auf diesem Gerät öffnen.')
            if action in ('pause', 'cancel', 'finish'):
                require(action != 'finish' or view['complete'], 'Es fehlen noch Rollen.')
                state = {'pause':'paused', 'cancel':'cancelled', 'finish':'complete'}[action]
                await self.run(lambda: self.change(plan, state=state, owner=None))
                self.scan = None
            else:
                slot = data['slot']
                line = next((r for r in view['rows'] if r['slot'] == slot), None)
                require(line and line['spool_uuid'] == data['spool_uuid'], 'Rolle oder Slot geändert.')
                require(line['slot_revision'] == data['slot_revision'], 'Slot geändert. Bitte aktualisieren.')
                if action == 'removed':
                    require(line['clearable'], 'Auf die Leermeldung des AMS warten.')
                    await self.run(lambda: self.record(plan, slot, removal=0))
                elif action == 'disarm':
                    self.scan = None
                else:
                    require(line['state'] == 'load', line['message'])
                    if action == 'arm':
                        require(broker, 'NFC ist nicht aktiviert.')
                        device = broker.poll(user, data['client_key']).get('device_id') or broker.defaults.get(user)
                        require(device, 'Zuerst das NFC-Gerät in der Rollenverwaltung wählen.')
                        self.scan = dict(id=plan['id'], revision=plan['revision'], user=user, owner=client,
                                         slot=slot, device=device, start=time.time(), until=time.time()+90, events=set())
                    elif action == 'confirm':
                        require(data['placed'] is True and line['present'], 'Rolle einlegen und den AMS-Sensor abwarten.')
                        method = data['method']
                        require(method in ('NFC','Manuell'), 'Bestätigungsmethode fehlt.')
                        proof = self.evidence(plan, client, slot)
                        if method == 'NFC':
                            require(proof and proof.get('found') == line['spool_uuid'], 'Rolle erneut scannen.')
                        else:
                            require(not proof, 'NFC-Prüfung zuerst beenden.')
                        self.scan = None
                        request = dict(slot=slot, spool_uuid=line['spool_uuid'], revision=line['slot_revision'],
                                       inventory_revision=view['inventory_revision'], request_key=uuid4().hex)
                        await self.run(lambda: self.record(plan, slot, operation=json.dumps(request), method=method, actor=user))
                        try:
                            await self.ams.assign(request)
                        finally:
                            await publish()
                    else:
                        raise ValueError('Unknown action')
        updated = await self.reconcile(await self.run(self.read, plan['id']))
        return await self.view(updated, client)


async def notify(hass, settings, plan, clear=False):
    target = settings.get('filament_check_notify_service', '')
    if not target or not re.fullmatch(r'notify\.mobile_app_[a-z0-9_]+', target):
        return 'disabled'
    url = '/dashboard-filament/loading?recipe=' + plan['id']
    tag = 'quack-loading-' + plan['id']
    plate = f" · Platte {plan['plate']}" if plan['plate'] else ''
    body = dict(message='clear_notification', data=dict(tag=tag)) if clear else dict(
        title='AMS-Laderezept', message=plan['name'] + plate + ' · ' + ', '.join(r['slot'] for r in plan['rows']),
        data=dict(tag=tag, url=url, clickAction=url))
    try:
        await asyncio.wait_for(hass.services.async_call('notify', target.split('.')[1], body, blocking=True), 6)
        return 'sent'
    except Exception:
        return 'unconfirmed'


async def setup_recipes(hass, settings, store, ams, publish):
    from homeassistant.components.frontend import add_extra_js_url
    from homeassistant.components.http import HomeAssistantView
    from .access import may_read
    add_extra_js_url(hass, '/quack-materials/loading_recipes.js?v=20261221.1')
    printer = settings.get('provider_printer_id')
    if not ams or not printer:
        return
    recipes = Recipes(store, ams, printer, hass.async_add_executor_job)
    await recipes.run(recipes.initialize)
    hass.data['quack_loading_recipes'] = recipes

    class RecipeView(HomeAssistantView):
        url = '/api/quack_materials/v1/loading-recipes'
        name = 'api:quack_materials:loading_recipes'
        requires_auth = True

        async def post(self, request):
            user = request.get('hass_user')
            try:
                if not user or not request.content_length or request.content_length > 65536:
                    return self.json({'error':'Invalid request'}, status_code=400)
                data = await request.json()
                action = data['action']
                planner = may_read(user, settings.get('allowed_sync_users', []))
                manager = user.is_admin
                if not (manager or (planner and action in ('preview','create','status'))):
                    return self.json({'error':'Keine Berechtigung für Laderezepte.'}, status_code=403)
                if action in ('preview','create') or not manager or 'printer' in data:
                    require(data.get('printer') == printer, 'Gekoppelter Drucker stimmt nicht überein.')
                client = None
                if 'client_key' in data:
                    if not re.fullmatch('[a-f0-9]{64}', data['client_key']):
                        raise ValueError('Invalid client')
                    client = digest([user.id, data['client_key']])
                async with recipes.lock:
                    if action == 'list':
                        return self.json(dict(recipes=await recipes.run(recipes.read)))
                    if action == 'preview':
                        rows, _ = await recipes.preview(data)
                        return self.json(dict(ams_loading_recipes_v1=True, printer=printer, rows=rows))
                    if action == 'create':
                        ident, created = await recipes.create(data, user.id)
                        plan = await recipes.run(recipes.read, ident)
                        if created:
                            outcome = await notify(hass, settings, plan)
                            await recipes.run(lambda: recipes.change(plan, push=outcome))
                            plan = await recipes.run(recipes.read, ident)
                        result = await recipes.view(plan, client)
                        result['progress'] += ' · ' + ('Push an HA übergeben' if plan['push'] == 'sent'
                            else 'Push unbestätigt. In HA unter Laderezepte öffnen.')
                        return self.json(result)
                    require(action == 'status' or client, 'Gerätekennung fehlt.')
                    result = await recipes.control(data, user.id, client, hass.data.get('quack_material_demo_nfc'), publish)
                    if action in ('finish','cancel'):
                        await notify(hass, settings, result, True)
                    return self.json(result)
            except Conflict as exc:
                return self.json({'error':str(exc)}, status_code=409)
            except (TypeError, ValueError, KeyError, AttributeError):
                return self.json({'error':'Ungültige Rezeptdaten.'}, status_code=400)

    hass.http.register_view(RecipeView())
