"""Optional identity checks for manual filament loads, separate from the stock ledger."""

import json
from .dispatch_storage import dispatch_bindings
import re
from time import monotonic
from uuid import UUID, uuid4

from .topology import SUPPORTED_SLOTS


def roll_name(roll):
    product = roll.get('product') or roll.get('material_type') or 'Filament'
    brand = roll.get('manufacturer') or ''
    if brand and not product.casefold().startswith(brand.casefold()):
        product = f'{brand} {product}'
    return ' · '.join(filter(None, (product, roll.get('color_name'), roll.get('color'))))


def read_roll(db, roll):
    row = db.execute('SELECT data FROM spool_state WHERE uuid=?', (roll,)).fetchone()
    return {**json.loads(row['data']), 'uuid': roll} if row else None


def live_roll(store, job, roll):
    with store.connection() as db:
        db.execute('BEGIN')
        dispatch = db.execute('''SELECT d.job_uuid FROM provider_dispatch AS d JOIN job_state AS j ON j.uuid=d.job_uuid
                                 WHERE d.job_uuid=? AND d.printer_id=? AND j.settlement IS NULL
                                   AND d.status IN ('accepted','observing')''',
                              (job, store.settings.get('provider_printer_id'))).fetchone()
        if dispatch and any(binding.get('manual_external') is True and binding.get('slot') == 'EXT'
                            and binding.get('spool_uuid') == roll for binding in dispatch_bindings(db, dispatch['job_uuid'])):
            return read_roll(db, roll)
        return None


def test_roll(store, slot):
    with store.connection() as db:
        db.execute('BEGIN')
        binding = db.execute('SELECT spool_uuid FROM slots WHERE id=?', (slot,)).fetchone()
        return read_roll(db, binding['spool_uuid']) if binding and binding['spool_uuid'] else None


class FilamentChecks:
    def __init__(self, clock=monotonic):
        self.clock = clock
        self.checks = {}
        self.arms = {}
        self.live = None
        self.dummy = None

    def begin(self, roll, *, slot, job=None, layer=None, step=None):
        self.checks = {key: value for key, value in self.checks.items() if value['deadline'] + 3600 > self.clock()}
        if job:
            for record in self.checks.values():
                if (record['job'], record['step']) == (job, step):
                    return self.view(record['id']), False
        previous = self.live if job else self.dummy
        self.expire(previous)
        ident = str(uuid4())
        self.checks[ident] = dict(id=ident, expected=roll_name(roll), roll=roll['uuid'], slot=slot,
                                  layer=layer, test=job is None, status='waiting', scanned=None,
                                  job=job, step=step, deadline=self.clock() + 900)
        if job:
            self.live = ident
        else:
            self.dummy = ident
        return self.view(ident), True

    def expire(self, ident):
        if ident in self.checks and self.checks[ident]['status'] in ('waiting', 'wrong'):
            self.checks[ident]['status'] = 'expired'

    def view(self, ident):
        record = self.checks[ident]
        if record['deadline'] <= self.clock():
            self.expire(ident)
        return {key: record[key] for key in ('id', 'expected', 'slot', 'layer', 'test', 'status', 'scanned')}

    def end_live(self):
        self.expire(self.live)

    def close(self, ident, user):
        if self.arms.get(user) == ident:
            self.arms.pop(user)

    def arm(self, ident, user):
        if self.view(ident)['status'] in ('waiting', 'wrong'):
            self.arms[user] = ident

    def armed(self, user):
        ident = self.arms.get(user)
        if ident in self.checks and self.view(ident)['status'] in ('waiting', 'wrong'):
            return ident
        self.arms.pop(user, None)
        return None

    def scan(self, ident, roll):
        new_match = False
        if self.view(ident)['status'] in ('waiting', 'wrong'):
            record = self.checks[ident]
            record['scanned'] = roll_name(roll)
            new_match = record['roll'] == roll['uuid']
            record['status'] = 'match' if new_match else 'wrong'
        return self.view(ident), new_match


