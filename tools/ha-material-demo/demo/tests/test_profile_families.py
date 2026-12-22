"""Exercise the relational store through the same actions used by the desktop and HA UI."""
import hashlib
import json
import tempfile
import unittest
import uuid
from pathlib import Path

from custom_components.quack_materials.store import Store, Conflict
from custom_components.quack_materials.read_api import sync, profile_content
from custom_components.quack_materials.recovery import export_recovery, restore_recovery
from custom_components.quack_materials.profile_families import downgrade


def recipe(k):
    value = dict(schema_version=1, name='SUNLU PLA Basic', material_type='PLA',
                 settings=dict(filament_type='PLA', pressure_advance=k),
                 dependencies=dict(inherits='', vendor='', filament_id=''))
    value['sha256'] = hashlib.sha256(json.dumps(value, sort_keys=True, separators=(',', ':')).encode()).hexdigest()
    return value


class Families(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / 'test.db'
        self.store = Store(self.path)
        self.a, self.petg, self.b = self.store.snapshot()['spools']
        self.ids = [self.a['uuid'], self.b['uuid']]
        self.review = dict(uuid=self.a['profile_family_uuid'], members=self.ids)

    def request(self, roll, **fields):
        return dict(uuid=roll['uuid'], revision=self.store.snapshot()['revision'],
                    request_key=str(uuid.uuid4()), **fields)

    def move(self, roll, target):
        return self.store.dispatch('profile_variant', self.request(roll, family_target=target))

    def upload(self, roll, k, diameter='0.8', expected=None, shared=False, flow='high_flow'):
        context = dict(printer_model='P2S', nozzle_diameter=diameter, flow_type=flow)
        change = dict(spool_uuid=roll['uuid'], fields={}, expected={}, profile_context=context,
                      expected_profile_sha256=expected, material_profile=recipe(k))
        if shared:
            change['family_review'] = self.review
        return dict(revision=self.store.snapshot()['revision'], request_key=str(uuid.uuid4()),
                    changes=[change], concurrency='fields', confirmed=True, response='ack')

    def save(self, *args, **kwargs):
        return self.store.dispatch('native_apply', self.upload(*args, **kwargs))

    def test_share_and_sync(self):
        self.save(self.a, '0.02')
        self.save(self.b, '0.02')
        self.save(self.a, '0.03', '0.4')
        self.save(self.a, '0.05', flow='standard')
        with self.store.connection() as db:
            self.assertEqual(db.execute('SELECT COUNT(*) FROM profile_contents').fetchone()[0], 3)
        self.move(self.b, self.review['uuid'])
        old = sync(self.store, {})
        cursor = dict(generation=old['generation'], revision=old['revision'])
        self.assertTrue(sync(self.store, cursor)['unchanged'])
        digest = recipe('0.02')['sha256']
        with self.assertRaises(Conflict):
            self.save(self.a, '0.07', expected=digest)
        stale = self.upload(self.a, '0.08', expected=digest, shared=True)
        request = self.upload(self.a, '0.04', expected=digest, shared=True)
        result = self.store.dispatch('native_apply', request)
        self.assertEqual(self.store.dispatch('native_apply', request), result)
        with self.assertRaises(Conflict):
            self.store.dispatch('native_apply', stale)
        changed = sync(self.store, cursor)['snapshot']
        for roll in changed['spools'][::2]:
            variants = roll['material_profile_variants']
            self.assertNotIn('P2S|0.6|high_flow', variants)
            for key, k in [('0.4|high_flow','0.03'), ('0.8|high_flow','0.04'), ('0.8|standard','0.05')]:
                self.assertEqual(variants['P2S|' + key]['sha256'], recipe(k)['sha256'])
        self.assertEqual(profile_content(self.store, dict(sha256=digest)), recipe('0.02'))
        self.move(self.b, None)
        self.save(self.b, '0.06', expected=recipe('0.04')['sha256'])
        self.assertEqual(self.store.snapshot()['spools'][0]['material_profile_variants']['P2S|0.8|high_flow'], recipe('0.04'))

    def test_noop_and_unknown_fields(self):
        value = recipe('0.02')
        value['settings'].update(enable_pressure_advance='0', future_parameter='1.0,2.50,nil')
        del value['sha256']
        value['sha256'] = hashlib.sha256(json.dumps(value, sort_keys=True, separators=(',', ':')).encode()).hexdigest()
        req = self.upload(self.a, '0.02')
        req['changes'][0]['material_profile'] = value
        first = self.store.dispatch('native_apply', req)
        repeat = self.upload(self.a, '0.02', expected=value['sha256'])
        repeat['changes'][0]['material_profile'] = value
        second = self.store.dispatch('native_apply', repeat)
        self.assertEqual(first['revision'], second['revision'])
        with self.assertRaises(Conflict):
            self.save(self.a, '0.04', expected=value['sha256'])
        self.assertEqual(profile_content(self.store, dict(sha256=value['sha256'])), value)

    def test_reviewed_group_cannot_copy_another_context(self):
        self.save(self.a, '0.02')
        self.save(self.b, '0.03', diameter='0.2', flow='standard')
        variants = {'P2S|0.8|high_flow': recipe('0.02')['sha256'],
                    'P2S|0.2|standard': recipe('0.03')['sha256']}
        plan = dict(members=self.ids, variants=variants)
        request = self.request(self.a, family_plan=plan)
        variants['P2S|0.8|standard'] = recipe('0.02')['sha256']
        with self.assertRaises(Conflict):
            self.store.dispatch('profile_variant', request)
        del variants['P2S|0.8|standard']
        result = self.store.dispatch('profile_variant', request)
        self.assertEqual(self.store.dispatch('profile_variant', request), result)
        rows = self.store.snapshot()['spools']
        self.assertEqual(rows[0]['material_profile_variants'], rows[2]['material_profile_variants'])
        self.assertEqual(set(rows[0]['material_profile_variants']), set(variants))
        repeated = self.store.dispatch('profile_variant', self.request(self.a, family_plan=plan))
        self.assertEqual(result['revision'], repeated['revision'])

    def test_manager_edit_and_delete(self):
        self.move(self.b, self.review['uuid'])
        context = dict(printer_model='P2S', nozzle_diameter='0.8', flow_type='high_flow')
        request = self.request(self.a, profile_context=context, expected_profile_sha256=None,
                               material_profile=recipe('0.04'), family_review=self.review)
        self.store.dispatch('profile_variant', request)
        deletion = self.request(self.a, profile_context=context, expected_profile_sha256=recipe('0.04')['sha256'],
                                source_profile_sha256=None)
        with self.assertRaises(Conflict):
            self.store.dispatch('profile_variant', deletion)
        deletion['family_review'] = self.review
        self.store.dispatch('profile_variant', deletion)
        self.assertFalse(self.store.snapshot()['spools'][2]['material_profile_variants'])

    def test_job_and_rollback(self):
        self.save(self.a, '0.02')
        self.save(self.b, '0.07')
        self.store.assign('A1', self.a['uuid'], 0)
        self.store.start_job('Printing', [dict(slot='A1', weight_mg=500)], 'running')
        before = self.store.snapshot()
        with self.assertRaises(Conflict):
            self.move(self.petg, self.review['uuid'])
        self.move(self.b, self.review['uuid'])
        self.save(self.a, '0.04', expected=recipe('0.02')['sha256'], shared=True)
        now = self.store.snapshot()
        for key in ('slots','jobs','native_bundle'):
            self.assertEqual(before[key], now[key])
        self.assertEqual(now['spools'][0]['reserved_mg'], 500)
        restored = restore_recovery(export_recovery(self.store), self.path.with_suffix('.copy'))
        self.assertEqual(restored.snapshot()['spools'], now['spools'])
        with self.store.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            downgrade(db)
            self.assertEqual(db.execute('SELECT count(*) FROM profile_nozzle_bindings').fetchone()[0], 2)
        migrated = Store(self.path).snapshot()
        self.assertEqual(migrated['jobs'], now['jobs'])
        self.assertEqual(migrated['spools'][2]['material_profile_variants'], now['spools'][2]['material_profile_variants'])


if __name__ == '__main__':
    unittest.main()
