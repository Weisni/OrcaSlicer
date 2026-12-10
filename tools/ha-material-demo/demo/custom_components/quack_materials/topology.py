"""Slot identities shared by HA inventory and QuackSlicer for the paired P2S."""
import json
import re

SLOTS = ('A1', 'A2', 'A3', 'A4', 'HT1', 'EXT')
ADDITIONAL_AMS = {
    **{index: tuple(f'{prefix}{tray}' for tray in range(1, 5))
       for index, prefix in enumerate('BCD', 1)},
    **{index: (f'HT{index - 127}',) for index in range(129, 132)},
}
SUPPORTED_SLOTS = (*('A1', 'A2', 'A3', 'A4'),
                   *(slot for index in range(1, 4) for slot in ADDITIONAL_AMS[index]),
                   'HT1', 'HT2', 'HT3', 'HT4', 'EXT')
AMS_FOR_SLOT = {slot: index for index, slots in ADDITIONAL_AMS.items() for slot in slots}


def enabled_slots(settings):
    selected = settings.get('enabled_slots', list(SLOTS))
    if (not isinstance(selected, list) or not selected
            or any(not isinstance(slot, str) or slot not in SLOTS for slot in selected)
            or len(set(selected)) != len(selected)):
        raise ValueError('enabled_slots must be a nonempty unique subset of A1-A4, HT1 and EXT')
    return tuple(slot for slot in SLOTS if slot in selected)


def validate_ams_record(index, record):
    if type(index) is not int or index not in ADDITIONAL_AMS:
        raise ValueError('Ungültige AMS-Adresse.')
    if record is None:
        return
    if (not isinstance(record, dict) or record.keys() != {'device_id', 'slots'}
            or not isinstance(record['device_id'], str)
            or not re.fullmatch(r'[A-Za-z0-9_-]{1,128}', record['device_id'])
            or not isinstance(record['slots'], dict)
            or record['slots'].keys() != set(ADDITIONAL_AMS[index])
            or any(not isinstance(entity, str) or not re.fullmatch(r'sensor\.[a-z0-9_]+', entity)
                   for entity in record['slots'].values())
            or len(set(record['slots'].values())) != len(record['slots'])):
        raise ValueError('Dem AMS sind keine eindeutigen Sensoren zugeordnet.')


def managed_ams(db):
    row = db.execute("SELECT data FROM events WHERE kind='ams_topology' ORDER BY id DESC LIMIT 1").fetchone()
    if row is None:
        return {}
    units = {int(index): record for index, record in json.loads(row['data']).items()}
    for index, record in units.items():
        if record is None:
            raise ValueError('Incomplete persisted AMS topology')
        validate_ams_record(index, record)
    return units


def combined_slots(base, units):
    active = set(base).union(slot for unit in units.values() for slot in unit['slots'])
    return tuple(slot for slot in SUPPORTED_SLOTS if slot in active)


def validate_deactivation(db, active):
    """Keep all ledger rows; never hide occupied or unresolved physical slots."""
    disabled = set(SUPPORTED_SLOTS) - set(active)
    if not disabled:return
    if any(row['id'] in disabled for row in db.execute('SELECT id FROM slots WHERE spool_uuid IS NOT NULL')):
        raise ValueError('Unassign occupied slots before disabling them')
    if any(a.get('slot') in disabled for row in db.execute('SELECT allocations FROM jobs WHERE settlement IS NULL')
           for a in json.loads(row['allocations'])):
        raise ValueError('Settle reserved slot jobs before disabling them')
    tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
    if 'stockless_print_attempts' in tables:
        pending = db.execute('SELECT bindings FROM stockless_print_attempts JOIN jobs ON jobs.uuid=job_uuid '
                             'WHERE jobs.settlement IS NULL')
        if any(binding['slot'] in disabled for row in pending for binding in json.loads(row['bindings'])['rows']):
            raise ValueError('Resolve open print attempts before disabling their slots')
    if 'printer_assignments' in tables:
        for row in db.execute('SELECT operation FROM printer_assignments'):
            operation = json.loads(row['operation'])
            if operation.get('slot') in disabled and operation.get('status') == 'pending':
                raise ValueError('Resolve pending printer assignments before disabling their slots')
    if 'printer_metadata_sync' in tables:
        for row in db.execute('SELECT slot,operation FROM printer_metadata_sync'):
            if row['slot'] in disabled and json.loads(row['operation']).get('status') in ('pending', 'uncertain'):
                raise ValueError('Resolve uncertain printer metadata before disabling its slot')