async def setup_filament_checks(hass, store, settings, allowed):
    target = settings.get('filament_check_notify_service')
    if target is None:
        return None
    if not isinstance(target, str) or not re.fullmatch(r'notify\.mobile_app_[a-z0-9_]+', target):
        raise ValueError('filament_check_notify_service must name one Companion App service')

    import asyncio
    import logging
    import voluptuous as vol
    from homeassistant.components.http import HomeAssistantView
    from homeassistant.helpers.event import async_track_state_change_event
    from homeassistant.helpers.service import async_register_admin_service
    from .access import may_write

    log = logging.getLogger(__name__)
    check_state = FilamentChecks()
    domain, service = target.split('.', 1)
    notification_lock = asyncio.Lock()

    async def send_notification(result, payload):
        async with notification_lock:
            current = check_state.dummy if result['test'] else check_state.live
            if result['id'] != current:
                return  # A newer check now owns this notification tag.
            tag = 'quack-ext-check-test' if result['test'] else 'quack-ext-check-live'
            data = {**payload.get('data', {}), 'tag': tag}
            try:
                await hass.services.async_call(domain, service, {**payload, 'data': data}, blocking=True)
            except Exception:
                log.warning('Could not send optional filament-check notification', exc_info=True)

    async def notify(result):
        uri = '/dashboard-filament/prints?filament_check=' + result['id']
        if result['test']:
            title = 'P2S – Test der Rollenprüfung'
            message = f"Bitte die Rolle aus Slot {result['slot']} scannen. Erwartet: {result['expected']}."
        else:
            title = 'P2S – Externes Filament laden'
            message = f"Bitte {result['expected']} einlegen."
        await send_notification(result, {'title': title, 'message': message, 'data': {
            'actions': [{'action': 'URI', 'title': 'Rolle prüfen (optional)', 'uri': uri}],
            'url': uri, 'clickAction': uri,
        }})

    async def start_dummy(slot):
        roll = await hass.async_add_executor_job(test_roll, store, slot)
        if roll is None:
            return None
        result, _ = check_state.begin(roll, slot=slot)
        await notify(result)
        return result

    async def dummy_service(call):
        if await start_dummy(call.data['slot']) is None:
            from homeassistant.exceptions import ServiceValidationError
            raise ServiceValidationError('The selected slot has no assigned inventory roll')

    # This explicit admin service sends a dummy notification and has no print command.
    async_register_admin_service(hass, 'quack_materials', 'test_filament_check', dummy_service,
                                 schema=vol.Schema({vol.Required('slot'): vol.In(SUPPORTED_SLOTS)}))

    async def scan(ident, spool):
        def find():
            with store.connection() as db:
                return read_roll(db, spool)
        roll = await hass.async_add_executor_job(find)
        if roll is None:
            return None
        result, new_match = check_state.scan(ident, roll)
        if new_match:
            await send_notification(result, {'message': 'clear_notification'})
        return result

    class FilamentCheckView(HomeAssistantView):
        url = '/api/quack_materials/filament_check/{ident}'
        extra_urls = ['/api/quack_material_demo/filament_check/{ident}', '/api/quack_materials/v1/filament-checks/{ident}']
        name = 'api:quack_materials:filament_check'
        requires_auth = True

        async def get(self, request, ident):
            user = request.get('hass_user')
            if not getattr(user, 'is_admin', False):
                return self.json({'error': 'Administrator access required'}, status_code=403)
            try:
                return self.json(check_state.view(check_state.dummy if ident == 'test' else ident))
            except KeyError:
                return self.json({'error': 'Die Rollenprüfung ist nicht mehr verfügbar.'}, status_code=404)

        async def post(self, request, ident):
            user = request.get('hass_user')
            permitted = may_write(user, allowed, 'provider_job') if ident == 'live' else getattr(user, 'is_admin', False)
            if not permitted:
                return self.json({'error': 'Filament check access denied'}, status_code=403)
            if not 0 < (request.content_length or 0) <= 2048:
                return self.json({'error': 'Invalid filament check request'}, status_code=400)
            try:
                data = await request.json()
                if not isinstance(data, dict):
                    raise ValueError('Expected object')
                if ident == 'live':
                    layer, step = data['layer'], data['step']
                    if (set(data) != {'job_uuid', 'spool_uuid', 'layer', 'step'} or type(layer) is not int or
                            not 0 <= layer <= 100000 or not isinstance(step, str) or not re.fullmatch(r'[A-Za-z0-9:_-]{1,80}', step)):
                        raise ValueError('Invalid load step')
                    job, spool = str(UUID(data['job_uuid'])), str(UUID(data['spool_uuid']))
                    roll = await hass.async_add_executor_job(live_roll, store, job, spool)
                    if roll is None:
                        return self.json({'error': 'No active manual EXT binding for this roll'}, status_code=409)
                    result, created = check_state.begin(roll, slot='EXT', job=job, layer=layer, step=step)
                    if created:
                        await notify(result)
                    return self.json(result)
                if ident not in check_state.checks:
                    return self.json({'error': 'Die Rollenprüfung ist nicht mehr verfügbar.'}, status_code=404)
                if data == {'arm': True}:
                    check_state.arm(ident, user.id)
                elif data == {'close': True}:
                    check_state.close(ident, user.id)
                elif set(data) == {'spool_uuid'}:
                    result = await scan(ident, str(UUID(data['spool_uuid'])))
                    if result is None:
                        return self.json({'error': 'Diese Rolle ist in HA unbekannt.'}, status_code=404)
                else:
                    raise ValueError('Unknown optional check operation')
                return self.json(check_state.view(ident))
            except (ValueError, KeyError, TypeError, AttributeError):
                return self.json({'error': 'Ungültige Anfrage zur Rollenprüfung.'}, status_code=400)

    hass.http.register_view(FilamentCheckView())

    status_entity = settings.get('printer_state_entity')
    if status_entity:
        async def on_status(event):
            state = event.data.get('new_state')
            if state is not None and state.state.lower() in ('finish', 'finished', 'failed', 'idle', 'cancelled'):
                check_state.end_live()

        cancel = async_track_state_change_event(hass, [status_entity], on_status)
        hass.bus.async_listen_once('homeassistant_stop', lambda event: cancel())

    async def optional_nfc_scan(owner, roll):
        ident = check_state.armed(owner)
        return ident is not None and await scan(ident, roll) is not None

    return optional_nfc_scan
