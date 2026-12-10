"""Regression checks for the versioned Quack Materials HTTP boundary."""
from test_preheat_api import PreheatHttpTests as _Harness

ROOT = '/api/quack_materials/v1'


class RestBoundaryTests(_Harness):
    async def test_v1_routes_preserve_authority_and_legacy_urls(self):
        views = await self.setup()
        by_url = {url: view for view in views.values() for url in (view.url, *getattr(view, 'extra_urls', ()))}
        for path in ('/materials', '/inventory', '/sync', '/inventory/pages', '/profiles',
                     '/profile-content', '/accounting', '/recovery', '/print-jobs/{job_uuid}/preheat'):
            self.assertIn(ROOT + path, by_url)
            self.assertTrue(by_url[ROOT + path].requires_auth)
        material = by_url[ROOT + '/materials']
        self.assertIs(material, by_url['/api/quack_materials/materials'])
        self.assertIs(material, by_url['/api/quack_material_demo/materials'])
        self.assertEqual((await material.get(self.request(user='outside')))[0], 403)
        self.assertEqual((await material.get(self.request(query={'revision': '99999'})))[0], 409)
        self.assertEqual((await material.get(self.request(query={'view': 'invalid'})))[0], 400)
        self.assertEqual((await by_url[ROOT+'/recovery'].get(self.request()))[0], 403)
        self.assertEqual((await material.get(self.request()))[0], 200)

    async def test_v1_print_transition_binds_job_identity_and_reuses_permission(self):
        views = await self.setup()
        route = next(view for view in views.values() if view.url == ROOT+'/print-jobs/{job_uuid}/transitions/{command}')
        self.assertTrue(route.requires_auth)
        ident = '11111111-1111-4111-8111-111111111111'
        body = {'request_key': 'once', 'data': {'outcome': 'accepted'}, 'response': 'provider'}
        self.assertEqual((await route.post(self.request(body, user='outside'), ident, 'dispatch_result'))[0], 403)
        self.assertEqual((await route.post(self.request(body), 'invalid', 'dispatch_result'))[0], 400)
        self.assertEqual((await route.post(self.request(body), ident, 'finish'))[0], 400)
        self.assertEqual((await route.post(self.request(dict(body, job_uuid=ident)), ident, 'dispatch_result'))[0], 400)
        self.assertEqual(self.runtimes[0].dispatches, [])
        self.assertEqual((await route.post(self.request(body), ident, 'dispatch_result'))[0], 200)
        self.assertEqual(self.runtimes[0].dispatches, [('provider_job',
            dict(body, command='dispatch_result', job_uuid=ident))])

    async def test_v1_rollover_preview_does_not_hold_or_book_stock(self):
        views = await self.setup()
        by_url = {url: view for view in views.values() for url in (view.url, *getattr(view, 'extra_urls', ()))}
        materials = by_url[ROOT+'/materials']
        preview = by_url[ROOT+'/stock-plans/preview']
        before = (await materials.get(self.request(query={'view':'provider'})))[1]
        rolls = [roll for roll in before['spools'] if roll['material_type']=='PLA']
        first, second = rolls
        tracked = {'revision':before['revision'], 'mode':'tracked', 'estimated_mg':900000,
                   'primary_spool_uuid':first['uuid'], 'successor_spool_uuid':second['uuid']}
        self.assertEqual((await preview.post(self.request(tracked, user='outside')))[0],403)
        self.assertEqual((await preview.post(self.request(dict(tracked, revision=999999))))[0],409)
        self.assertEqual((await preview.post(self.request(dict(tracked, consumed=900000))))[0],400)
        self.assertEqual((await preview.post(self.request(dict(tracked, successor_spool_uuid=first['uuid']))))[0],409)
        status, result = await preview.post(self.request(tracked))
        self.assertEqual(status,200)
        self.assertEqual(result['mode'],'rollover')
        self.assertEqual([row['weight_mg'] for row in result['allocations']],[800000,100000])
        self.assertFalse(result['reserved'])
        status, result = await preview.post(self.request({
            'revision':before['revision'], 'mode':'untracked', 'estimated_mg':900000}))
        self.assertEqual(status,200)
        self.assertEqual(result['allocations'],[])
        after = (await materials.get(self.request(query={'view':'provider'})))[1]
        self.assertEqual(after['revision'],before['revision'])
        self.assertEqual(after['spools'],before['spools'])


    async def test_v1_settlement_is_admin_only_and_idempotent_across_legacy_path(self):
        views = await self.setup(enabled=False)
        settlement = views['api:quack_materials:v1:observed_settlement']
        legacy = views['api:quack_material_demo:action']
        store = self.hass.data['quack_materials']
        first, second = [roll["uuid"] for roll in store.snapshot()["spools"] if roll["material_type"] == "PLA"]
        store.observe_printer("running", "demo-rest-roll")
        store.observe_printer("finish", "demo-rest-roll")
        state = store.snapshot()
        job = state["jobs"][0]["uuid"]
        booking = dict(request_key="v1-two-roll-checked", revision=state["revision"], confirmed=True,
            spool_uuid=first, consumed_mg=2000, successor_spool_uuid=second, successor_consumed_mg=5000,
            outcome="completed", quality="measured")
        self.assertEqual((await settlement.post(self.request(booking), job))[0],403)
        self.assertEqual((await settlement.post(self.request(dict(booking, confirmed=False), admin=True), job))[0],400)
        self.assertEqual((await settlement.post(self.request(booking, admin=True), job))[0],200)
        self.assertEqual((await legacy.post(self.request(dict(booking,job_uuid=job),admin=True),'reconcile_observed'))[0],200)
        final={s["uuid"]:s["remaining_mg"] for s in store.snapshot()["spools"]}
        self.assertEqual(final[first],798000)
        self.assertEqual(final[second],795000)

    async def test_v1_stockless_successor_survives_dispatch_restart_and_post_print_booking(self):
        from custom_components.quack_materials import async_setup
        from custom_components.quack_materials.native_bridge import TABLES
        from custom_components.quack_materials.recovery import export_recovery, restore_recovery
        from pathlib import Path
        await async_setup(self.hass, {'quack_materials': {'mode':'demo','nfc_enabled':False,
            'allowed_sync_users':['sync'], 'provider_printer_id':'P2S-test'}})
        views = {view.name:view for view in self.views}
        transition = views['api:quack_materials:v1:print_transition']
        settlement = views['api:quack_materials:v1:observed_settlement']
        store = self.hass.data['quack_materials']
        # Initializes the shared native graph while retaining the seeded rolls.
        store.sync_native({'revision':store.snapshot()['revision'],
            'bundle':{'schema_version':8,'tables':{table:[] for table in TABLES}}})
        first, second = [roll["uuid"] for roll in store.snapshot()["spools"] if roll["material_type"] == "PLA"]
        store.assign('A1',first,0)
        state = store.snapshot()
        original = {s['uuid']:s['remaining_mg'] for s in state['spools']}
        job = '22222222-2222-4222-8222-222222222222'
        binding = [{'filament_index':0,'spool_uuid':first,'slot':'A1','revision':state['slots'][0]['revision']}]
        request = {'request_key':'v1-reserve-untracked','response':'provider','data':{
            'printer_id':'P2S-test','print_name':'Sleigh','allocations':binding,'confirmed':True,
            'successor':{'primary_spool_uuid':first,'spool_uuid':second,'estimated_mg':900000}}}
        status, result = await transition.post(self.request(request),job,'reserve_untracked')
        self.assertEqual(status,200,result)
        self.assertEqual(result['provider_job']['status'],'reserved')
        self.assertEqual(next(r for r in result['spools'] if r['uuid']==first)['available_mg'],original[first])
        recovered=restore_recovery(export_recovery(store),Path(self.temp.name)/'restored-stockless.sqlite3',
                                   settings={'mode':'demo','provider_printer_id':'P2S-test'})
        self.assertEqual(recovered.snapshot()['jobs'][0]['successor_spool_uuid'],second)
        self.assertEqual(recovered.snapshot()['jobs'][0]['allocations'],[])
        status, _ = await transition.post(self.request(dict(request,request_key='v1-prepare-stockless',
            data={'printer_id':'P2S-test','print_name':'Sleigh','allocations':binding})),job,'prepare_print')
        self.assertEqual(status,200)
        status, _ = await transition.post(self.request(dict(request,request_key='v1-accepted-stockless',
            data={'outcome':'accepted'})),job,'dispatch_result')
        self.assertEqual(status,200)
        store.observe_printer('running','Sleigh')
        store.observe_printer('finish','Sleigh')
        terminal=store.snapshot()
        self.assertEqual(terminal['jobs'][0]['state'],'needs_review')
        self.assertEqual({s['uuid']:s['remaining_mg'] for s in terminal['spools']},original)
        booking={'request_key':'v1-settle-stockless','revision':terminal['revision'],'confirmed':True,
            'spool_uuid':first,'consumed_mg':800000,'successor_spool_uuid':second,'successor_consumed_mg':40000,
            'quality':'measured','outcome':'completed','slot':'A1'}
        status, _ = await settlement.post(self.request(booking,admin=True),job)
        self.assertEqual(status,200)
        self.assertEqual((await settlement.post(self.request(booking,admin=True),job))[0],200)
        after=store.snapshot()
        values={s['uuid']:s['remaining_mg'] for s in after['spools']}
        self.assertEqual((values[first],values[second]),(0,760000))
        imported=store.sync_native({'revision':after['revision'],'bundle':after['native_bundle']})
        self.assertEqual(imported['jobs'][0]['settlement']['consumption'],{first:800000,second:40000})
        import copy
        changed=copy.deepcopy(imported['native_bundle'])
        changed['tables']['print_jobs'][0]['state']='reserved'
        from custom_components.quack_materials.store import Conflict
        with self.assertRaises(Conflict):
            store.sync_native({'revision':imported['revision'],'bundle':changed})

del _Harness
