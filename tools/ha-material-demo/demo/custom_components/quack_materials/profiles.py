"""Versioned material profile content, independent of the schema-8 inventory."""
import hashlib
import json
import re

from .receipt_storage import insert_receipt, read_receipt
from .profile_families import PROJECTION, assign, check_review
from .profile_storage import bind_profile, binding_digest, CONTEXT_COLUMNS, save_content, stored_content


MAX_PROFILE_BYTES = 262144
PROFILE_KEYS = {'schema_version', 'name', 'material_type', 'settings', 'dependencies', 'sha256'}
DEPENDENCY_KEYS = {'inherits', 'filament_id', 'vendor'}


def material_family(value):
    """ASA+ is a physical product in the ASA slicer family."""
    return 'ASA' if value == 'ASA+' else value


def profile_context_key(context):
    if not isinstance(context, dict) or set(context) != {'printer_model', 'nozzle_diameter', 'flow_type'}:
        raise ValueError('Invalid profile context')
    model, diameter, flow = (context[key] for key in ('printer_model', 'nozzle_diameter', 'flow_type'))
    _text(model, 128)
    if '|' in model:
        raise ValueError('Invalid printer model delimiter')
    if (not isinstance(diameter, str) or len(diameter) > 32 or
            not re.fullmatch(r'(?:0|[1-9][0-9]*)(?:\.[0-9]*[1-9])?', diameter) or diameter == '0'):
        raise ValueError('Use a canonical positive nozzle diameter string')
    if flow not in ('standard', 'high_flow'):
        raise ValueError('Invalid profile flow type')
    return '|'.join((model, diameter, flow))


def validate_context_key(key):
    if not isinstance(key, str) or len(key.split('|')) != 3:
        raise ValueError('Invalid profile context key')
    return profile_context_key(dict(zip(('printer_model', 'nozzle_diameter', 'flow_type'), key.split('|'))))


def _text(value, maximum, allow_empty=False):
    if (not isinstance(value, str) or '\0' in value or len(value.encode('utf-8')) > maximum
            or not allow_empty and not value.strip()):
        raise ValueError('Invalid material profile text')


def _sha(value):
    if not isinstance(value, str) or not re.fullmatch(r'[0-9a-f]{64}', value):
        raise ValueError('A material profile SHA-256 is required')


def _canonical(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=False, allow_nan=False)


def validate_profile(value):
    if not isinstance(value, dict) or set(value) != PROFILE_KEYS:
        raise ValueError('Unsupported material profile envelope')
    if type(value['schema_version']) is not int or value['schema_version'] != 1:
        raise ValueError('Unsupported material profile schema')
    _text(value['name'], 256)
    _text(value['material_type'], 40)
    _sha(value['sha256'])
    settings = value['settings']
    if not isinstance(settings, dict) or not 1 <= len(settings) <= 2000:
        raise ValueError('Invalid material settings')
    for key, setting in settings.items():
        if not isinstance(key, str) or not re.fullmatch(r'[a-zA-Z][a-zA-Z0-9_]{0,127}', key):
            raise ValueError('Invalid material setting key')
        if key in ('inherits', 'filament_settings_id'):
            raise ValueError('Profile identity belongs outside flattened settings')
        _text(setting, 65536, True)
    if settings.get('filament_type') not in (value['material_type'], json.dumps(value['material_type'], ensure_ascii=False)):
        raise ValueError('Profile material type contradicts its settings')
    dependencies = value['dependencies']
    if not isinstance(dependencies, dict) or set(dependencies) != DEPENDENCY_KEYS:
        raise ValueError('Invalid material profile dependency metadata')
    for dependency in dependencies.values():
        _text(dependency, 256, True)
    if len(_canonical(value).encode()) > MAX_PROFILE_BYTES:
        raise ValueError('Material profile exceeds 256 KiB')
    content = {key: item for key, item in value.items() if key != 'sha256'}
    if hashlib.sha256(_canonical(content).encode()).hexdigest() != value['sha256']:
        raise ValueError('Material profile content does not match its SHA-256')
    return value


def published_profiles(db):
    """All current associations/variants, including summaries filtered off rolls."""
    return [profile_summary(stored_content(db, row[0])) for row in db.execute(
        'SELECT sha256 FROM profile_roll_bindings UNION SELECT sha256 FROM profile_variants ORDER BY sha256')]


