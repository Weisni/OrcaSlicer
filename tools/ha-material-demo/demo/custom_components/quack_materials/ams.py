"""Discover additional trays from the configured Bambu printer and confirm their identity."""

import asyncio
import re

from .access import manage_inventory
from .store import Conflict
from .topology import ADDITIONAL_AMS, AMS_FOR_SLOT


def unit_label(index):
    return f'AMS {ADDITIONAL_AMS[index][0][0]}' if index < 128 else f'AMS HT {index - 127}'


class AmsTopology:
    def __init__(self, hass, store, state_entity, base_entities, saved):
        self.hass = hass
        self.store = store
        self.state_entity = state_entity
        self.base_entities = base_entities
        self.saved = saved

    def entities(self, units):
        return {**self.base_entities, **{slot: entity for unit in units.values()
                                        for slot, entity in unit['slots'].items()}}

    def detected(self):
        from homeassistant.helpers import device_registry as dr, entity_registry as er

        entities = er.async_get(self.hass)
        printer = entities.async_get(self.state_entity)
        if not printer or printer.platform != 'bambu_lab' or not printer.device_id:
            return {}
        coordinator = self.hass.data.get('bambu_lab', {}).get(printer.config_entry_id)
        if coordinator is None or not hasattr(coordinator, 'get_model'):
            return {}
        model = coordinator.get_model()
        reported = getattr(getattr(model, 'ams', None), 'data', None) or {}
        devices = dr.async_get(self.hass)
        result = {}
        for index, slots in ADDITIONAL_AMS.items():
            unit = reported.get(index)
            if unit is None or not unit.serial:
                continue
            device = devices.async_get_device(identifiers={('bambu_lab', unit.serial)})
            result[index] = None
            models = ('AMS', 'AMS 2 Pro') if index < 128 else ('AMS HT',)
            if not device or device.via_device_id != printer.device_id or device.model not in models:
                continue
            trays = {}
            for entry in er.async_entries_for_device(entities, device.id):
                if (entry.platform != 'bambu_lab' or entry.config_entry_id != printer.config_entry_id
                        or getattr(entry, 'disabled_by', None) is not None
                        or not entry.entity_id.startswith('sensor.')):
                    continue
                match = re.search(r'_tray_([1-4])$', entry.unique_id)
                if not match:
                    continue
                tray = int(match[1]) - 1
                if tray >= len(slots):
                    continue
                if slots[tray] in trays:
                    trays = {}
                    break
                state = self.hass.states.get(entry.entity_id)
                if (state and state.state not in ('unknown', 'unavailable')
                        and not state.attributes.get('restored') and type(state.attributes.get('empty')) is bool):
                    trays[slots[tray]] = entry.entity_id
            if trays.keys() == set(slots):
                result[index] = {'device_id': device.id, 'slots': trays}
        return result

    def slot_available(self, slot, entity):
        index = AMS_FOR_SLOT.get(slot)
        if index is None:
            return True
        current = self.detected().get(index)
        return bool(current and current == self.saved.get(index) and current['slots'].get(slot) == entity)

    def check_print_bindings(self, request):
        if not isinstance(request, dict) or request.get('command') != 'prepare_print':
            return
        data = request.get('data')
        allocations = data.get('allocations') if isinstance(data, dict) else None
        if not isinstance(allocations, list):
            return
        for allocation in allocations:
            slot = allocation.get('slot') if isinstance(allocation, dict) else None
            if isinstance(slot, str) and slot in AMS_FOR_SLOT:
                unit = self.saved.get(AMS_FOR_SLOT[slot], {})
                if not self.slot_available(slot, unit.get('slots', {}).get(slot)):
                    raise Conflict('Die AMS-Zuordnung ist am Drucker nicht mehr verfügbar. Bitte prüfe die Materialplätze.')

    async def inventory(self):
        revision, units = await self.hass.async_add_executor_job(self.store.ams_configuration)
        detected = self.detected()
        rows = []
        for index in sorted(detected.keys() | units.keys()):
            record = detected.get(index)
            rows.append({'id': index, 'label': unit_label(index), 'active': index in units,
                         'available': bool(record and (index not in units or record == units[index])),
                         'slots': list(ADDITIONAL_AMS[index])})
        return {'revision': revision, 'units': rows}


def register_ams_view(hass, coordinator, on_change):
    from homeassistant.components.http import HomeAssistantView
    from .slot_assignment import validate_config
    from .topology import combined_slots

    topology = coordinator.ams_topology

    class AmsView(HomeAssistantView):
        url = '/api/quack_materials/ams'
        name = 'api:quack_materials:ams'
        requires_auth = True

        async def get(self, request):
            user = request.get('hass_user')
            if not manage_inventory(user, topology.store.settings):
                return self.json({'error': 'Keine Berechtigung zur AMS-Verwaltung.'}, status_code=403)
            return self.json(await topology.inventory())

        async def post(self, request):
            user = request.get('hass_user')
            if not manage_inventory(user, topology.store.settings):
                return self.json({'error': 'Keine Berechtigung zur AMS-Verwaltung.'}, status_code=403)
            try:
                length = getattr(request, 'content_length', None)
                if length is None or not 0 < length <= 512:
                    raise ValueError('Ungültige AMS-Anfrage.')
                data = await request.json()
                if (not isinstance(data, dict) or data.keys() != {'id', 'enabled', 'revision'}
                        or type(data['id']) is not int or data['id'] not in ADDITIONAL_AMS
                        or type(data['enabled']) is not bool):
                    raise ValueError('Ungültige AMS-Anfrage.')
                index = data['id']
                async with coordinator.lock:
                    if not coordinator.ready() or await hass.async_add_executor_job(coordinator.pending):
                        raise Conflict('Der Drucker muss verfügbar und im Leerlauf sein. Löse offene Materialzuordnungen zuerst.')
                    record = topology.detected().get(index) if data['enabled'] else None
                    if data['enabled'] and not record:
                        raise Conflict('Für dieses AMS sind noch keine vollständigen, aktuellen Druckersensoren verfügbar.')
                    proposed = dict(topology.saved)
                    if record:
                        proposed[index] = record
                    else:
                        proposed.pop(index, None)
                    config = validate_config({'slots': topology.entities(proposed)},
                                             combined_slots(topology.store.base_slots, proposed))
                    async def apply():
                        topology.saved = await hass.async_add_executor_job(topology.store.set_managed_ams,
                            index, record, data['revision'])
                        coordinator.config = config
                        on_change()

                    # Preserve the persisted configuration and runtime subscription together if HTTP disconnects.
                    task = asyncio.create_task(apply())
                    try:
                        await asyncio.shield(task)
                    except asyncio.CancelledError:
                        await task
                        raise
                return self.json(await topology.inventory())
            except Conflict as error:
                return self.json({'error': str(error)}, status_code=409)
            except (TypeError, ValueError, KeyError) as error:
                return self.json({'error': str(error)}, status_code=400)

    hass.http.register_view(AmsView())
