"""Confirmed, selective schema-8 roll commands; never replace a client graph."""
import hashlib
import json
import math
import re
import uuid

from .receipt_storage import insert_receipt, read_receipt
from .roll_metadata import save_roll
from .native_graph import save_graph
from .native_bridge import TABLES, stamp, uid
from .material_journal import target
from .receipts import canonical_request, digest, matches
from .profiles import apply_profile_change


FIELDS = frozenset(('name', 'manufacturer', 'material_type', 'filament_preset_id',
    'color_hex', 'nominal_capacity_mg', 'diameter_mm', 'density_g_cm3', 'warning_mode',
    'warning_value', 'material_price_per_kg_micros', 'price_currency', 'status'))
CANONICAL = dict(name='product', filament_preset_id='material_preset',
                 color_hex='color', nominal_capacity_mg='nominal_mg')
CHANGE_KEYS = frozenset(('spool_uuid', 'fields', 'expected', 'create', 'remaining_mg',
                         'expected_remaining_mg', 'quality', 'material_profile', 'expected_profile_sha256', 'profile_context', 'family_review'))


def validate_fields(fields):
    """Validate selected values only; untouched legacy metadata stays intact."""
    from .store import weight
    if not isinstance(fields, dict) or set(fields) - FIELDS:
        raise ValueError('Unknown native spool field')
    for key, value in fields.items():
        if key in ('nominal_capacity_mg', 'material_price_per_kg_micros', 'warning_value'):
            weight(value)
            if key == 'nominal_capacity_mg' and not value:
                raise ValueError('Nominal capacity must be positive')
        elif key in ('diameter_mm', 'density_g_cm3'):
            if type(value) not in (int, float) or not math.isfinite(value):
                raise ValueError('Invalid ' + key)
            if value <= 0:
                raise ValueError('Invalid ' + key)
        elif key == 'status':
            if value not in ('active', 'empty', 'archived'): raise ValueError('Invalid status')
        elif key == 'warning_mode':
            if value not in ('none', 'grams', 'percent'): raise ValueError('Invalid warning mode')
        elif key == 'color_hex':
            if not isinstance(value, str) or not re.fullmatch(r'#[0-9a-fA-F]{6}', value):
                raise ValueError('Use #RRGGBB color')
        elif key == 'price_currency':
            if not isinstance(value, str) or not re.fullmatch(r'[A-Z]{3}', value):
                raise ValueError('Use a three-letter currency')
        elif not isinstance(value, str) or len(value) > (40 if key == 'material_type' else 256):
            raise ValueError('Invalid ' + key)
        elif key not in ('filament_preset_id', 'manufacturer') and not value.strip():
            raise ValueError('Provide ' + key)