def read_profile_content(db, sha256):
    from .store import Conflict
    _sha(sha256)
    value = stored_content(db, sha256)
    if value is None:
        raise Conflict('HA immutable material profile is unavailable')
    return validate_profile(value)


def apply_profile_change(db, ident, change, native):
    """Join the caller's roll/receipt transaction; never commit independently."""
    from .store import Conflict
    context = profile_context_key(change['profile_context']) if 'profile_context' in change else None
    if 'material_profile' not in change:
        if 'expected_profile_sha256' in change or context is not None:
            raise ValueError('A profile baseline requires a selected profile upload')
        detach_incompatible_profile(db, ident, native)
        return
    profile = validate_profile(change['material_profile'])
    selected_name = change.get('fields', {}).get('filament_preset_id')
    if ((context is None and (selected_name != profile['name'] or native.get('filament_preset_id') != profile['name'])) or
            (context is not None and selected_name is not None and selected_name != profile['name']) or
            material_family(native.get('material_type')) != material_family(profile['material_type'])):
        raise ValueError('Select the matching material profile association for this roll')
    if 'expected_profile_sha256' not in change:
        raise ValueError('The previous HA profile digest is required')
    expected = change['expected_profile_sha256']
    if expected is not None:
        _sha(expected)
    if binding_digest(db, ident, context) != expected:
        raise Conflict('HA material profile changed; refresh before synchronizing')
    if context is not None:
        key = check_review(db, ident, change.get('family_review'))
        if expected == profile['sha256']:
            return False
        if expected and stored_content(db, expected)['settings'].keys() - profile['settings'].keys():
            raise Conflict('The replacement drops stored profile fields. Refresh with a compatible slicer.')
    save_content(db, profile)
    if context is None:
        bind_profile(db, ident, context, profile['sha256'])
    else:
        db.execute('INSERT INTO profile_variants VALUES (?,?,?,?,?) ON CONFLICT('
                   'family_uuid,printer_model,nozzle_diameter,flow_type) DO UPDATE SET sha256=excluded.sha256',
                   (key, *context.split('|'), profile['sha256']))
    return True


def manage_profile_variant(store, request):
    """Apply one reviewed variant without touching roll metadata or stock."""
    from uuid import UUID

    from .access import validate_roll_guard
    from .receipts import canonical_request, digest, matches
    from .store import Conflict

    shared = {'uuid', 'revision', 'request_key', 'profile_context', 'expected_profile_sha256'}
    grouping = isinstance(request, dict) and set(request) == {'uuid','revision','request_key','family_plan'}
    moving = grouping or isinstance(request, dict) and set(request) == {'uuid','revision','request_key','family_target'}
    if not moving and (not isinstance(request, dict) or set(request) - {'family_review'} not in (
        shared | {'source_profile_sha256'}, shared | {'material_profile'},
    )):
        raise ValueError('Invalid material profile variant request fields')
    validate_roll_guard(request)
    ident = request['uuid']
    if not isinstance(ident, str) or str(UUID(ident)) != ident:
        raise ValueError('Use a canonical roll UUID')
    if not moving:
        context_key = profile_context_key(request['profile_context'])
        expected = request['expected_profile_sha256']
        if expected is not None:
            _sha(expected)
        imported = 'material_profile' in request
        selected_digest = request.get('source_profile_sha256')
        deleting = not imported and selected_digest is None
        if deleting and expected is None:
            raise ValueError('Deleting requires the existing variant digest')
        if imported:
            content = validate_profile(request['material_profile'])
        elif not deleting:
            _sha(selected_digest)
    payload = canonical_request('profile_variant', request)
    key = request['request_key']

    with store.connection() as db:
        db.execute('BEGIN IMMEDIATE')
        prior = read_receipt(db, key)
        if prior is not None:
            if not matches(prior['payload'], payload):
                raise Conflict('Request key reused with different data')
            return prior['result']
        if request['revision'] != store._revision(db):
            raise Conflict('HA changed; reload before saving')
        row = db.execute('SELECT data FROM spool_state WHERE uuid=?', (ident,)).fetchone()
        if row is None:
            raise Conflict('Unknown roll UUID')
        roll = json.loads(row['data'])
        if roll.get('status') == 'archived':
            raise Conflict('Restore archived roll before changing saved profiles')

        if moving:
            if grouping:
                from .profile_families import merge_reviewed
                target, changed = merge_reviewed(db, ident, request['family_plan'])
            else:
                target, changed = assign(db, ident, request['family_target']), True
            if changed:
                store.event(db, 'profile_variant', dict(spool_uuid=ident, family_uuid=target,
                            members=request['family_plan']['members'] if grouping else [ident]))
            result = dict(revision=store._revision(db), uuid=ident, profile_family_uuid=target)
            insert_receipt(db, key, digest(payload), result)
            return result
        family_id = check_review(db, ident, request.get('family_review'))
        if deleting:
            if binding_digest(db, ident, context_key) != expected:
                raise Conflict('HA material profile changed; refresh before saving')
            db.execute('DELETE FROM profile_variants WHERE family_uuid=? AND '
                       'printer_model=? AND nozzle_diameter=? AND flow_type=?', (family_id, *context_key.split('|')))
            summary = None
        else:
            if not imported:
                if not any(item['sha256'] == selected_digest for item in published_profiles(db)):
                    raise Conflict('The selected profile is no longer published; refresh before saving')
                content = read_profile_content(db, selected_digest)
            changed = apply_profile_change(db, ident, {
                'profile_context': request['profile_context'], 'expected_profile_sha256': expected,
                'material_profile': content, 'family_review': request.get('family_review'),
            }, roll)
            summary = profile_summary(content)

        if deleting or changed:
            store.event(db, 'profile_variant', dict(spool_uuid=ident, context_key=context_key,
                        previous_sha256=expected, sha256=summary['sha256'] if summary is not None else None))
        result = dict(revision=store._revision(db), uuid=ident, context_key=context_key, material_profile=summary)
        insert_receipt(db, key, digest(payload), result)
        return result

