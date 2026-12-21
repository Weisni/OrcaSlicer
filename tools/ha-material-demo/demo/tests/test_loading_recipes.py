"""The real HA inventory, assignment coordinator and scan broker with fake device I/O."""
import sys
import tempfile
import unittest
from datetime import datetime, timezone
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock, patch

from custom_components.quack_materials.store import Store, Conflict
from custom_components.quack_materials.slot_assignment import AssignmentCoordinator
from custom_components.quack_materials.loading_recipes import Recipes, notify, setup_recipes
from custom_components.quack_materials.nfc import AccountNfcBroker


class LoadingRecipeTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.store = Store(Path(folder.name) / 'stock.sqlite3')
        self.stock = self.store.snapshot()
        self.rolls = self.stock['spools']
        self.uid = self.rolls[0]['uuid']
        self.sent = []
        self.ready = True
        self.reply = True
        self.sensors = {s['id']:dict(empty=True, available=True) for s in self.stock['slots']}

        async def send(payload):
            self.sent.append(payload)
            if self.reply:
                self.sensors['A1'].update(type=payload['tray_type'], color=payload['tray_color'],
                    filament_id=payload['tray_info_idx'], nozzle_temp_min=payload['nozzle_temp_min'],
                    nozzle_temp_max=payload['nozzle_temp_max'])

        async def run(fn, *args):
            return fn(*args)

        self.ams = AssignmentCoordinator(self.store, {'slots':{s:'sensor.' + s.lower() for s in self.sensors}},
            send, self.sensors.get, lambda:self.ready, run, timeout=.005, interval=.001)
        self.ams.initialize()
        self.r = Recipes(self.store, self.ams, 'P2S', run)
        self.r.initialize()
        self.broker = AccountNfcBroker()
        self.broker.bind('me', 'a'*64, 'iphone')
        self.plan = dict(name='Plate', plate=1, key='a'*32, rows=[
            dict(spool_uuid=self.uid, estimated_mg=21300, indices=[0,2])])
        self.client = 'phone'
        self.publish = AsyncMock()

    async def create(self):
        rows, _ = await self.r.preview(self.plan)
        option = next(o for o in rows[0]['choices'] if o['slot']=='A1')
        self.plan['rows'][0].update(slot='A1', expected=option['expected'])
        self.ident, created = await self.r.create(self.plan, 'sync')
        self.assertTrue(created)
        self.view = await self.r.view(self.r.read(self.ident), self.client)

    async def act(self, action, **kwargs):
        data = dict(id=self.ident, action=action, revision=self.view['revision'], slot='A1',
                    spool_uuid=self.uid, slot_revision=self.view['rows'][0]['slot_revision'],
                    client_key='a'*64, placed=True, method='Manuell')
        self.view = await self.r.control(dict(data, **kwargs), 'me', self.client, self.broker, self.publish)
        return self.view['rows'][0]

    async def test_creation_never_moves_rolls_or_reserves_and_is_idempotent(self):
        await self.create()
        self.assertEqual(await self.r.create(self.plan, 'sync'), (self.ident,False))
        with self.assertRaises(Conflict):
            await self.r.create(dict(self.plan, name='Changed'), 'sync')
        after = self.store.snapshot()
        for key in ('spools','slots','jobs','revision'):
            self.assertEqual(self.stock[key], after[key])
        self.assertFalse(self.sent)

    async def test_wrong_device_wrong_tag_and_scan_only_never_commit(self):
        await self.create()
        await self.act('open')
        await self.act('arm')
        def scan(device, uid):
            return self.r.scan_event('me', device, uid, SimpleNamespace(
                time_fired=datetime.now(timezone.utc), context=SimpleNamespace(id=uid)))
        self.assertFalse(scan('other',self.uid))
        self.assertTrue(scan('iphone', self.rolls[1]['uuid']))
        self.sensors['A1']['empty'] = False
        self.assertEqual((await self.act('status'))['scan'], 'wrong')
        with self.assertRaises(Conflict):
            await self.act('confirm', method='NFC')
        self.assertTrue(scan('iphone',self.uid))
        self.assertFalse(self.sent)
        result = await self.act('confirm',method='NFC')
        self.assertTrue(result['done'])
        self.assertEqual(result['message'], 'NFC')
        self.assertEqual(len(self.sent),1)
        self.assertEqual(self.stock['spools'],self.store.snapshot()['spools'])
        await self.act('finish')
        self.assertEqual(self.view['state'],'complete')

    async def test_manual_requires_presence_idle_current_revision_and_owner(self):
        await self.create()
        await self.act('open')
        with self.assertRaises(Conflict):
            await self.act('confirm')
        self.sensors['A1']['empty'] = False
        self.ready = False
        with self.assertRaises(Conflict):
            await self.act('confirm')
        self.ready = True
        with self.assertRaises(Conflict):
            await self.act('confirm',slot_revision=10)
        self.client = 'other'
        with self.assertRaises(Conflict):
            await self.act('confirm')
        await self.act('takeover')
        await self.act('pause')
        await self.act('open')
        self.assertFalse(self.sent)
        self.assertTrue((await self.act('confirm'))['done'])
        self.sensors['A1']['empty'] = True
        self.assertFalse((await self.act('status'))['done'])

    async def test_pending_assignment_survives_restart_without_resending(self):
        await self.create()
        await self.act('open')
        self.sensors['A1']['empty'] = False
        self.reply = False
        self.assertEqual((await self.act('confirm'))['state'], 'pending')
        self.r = Recipes(self.store, self.ams, 'P2S', self.r.run)
        self.r.initialize()
        self.assertEqual((await self.act('status'))['state'],'pending')
        with self.assertRaises(Conflict):
            await self.act('confirm')
        self.assertEqual(len(self.sent),1)

    async def test_occupied_slot_requires_removal_before_insert(self):
        self.store.assign('A1',self.rolls[1]['uuid'],0)
        self.sensors['A1']['empty'] = False
        await self.create()
        self.assertEqual((await self.act('open'))['state'],'remove')
        with self.assertRaises(Conflict):
            await self.act('confirm')
        self.sensors['A1']['empty'] = True
        await self.ams.reconcile_presence()
        self.assertEqual((await self.act('status'))['state'],'load')
        self.sensors['A1']['empty'] = False
        self.assertTrue((await self.act('confirm'))['done'])

    async def test_view_checks_identity_and_sends_one_notification_per_recipe(self):
        class View:
            def json(self, data, status_code=200):
                return status_code, data

        modules = {
            'homeassistant.components.frontend': SimpleNamespace(add_extra_js_url=Mock()),
            'homeassistant.components.http': SimpleNamespace(HomeAssistantView=View),
        }
        hass = SimpleNamespace(services=SimpleNamespace(async_call=AsyncMock()), data={},
                               http=Mock(), async_add_executor_job=self.r.run)
        settings = dict(provider_printer_id='P2S', allowed_sync_users=['sync'],
                        filament_check_notify_service='notify.mobile_app_iphone')
        with patch.dict(sys.modules, modules):
            await setup_recipes(hass, settings, self.store, self.ams, self.publish)
        view = hass.http.register_view.call_args.args[0]
        self.assertTrue(view.requires_auth)

        async def post(user, action, **data):
            identity = SimpleNamespace(id=user, is_admin=user == 'admin')
            request = SimpleNamespace(content_length=512, get=lambda key:identity,
                                      json=AsyncMock(return_value=dict(data, action=action)))
            return await view.post(request)

        plan = dict(self.plan, printer='P2S')
        self.assertEqual((await post('other', 'preview', **plan))[0], 403)
        self.assertEqual((await post('sync', 'preview', **dict(plan, printer='other')))[0], 409)
        status, preview = await post('sync', 'preview', **plan)
        self.assertEqual(status, 200)
        option = preview['rows'][0]['choices'][0]
        plan['rows'][0].update(slot=option['slot'], expected=option['expected'])
        status, result = await post('sync', 'create', **plan)
        self.assertEqual(status, 200)
        self.assertEqual(result['push'], 'sent')
        self.assertEqual(await post('sync', 'create', **plan), (status, result))
        hass.services.async_call.assert_awaited_once()
        self.assertEqual((await post('sync', 'open', id=result['id']))[0], 403)
        self.assertEqual((await post('admin', 'list'))[1]['recipes'][0]['id'], result['id'])
        self.assertEqual((await post('sync', 'status', id=result['id'], printer='P2S'))[0], 200)
        self.assertFalse(self.sent)

    async def test_push_is_targeted_and_links_only_to_the_recipe(self):
        await self.create()
        hass = SimpleNamespace(services=SimpleNamespace(async_call=AsyncMock()))
        self.assertEqual(await notify(hass, {'filament_check_notify_service':'notify.mobile_app_iphone'},
                                      self.r.read(self.ident)), 'sent')
        domain, service, body = hass.services.async_call.call_args.args
        self.assertEqual((domain,service),('notify','mobile_app_iphone'))
        self.assertEqual(body['data']['url'],'/dashboard-filament/loading?recipe='+self.ident)
        self.assertNotIn(self.uid,str(body))