class ExplicitSync:
    def apply_native(self, request):
        """Apply selected fields and receipt in one locked database transaction."""
        from .store import Conflict, weight
        if set(request) - {'revision', 'request_key', 'confirmed', 'changes', 'concurrency', 'response'}:
            raise ValueError('Unknown native apply request field')
        response = request.get('response', 'snapshot')
        if response not in ('snapshot', 'ack'):raise ValueError('Invalid native response format')
        concurrency = request.get('concurrency', 'revision')
        if concurrency not in ('revision', 'fields'):
            raise ValueError('Invalid concurrency mode')
        key = request.get('request_key')
        changes = request.get('changes')
        if request.get('confirmed') is not True:
            raise ValueError('Explicit confirmation is required')
        if not isinstance(key, str) or not key.strip() or len(key) > 128:
            raise ValueError('A unique request key is required')
        if type(request.get('revision')) is not int or request['revision'] < 0:
            raise ValueError('A nonnegative revision is required')
        if not isinstance(changes, list) or not 1 <= len(changes) <= 100:
            raise ValueError('Select between one and 100 rolls')
        try:
            fingerprint = canonical_request('native_apply', request)
        except (TypeError, ValueError) as error:
            raise ValueError('Invalid JSON request') from error
        if len(fingerprint.encode()) > 2000000:
            raise ValueError('Selected changes exceed size limit')
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            prior = read_receipt(db, key)
            if prior:
                if not matches(prior['payload'], fingerprint): raise Conflict('Request key reused with different data')
                result = prior['result']
                if response == 'ack':
                    return dict(accepted=True, request_key=key, revision=self._revision(db),
                                accepted_revision=result.get('accepted_revision', result.get('revision')))
                return self.snapshot(db) if result.get('receipt_kind') == 'native_apply_v1' else result
            revision = self._revision(db)
            if request['revision'] > revision or (concurrency == 'revision' and request['revision'] != revision):
                raise Conflict('HA changed; refresh the comparison before confirming')
            # Start from authoritative HA rows, including independent observer history.
            if not db.execute("SELECT 1 FROM native_schema").fetchone():
                empty = dict(schema_version=8, tables={table: [] for table in TABLES})
                save_graph(db, empty)
            snapshot = self.snapshot(db)
            bundle = snapshot['native_bundle']
            tables = bundle['tables']
            byid = {row['id']: row for row in tables['spools']}
            seen = set()
            reviewed = set()
            changed_ids = set()
            graph_changed = False
            for change in changes:
                if not isinstance(change, dict) or set(change) - CHANGE_KEYS:
                    raise ValueError('Unknown selected change field')
                ident = change.get('spool_uuid')
                if not isinstance(ident, str): raise ValueError('A spool UUID is required')
                try:
                    parsed = uuid.UUID(ident)
                except (ValueError, AttributeError) as error:
                    raise ValueError('Invalid spool UUID') from error
                if str(parsed) != ident: raise ValueError('Use a canonical spool UUID')
                if ident in seen: raise ValueError('Duplicate selected spool UUID')
                seen.add(ident)
                if 'family_review' in change:
                    from .profile_families import check_review
                    if 'profile_context' not in change or ident not in byid or request['revision'] != revision:
                        raise Conflict('Refresh the shared profile review')
                    family_id = check_review(db, ident, change['family_review'])
                    if family_id in reviewed:
                        raise Conflict('Select one upload per shared family')
                    reviewed.add(family_id)
                fields, expected = change.get('fields'), change.get('expected')
                validate_fields(fields)
                if not isinstance(expected, dict) or set(expected) - FIELDS:
                    raise ValueError('Expected native fields are required')
                create = change.get('create', False)
                if type(create) is not bool: raise ValueError('Create must be boolean')
                stock_selected = 'remaining_mg' in change
                variant_selected = 'profile_context' in change
                if not fields and not stock_selected and not variant_selected: raise ValueError('No fields or stock selected')
                if stock_selected:
                    amount = weight(change['remaining_mg'])
                    if change.get('quality') not in ('measured', 'estimated'):
                        raise ValueError('Stock requires measured or estimated provenance')
                elif 'quality' in change or 'expected_remaining_mg' in change:
                    raise ValueError('Stock provenance requires an explicit stock change')
                row = db.execute('SELECT * FROM spool_state WHERE uuid=?', (ident,)).fetchone()
                if create:
                    if row or ident in byid: raise Conflict('Spool UUID is already registered')
                    if expected or 'expected_remaining_mg' in change:
                        raise ValueError('A new roll has no previous baseline')
                    required = {'name', 'manufacturer', 'material_type', 'color_hex'}
                    if not required <= set(fields): raise ValueError('New roll metadata is incomplete')
                    native = dict(id=ident, filament_preset_id='', nominal_capacity_mg=1000000,
                        diameter_mm=1.75, density_g_cm3=1.26, warning_mode='none', warning_value=0,
                        material_price_per_kg_micros=20000000, price_currency='EUR',
                        status='active' if stock_selected and amount else 'empty', created_at=stamp())
                    metadata = dict(uuid=ident, created_at=native['created_at'],
                        demo=self.settings.get('mode') not in ('pilot','release'), preset_revision='installed-local',
                        weight_quality=change.get('quality', 'estimated'))
                    old_amount = 0
                    amount = amount if stock_selected else 0
                else:
                    if not row or ident not in byid: raise Conflict('Unknown roll UUID; confirm creation explicitly')
                    if set(expected) != set(fields): raise ValueError('Every selected field needs its expected value')
                    native = byid[ident]
                    for name, value in expected.items():
                        if native.get(name) != value or isinstance(value, bool) != isinstance(native.get(name), bool):
                            raise Conflict('Selected roll field changed; refresh the comparison')
                    metadata = json.loads(row['data'])
                    old_amount = row['remaining_mg']
                    if stock_selected:
                        if 'expected_remaining_mg' not in change: raise ValueError('Expected stock is required')
                        if weight(change['expected_remaining_mg']) != old_amount:
                            raise Conflict('Stock changed; refresh the comparison')
                        self._assert_unreserved(db, ident)
                        if native['status'] == 'archived': raise Conflict('Restore archived roll before changing stock')
                    else:
                        amount = old_amount
                    if 'status' in fields and fields['status'] != native['status']:
                        self._assert_unreserved(db, ident)
                # Variant association belongs to the context envelope, not the legacy preset field.
                selected_fields = {name: value for name, value in fields.items()
                                   if not (variant_selected and name == 'filament_preset_id')}
                native.update(selected_fields)
                if stock_selected and 'status' not in fields:
                    native['status'] = 'active' if amount else 'empty'
                lifecycle_changed = create or stock_selected or bool({'status', 'nominal_capacity_mg'} & set(fields))
                if lifecycle_changed and amount > native['nominal_capacity_mg']:
                    raise ValueError('Fill must fit nominal capacity')
                if lifecycle_changed and (native['status'] == 'empty' and amount or native['status'] == 'active' and not amount):
                    raise ValueError('Status contradicts remaining stock')
                # Native percent thresholds use basis points: 2000 means 20%.
                if native.get('warning_mode') == 'percent' and native.get('warning_value', 0) > 10000:
                    raise ValueError('Percent warning must be between zero and 10000 basis points')
                if create or selected_fields or stock_selected: native['updated_at'] = stamp()
                # Only selected canonical fields are written for existing records.
                selected = native if create else selected_fields
                for name, value in selected.items():
                    if name in FIELDS: metadata[CANONICAL.get(name, name)] = value
                if stock_selected:
                    metadata.update(status=native['status'], weight_quality=change['quality'])
                if create or 'material_type' in fields:
                    material = native['material_type']
                    metadata['bambu_material'] = 'Bambu ' + material if material in ('PLA', 'PETG') else None
                if create or 'filament_preset_id' in selected_fields:
                    metadata['profile_unresolved'] = not bool(native['filament_preset_id'].strip())
                # An exact variant update must not rewrite stock, job rows or the roll master.
                if variant_selected and not (create or selected_fields or stock_selected):
                    if apply_profile_change(db, ident, change, native):
                        changed_ids.add(ident)
                    continue
                graph_changed = True
                changed_ids.add(ident)
                save_roll(db, ident, metadata, amount=amount)
                if create or row['remaining_mg'] != amount:
                    target(db, ident, amount, 'opening' if create else 'inventory', 'estimated')
                apply_profile_change(db, ident, change, native)
                if create:
                    tables['spools'].append(native)
                    tables['spool_identifiers'].append(dict(kind='quack_ndef_uuid', value=ident,
                        spool_id=ident, created_at=native['created_at']))
                elif selected_fields or stock_selected:
                    if native['status'] in ('archived', 'empty'):
                        db.execute('UPDATE slots SET spool_uuid=NULL,revision=revision+1 WHERE spool_uuid=?', (ident,))
                    else:
                        db.execute('UPDATE slots SET revision=revision+1 WHERE spool_uuid=?', (ident,))
                if stock_selected:
                    operation = 'ha-explicit:' + hashlib.sha256(key.encode()).hexdigest() + ':' + ident
                    tables['stock_events'].append(dict(id=uid(operation), spool_id=ident, job_id=None,
                        allocation_id=None, event_type='initial' if create else 'adjustment',
                        delta_mg=amount-old_amount, balance_after_mg=amount, operation_key=operation,
                        note='HA ' + change['quality'] + ' explicit stock ' + ('creation' if create else 'correction'),
                        created_at=stamp()))
            if graph_changed:
                save_graph(db, bundle)
            if changed_ids:
                self.event(db, 'native_apply', dict(request_key=key, spool_uuids=sorted(changed_ids)))
            revision = self._revision(db)
            receipt = dict(receipt_kind='native_apply_v1', accepted_revision=revision)
            insert_receipt(db, key, digest(fingerprint), receipt)
            if response == 'ack':
                return dict(accepted=True, request_key=key, accepted_revision=revision, revision=revision)
            return self.snapshot(db)