def detach_incompatible_profile(db, ident, native):
    prior = binding_digest(db, ident)
    if not prior:
        return
    value = stored_content(db, prior)
    if value['name'] != native.get('filament_preset_id') or material_family(value['material_type']) != material_family(native.get('material_type')):
        db.execute('DELETE FROM profile_roll_bindings WHERE spool_uuid=?', (ident,))


def read_profile(db, ident, expected_sha256, context=None):
    from .store import Conflict
    _sha(expected_sha256)
    if context is not None: validate_context_key(context)
    sha256 = binding_digest(db, ident, context)
    if not sha256:
        raise Conflict('HA material profile is no longer available; refresh the roll')
    if sha256 != expected_sha256:
        raise Conflict('HA material profile changed; refresh before loading it')
    value = read_profile_content(db, sha256)
    spool = db.execute('SELECT data FROM spool_state WHERE uuid=?', (ident,)).fetchone()
    metadata = json.loads(spool['data']) if spool else {}
    if ((context is None and metadata.get('material_preset') != value['name']) or
            material_family(metadata.get('material_type')) != material_family(value['material_type'])):
        raise Conflict('HA roll profile association changed; refresh before loading it')
    return value


def profile_summary(value):
    if value is None:
        return None
    validate_profile(value)
    return {key: value[key] for key in ('schema_version', 'name', 'material_type', 'dependencies', 'sha256')}


def attach_profiles(db, spools):
    content = {row[0]: stored_content(db, row[0]) for row in db.execute(
        'SELECT sha256 FROM profile_roll_bindings UNION SELECT sha256 FROM profile_variants')}
    by_id = {row['spool_uuid']: content[row['sha256']]
             for row in db.execute('SELECT spool_uuid,sha256 FROM profile_roll_bindings')}
    variants = {}
    for row in db.execute(PROJECTION):
        key = '|'.join(row[column] for column in CONTEXT_COLUMNS)
        variants.setdefault(row['spool_uuid'], {})[key] = content[row['sha256']]
    families = dict(db.execute('SELECT spool_uuid,family_uuid FROM profile_members'))
    for spool in spools:
        spool['profile_family_uuid'] = families[spool['uuid']]
        value = by_id.get(spool['uuid'])
        if value is not None and (spool.get('material_preset', value['name']) != value['name'] or
                                  material_family(spool.get('material_type', value['material_type'])) != material_family(value['material_type'])):
            value = None
        spool['material_profile'] = value
        spool['material_profile_variants'] = {key: variant for key, variant in variants.get(spool['uuid'], {}).items()
            if material_family(spool.get('material_type', variant['material_type'])) == material_family(variant['material_type'])}
