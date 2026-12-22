"""Roll lifecycle commands, sharing Store transactions and identity."""
import json
import re
import uuid
from datetime import datetime, timezone

from .receipt_storage import insert_receipt, read_receipt
from .receipts import matches
from .roll_metadata import save_roll
from .access import validate_roll_guard
from .rainbow import validate_preview
from .material_journal import book_balance, reserved, target


def stamp(): return datetime.now(timezone.utc).isoformat()


class Lifecycle:
    def _assert_unreserved(self, db, ident):
        from .store import Conflict
        if reserved(db, ident):
            raise Conflict('Roll has an unsettled print job')

    def lifecycle(self, action, request):
        from .store import Conflict, weight
        if action == 'rainbow_preview':
            if request.keys() != {'spool_uuid', 'revision', 'request_key', 'rainbow_preview'}:
                raise ValueError('Invalid rainbow preview request fields')
            ident = request['spool_uuid']
            if not isinstance(ident, str) or str(uuid.UUID(ident)) != ident.lower():
                raise ValueError('Invalid roll UUID')
        has_preview = action in ('create', 'edit', 'rainbow_preview') and 'rainbow_preview' in request
        if has_preview:
            validate_roll_guard(request)
            preview = validate_preview(request['rainbow_preview'])
        with self.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            key=request.get('request_key')
            fingerprint=json.dumps(dict(action=action,data=request),sort_keys=True)
            if key:
                prior=read_receipt(db, key)
                if prior:
                    if not matches(prior['payload'], fingerprint): raise Conflict('Request key reused with different data')
                    return prior['result']
            has_stock_revision = action == 'weigh' and 'stock_revision' in request
            has_expected_fields = action == 'edit' and 'expected' in request and not has_preview
            if not (has_stock_revision or has_expected_fields) and 'revision' in request and request['revision']!=self._revision(db):
                raise Conflict('HA changed; reload before saving')
            if action == 'rainbow_preview':
                row = db.execute('SELECT data FROM spool_state WHERE uuid=?', (ident,)).fetchone()
                if row is None:
                    raise ValueError('Unknown roll UUID')
                metadata = json.loads(row['data'])
                metadata['rainbow_preview'] = preview
                save_roll(db, ident, metadata)
                self.event(db, action, dict(spool_uuid=ident, rainbow_preview=preview))
                result = dict(uuid=ident, revision=self._revision(db), rainbow_preview=preview)
                insert_receipt(db, key, fingerprint, result)
                return result
            if action=='create':
                ident=str(uuid.uuid4())  # Client never supplies a manually entered UUID.
                data=dict(request); data.pop('request_key',None); data.pop('uuid',None); data.pop('revision',None)
                if has_preview:
                    data['rainbow_preview'] = preview
                for field in ('product','manufacturer','material_type'):
                    if not isinstance(data.get(field),str) or not data[field].strip() or len(data[field])>256:
                        raise ValueError('Provide '+field)
                preset=data.get('material_preset','')
                if not isinstance(preset,str) or len(preset)>256:raise ValueError('Invalid material_preset')
                data.update(material_preset=preset.strip(),profile_unresolved=not bool(preset.strip()))
                if self.settings.get('mode') not in ('pilot','release') and data['material_type'] not in ('PLA','PETG'): raise ValueError('Demo supports PLA/PETG')
                if not re.fullmatch(r'#[0-9a-fA-F]{6}',data.get('color','')): raise ValueError('Use #RRGGBB color')
                amount=weight(data.pop('remaining_mg'))
                data['nominal_mg']=weight(data.get('nominal_mg',1000000))
                data['material_price_per_kg_micros']=weight(data.get('material_price_per_kg_micros',20000000))
                if not data['nominal_mg'] or amount>data['nominal_mg']: raise ValueError('Fill must fit nominal capacity')
                if not 0.1<=float(data.get('diameter_mm',1.75))<=10 or not 0.1<=float(data.get('density_g_cm3',1.26))<=10:
                    raise ValueError('Invalid diameter or density')
                data.update(uuid=ident,demo=self.settings.get('mode') not in ('pilot','release'),bambu_material='Bambu '+data['material_type'] if data['material_type'] in ('PLA','PETG') else None,
                    status='active' if amount else 'empty',weight_quality='estimated',preset_revision='installed-local',created_at=stamp())
                save_roll(db, ident, data, amount=amount)
                target(db, ident, amount, 'opening', 'estimated')
            else:
                ident=request['spool_uuid']; row=db.execute('SELECT * FROM spool_state WHERE uuid=?',(ident,)).fetchone()
                if not row: raise ValueError('Unknown roll UUID')
                if action == 'archive' or action == 'edit' and (
                        set(request) & {'material_type', 'material_preset', 'color', 'diameter_mm', 'density_g_cm3', 'rainbow_preview'}):
                    self._assert_unreserved(db,ident)
                data=json.loads(row['data']); amount=row['remaining_mg']
                if has_expected_fields:
                    expected = request['expected']
                    fields = set(request) - {'spool_uuid', 'revision', 'request_key', 'expected'}
                    if not isinstance(expected, dict) or expected.keys() != fields:
                        raise ValueError('Provide the previous value for each edited field')
                    if any(data.get(field) != previous for field, previous in expected.items()):
                        raise Conflict('Selected roll fields changed; compare the latest values')
                if action=='archive': data['status']='archived'
                elif action=='restore': data['status']='active' if amount else 'empty'
                elif action=='weigh':
                    _, current = book_balance(db, ident)
                    if has_stock_revision and (type(request['stock_revision']) is not int or request['stock_revision'] != current):
                        raise Conflict('Roll stock changed after weighing; compare the latest amount')
                    amount=weight(request['remaining_mg'])
                    if amount>data.get('nominal_mg',1000000): raise ValueError('Measured fill exceeds nominal capacity')
                    if data.get('status')=='archived': raise Conflict('Restore archived roll before weighing')
                    data.update(status='active' if amount else 'empty',weight_quality='measured')
                    target(db, ident, amount, 'inventory', 'measured', key='inventory:' + key if key else None)
                elif action=='edit':
                    if has_preview:
                        data['rainbow_preview'] = preview
                    for field in ('product','manufacturer','material_preset'):
                        if field in request:
                            if not isinstance(request[field],str) or (field!='material_preset' and not request[field].strip()) or len(request[field])>256: raise ValueError('Invalid '+field)
                            data[field]=request[field].strip()
                    if 'color' in request:
                        if not re.fullmatch(r'#[0-9a-fA-F]{6}',request['color']):raise ValueError('Invalid color')
                        data['color']=request['color']
                    for field in ('density_g_cm3','diameter_mm'):
                        if field in request:
                            value=float(request[field])
                            if not 0.1<=value<=10:raise ValueError('Invalid '+field)
                            data[field]=value
                    for field in ('material_price_per_kg_micros','nominal_mg'):
                        if field in request:
                            value=weight(request[field])
                            if field=='nominal_mg' and (value<amount or not value):raise ValueError('Nominal fill below remaining stock')
                            data[field]=value
                    if 'material_type' in request:
                        value=request['material_type']
                        if not isinstance(value,str) or not value.strip() or len(value)>40:raise ValueError('Invalid material type')
                        data['material_type']=value.strip()
                        data['bambu_material']='Bambu '+value if value in ('PLA','PETG') else None
                    data['profile_unresolved']=not bool(data.get('material_preset'))
                else: raise ValueError('Unknown lifecycle action')
                save_roll(db, ident, data)
                if action == 'archive':
                    db.execute('UPDATE slots SET spool_uuid=NULL,revision=revision+1 WHERE spool_uuid=?',(ident,))
            event=dict(spool_uuid=ident,remaining_mg=amount)
            if action in ('create','weigh'):
                event.update(delta_mg=amount-(row['remaining_mg'] if action=='weigh' else 0),quality='measured' if action=='weigh' else 'estimated')
            self.event(db,action,event)
            result=dict(uuid=ident,qr_payload='quackslicer://spool/'+ident,status=data['status'])
            if key: insert_receipt(db, key, fingerprint, result)
            return result
