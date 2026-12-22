import json
import tempfile
import unittest
from pathlib import Path
from uuid import uuid4

from custom_components.quack_materials.filament_check import FilamentChecks, live_roll, test_roll
from custom_components.quack_materials.store import Store


class FilamentCheckTests(unittest.TestCase):
    def setUp(self):
        self.now = 0
        self.checks = FilamentChecks(clock=lambda: self.now)
        self.roll = dict(uuid=str(uuid4()), product='PLA Basic', color='#FFFFFF')
        self.other = dict(uuid=str(uuid4()), product='PLA Black', color='#000000')
        self.job = str(uuid4())

    def test_scan_is_optional_and_wrong_roll_can_be_retried(self):
        check, created = self.checks.begin(self.roll, slot='A1')
        self.assertTrue(created)
        self.assertEqual(self.checks.view(check['id'])['status'], 'waiting')
        self.assertIsNone(self.checks.armed('phone-owner'))
        self.checks.arm(check['id'], 'phone-owner')
        self.assertEqual(self.checks.armed('phone-owner'), check['id'])
        result, new_match = self.checks.scan(check['id'], self.other)
        self.assertEqual(result['status'], 'wrong')
        self.assertFalse(new_match)
        self.assertEqual(self.checks.armed('phone-owner'), check['id'])
        result, new_match = self.checks.scan(check['id'], self.roll)
        self.assertEqual(result['status'], 'match')
        self.assertTrue(new_match)
        self.assertIsNone(self.checks.armed('phone-owner'))
        result, new_match = self.checks.scan(check['id'], self.other)
        self.assertEqual(result['status'], 'match')
        self.assertFalse(new_match)

    def test_repeated_pause_and_simulation_do_not_replace_live_step(self):
        first, _ = self.checks.begin(self.roll, slot='EXT', job=self.job, layer=2, step='2:35')
        again, created = self.checks.begin(self.roll, slot='EXT', job=self.job, layer=2, step='2:35')
        self.assertFalse(created)
        self.assertEqual(again['id'], first['id'])
        dummy, _ = self.checks.begin(self.roll, slot='A1')
        self.assertTrue(dummy['test'])
        self.assertEqual(self.checks.view(first['id'])['status'], 'waiting')
        second, _ = self.checks.begin(self.other, slot='EXT', job=self.job, layer=2, step='2:37')
        self.assertEqual(self.checks.view(first['id'])['status'], 'expired')
        self.assertEqual(self.checks.view(second['id'])['status'], 'waiting')
        self.checks.end_live()
        self.assertEqual(self.checks.view(second['id'])['status'], 'expired')
        self.assertEqual(self.checks.view(dummy['id'])['status'], 'waiting')

    def test_expiry_stops_optional_scan(self):
        check, _ = self.checks.begin(self.roll, slot='A1')
        self.checks.arm(check['id'], 'phone-owner')
        self.now = 901
        self.assertIsNone(self.checks.armed('phone-owner'))
        self.assertEqual(self.checks.view(check['id'])['status'], 'expired')

    def test_lookups_use_real_slots_and_only_active_manual_bindings(self):
        with tempfile.TemporaryDirectory() as folder:
            store = Store(Path(folder) / 'inventory.sqlite3', seed_demo=False,
                          settings={'provider_printer_id': 'paired-device'})
            store.snapshot()
            with store.connection() as db:
                from custom_components.quack_materials.roll_metadata import save_roll
                from custom_components.quack_materials.dispatch_storage import insert_dispatch
                save_roll(db, self.roll['uuid'], self.roll, amount=1000)
                db.execute('UPDATE slots SET spool_uuid=? WHERE id=?', (self.roll['uuid'], 'A1'))
                db.execute('INSERT INTO jobs (uuid,name,state,created_at,updated_at,request_key) VALUES (?,?,?,?,?,?)',
                           (self.job, 'Print', 'printing', '2026-12-03', '2026-12-03', uuid4().hex))
                bindings = [{'slot':'EXT', 'spool_uuid':self.roll['uuid'], 'manual_external':True}]
                insert_dispatch(db, self.job, 'paired-device', 'observing', 'Print', bindings, '2026-12-03')
            self.assertEqual(test_roll(store, 'A1')['uuid'], self.roll['uuid'])
            self.assertIsNone(test_roll(store, 'A2'))
            self.assertEqual(live_roll(store, self.job, self.roll['uuid'])['uuid'], self.roll['uuid'])
            self.assertIsNone(live_roll(store, self.job, self.other['uuid']))
            with store.connection() as db:
                db.execute("UPDATE provider_dispatch SET status='terminal'")
            self.assertIsNone(live_roll(store, self.job, self.roll['uuid']))
