"""Admin-only HA adapter for coordinated material assignment."""
import asyncio
import logging
import re

from .access import manage_inventory
from .slot_assignment import AssignmentCoordinator, CommandNotSent, PROFILES
from .store import Conflict
from .topology import combined_slots


_LOGGER = logging.getLogger(__name__)


def printer_ready(hass, entity, stage_entity):
    state = hass.states.get(entity)
    stage = hass.states.get(stage_entity)
    return bool(state and state.state in ('idle', 'finish', 'failed')
                and stage and stage.state == 'idle'
                and hass.services.has_service('bambu_lab', 'set_filament'))


def slot_state(hass, entity):
    return reported_slot_state(hass.states.get(entity))


def reported_slot_state(state):
    if not state:
        return None
    observed = getattr(state, 'last_reported', None) or getattr(state, 'last_updated', None)
    return dict(state.attributes, available=state.state not in ('unknown', 'unavailable'),
                observed_at=observed.isoformat() if observed else None)


async def async_setup_assignment(hass, store, settings, publish):
    config = settings.get('printer_assignment')
    if config is None:
        return None
    if settings.get('mode') not in ('pilot','release') or not isinstance(config, dict):
        raise ValueError('Printer assignment requires explicit pilot configuration')
    if not isinstance(config.get('stage_entity'), str) or not config['stage_entity'].startswith('sensor.'):
        raise ValueError('Configure the printer current-stage sensor')
    from homeassistant.components.http import HomeAssistantView
    from homeassistant.components.frontend import add_extra_js_url
    from homeassistant.helpers import entity_registry as er
    from .ams import AmsTopology

    _, saved = await hass.async_add_executor_job(store.ams_configuration)
    topology = AmsTopology(hass, store, settings.get('printer_state_entity'), config.get('slots', {}), saved)

    def read_slot(slot):
        entity_id = coordinator.config['slots'].get(slot)
        if not entity_id or not topology.slot_available(slot, entity_id):
            return None
        return slot_state(hass, entity_id)

    async def send(payload):
        # Restrict configured targets to the installed Bambu integration.
        entity = er.async_get(hass).async_get(payload['entity_id'])
        if not entity or entity.platform != 'bambu_lab':
            raise CommandNotSent('Configured slot is not a Bambu entity')
        if not printer_ready(hass, settings.get('printer_state_entity'), config['stage_entity']):
            raise CommandNotSent('Printer became busy or unavailable; no metadata command was sent')
        slot = next((name for name, entity_id in coordinator.config['slots'].items()
                     if entity_id == payload['entity_id']), None)
        state = read_slot(slot)
        if not state or not state['available'] or (slot != 'EXT' and state.get('empty') is not False):
            raise CommandNotSent('Printer slot became unavailable or empty; no metadata command was sent')
        await hass.services.async_call('bambu_lab', 'set_filament', payload, blocking=True)

    coordinator = AssignmentCoordinator(store, {'slots': topology.entities(saved)}, send, read_slot,
        lambda:printer_ready(hass, settings.get('printer_state_entity'), config['stage_entity']),
        hass.async_add_executor_job, active_slots=combined_slots(store.base_slots, saved))
    coordinator.ams_topology = topology
    await hass.async_add_executor_job(coordinator.initialize)
    await hass.async_add_executor_job(coordinator.review_interrupted)

    target = config.get('failure_notify_service', settings.get('filament_check_notify_service'))
    if target is not None and (not isinstance(target, str) or
                               not re.fullmatch(r'notify\.mobile_app_[a-z0-9_]+', target)):
        raise ValueError('Assignment failure notifications require a Companion App service')
    in_flight = {}

    def nfc_complete(user_id, scan_id, broker, operation):
        if scan_id is not None and broker and operation.get('status') == 'confirmed':
            try:
                broker.route_complete(user_id, scan_id)
            except ValueError:
                pass

    async def report_failure(operation):
        # Keep the canonical binding unchanged. Persist review status and claim
        # at most one push per receipt, including across replay/restart.
        updated, send_push = await hass.async_add_executor_job(
            coordinator.record_confirmation_failure, operation, bool(target))
        if not send_push:
            return
        try:
            snapshot = await hass.async_add_executor_job(store.snapshot)
            roll = next((r for r in snapshot['spools'] if r['uuid'] == updated['spool_uuid']), {})
            name = ' '.join(filter(None, (roll.get('manufacturer'), roll.get('product')))) or 'Bestandsrolle'
            await hass.services.async_call('notify', target.split('.', 1)[1], {
                'title':'Filament-Zuweisung nicht bestätigt',
                'message':f"{updated['slot']} · {name}: {updated['message']}",
                'data':{'tag':'quack-assignment-'+updated['request_key']},
            }, blocking=True)
        except Exception:
            _LOGGER.exception('Unable to deliver the assignment failure notification')

    async def receive_deferred(data, user_id, scan_id, broker):
        fields = coordinator.request_fields(data)
        key = fields['request_key']
        if key in in_flight:
            current_fields, accepted = in_flight[key]
            if current_fields != fields:
                raise Conflict('Operation ID already belongs to a different assignment')
            return await asyncio.shield(accepted)
        accepted = asyncio.get_running_loop().create_future()
        in_flight[key] = (fields, accepted)
        coordinator.active_background.add(key)
        started = None

        def on_accepted(operation):
            nonlocal started
            started = operation
            if not accepted.done():
                accepted.set_result(dict(operation))

        async def run():
            try:
                result = await coordinator.assign(data, on_accepted=on_accepted)
                if not accepted.done():
                    on_accepted(result)
                if result['status'] == 'pending':
                    await report_failure(result)
                else:
                    nfc_complete(user_id, scan_id, broker, result)
                await publish()
            except asyncio.CancelledError:
                if not accepted.done():
                    accepted.cancel()
                raise
            except Exception as error:
                if not accepted.done():
                    accepted.set_exception(error)
                elif started and started['status'] == 'pending':
                    try:
                        message = str(error) if isinstance(error, Conflict) else 'Druckerstatus konnte nicht bestätigt werden.'
                        current = await hass.async_add_executor_job(coordinator.existing, fields)
                        await report_failure(dict(current or started, message=message))
                        await publish()
                    except Exception:
                        _LOGGER.exception('Unable to record printer assignment result')
            finally:
                in_flight.pop(key, None)
                coordinator.active_background.discard(key)

        # Runtime-owned task: the initiating UI or HTTP connection may close.
        hass.async_create_background_task(run(), f'quack material assignment {key}')
        return await asyncio.shield(accepted)

    class AssignmentView(HomeAssistantView):
        url = '/api/quack_materials/slot_assignment'
        extra_urls = ['/api/quack_material_demo/slot_assignment', '/api/quack_materials/v1/printers/slot-assignment']
        name = 'api:quack_material_demo:slot_assignment'
        requires_auth = True

        async def get(self, request):
            user = request.get('hass_user')
            if not manage_inventory(user, settings):
                return self.json({'error':'Inventory administrator access required'}, status_code=403)
            return self.json(await assignment_status(hass, coordinator))

        async def post(self, request):
            user = request.get('hass_user')
            if not manage_inventory(user, settings):
                return self.json({'error':'Inventory administrator access required'}, status_code=403)
            try:
                if request.content_length is None or not 0 < request.content_length <= 2048:
                    raise ValueError('Invalid request length')
                data = await request.json()
                if not isinstance(data, dict):
                    raise ValueError('Invalid assignment request')
                scan_id = data.get('nfc_request')
                broker = getattr(hass, 'data', {}).get('quack_material_demo_nfc')
                if scan_id is not None:
                    from uuid import UUID
                    scan_id = str(UUID(scan_id))
                    if data.get('request_key') != scan_id.replace('-', ''):
                        raise ValueError('NFC operation key mismatch')
                    if broker:
                        broker._route_prune()
                    if broker and scan_id in broker.requests:
                        broker.validate_assignment(user.id, scan_id, data)
                    else:
                        # Core restarts discard scan delivery, not durable operations.
                        fields = coordinator.request_fields(data)
                        existing = await hass.async_add_executor_job(coordinator.existing, fields)
                        if existing is None:
                            raise ValueError('NFC request unavailable')
                defer = data.get('defer', False)
                if type(defer) is not bool or (defer and (data.get('retry') or data.get('cancel'))):
                    raise ValueError('Invalid confirmation mode')
                if defer:
                    result = await receive_deferred(data, getattr(user, 'id', None), scan_id, broker)
                    return self.json(result, status_code=202 if result['status'] == 'pending' else 200)
                if data.get('request_key') in in_flight:
                    raise Conflict('Printer confirmation is still running')
                result = await coordinator.assign(data)
                nfc_complete(getattr(user, 'id', None), scan_id, broker, result)
                await publish()
                return self.json(result)
            except Conflict as error:
                return self.json({'error':str(error)}, status_code=409)
            except (KeyError, ValueError, TypeError):
                return self.json({'error':'Invalid assignment request'}, status_code=400)

    hass.http.register_view(AssignmentView())
    add_extra_js_url(hass, '/quack-materials/slot_picker.js?v=20261211.0800')
    return coordinator


async def assignment_status(hass, coordinator):
    return dict(enabled=True, slots=coordinator.config['slots'], profiles=PROFILES,
                slot_states={slot:coordinator.read_slot(slot) for slot in coordinator.config['slots']},
                ready=coordinator.ready(), pending=await hass.async_add_executor_job(coordinator.pending),
                metadata_sync=await hass.async_add_executor_job(coordinator.metadata_status))
