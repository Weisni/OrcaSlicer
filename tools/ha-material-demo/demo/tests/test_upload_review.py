"""Integration fixtures for automatic release, without a printer or HA service calls."""
import unittest
from unittest.mock import patch
import types

from custom_components.quack_materials.preheat_runtime import PreheatRuntime
import test_provider_preheat as fixture
import test_stockless_provider as stockless
from test_preheat_telemetry import full
from custom_components.quack_materials.preheat_telemetry import PreheatTelemetry
from custom_components.quack_materials.upload_review import UploadReview, validate_result
from custom_components.quack_materials.read_api import provider_view


def failure(code=-4020):
    return dict(outcome='uncertain', failure=dict(phase='before_start', code=code))


class ReviewTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.sent = []
        async def execute(fn, *args):
            return fn(*args)
        async def refresh():
            return False
        state = types.SimpleNamespace(state='idle', attributes={})
        hass = types.SimpleNamespace(states=types.SimpleNamespace(get=lambda _: state),
                                     async_add_executor_job=execute)
        settings = {'provider_printer_id':'P2S-test', 'printer_state_entity':'sensor.test_print_status'}
        self.f = fixture.ProviderPreheatTests()
        self.f.setUp()
        self.addCleanup(self.f.doCleanups)
        self.r = PreheatRuntime(hass, self.f.store, settings)
        self.r.telemetry = types.SimpleNamespace(attach=lambda: True, refresh_if_needed=refresh)
        self.r.core = self.f.core
        self.r.enabled = True
        self.f.store.observe_printer('finish', 'Yesterday')
        self.clock = patch('custom_components.quack_materials.upload_review.time',
                           types.SimpleNamespace(time=lambda: self.f.now))
        self.clock.start()
        self.addCleanup(self.clock.stop)
        self.tap = PreheatTelemetry(None, 'P2S-test', clock=lambda: self.f.now)
        def read():
            data = self.tap.read()
            data['telemetry_diagnostics']['attached'] = True
            return data
        self.r.telemetry.read = read
        self.frame(0)
        self.prepare = self.f.request()
        self.report = dict(command='dispatch_result', request_key='failure',
                           job_uuid=self.f.job, data=failure())
        await self.r.dispatch('provider_job', self.prepare)

    def frame(self, delta, **values):
        self.f.now += delta
        self.tap.ingest(full(**dict(dict(gcode_state='FINISH', stg_cur=-1, mc_percent=100,
                                        subtask_name='Yesterday', layer_num=338), **values)))

    async def advance(self, *steps):
        for step in steps:
            self.frame(step)
            await self.r.tick()
        self.assertEqual(self.sent, [])

    def state(self):
        return self.f.store.snapshot()['jobs'][0]['state']

    async def test_release_and_replay(self):
        before = self.f.store.snapshot()
        await self.r.dispatch('provider_job', self.report)
        await self.advance(5, 5, 4)
        self.assertEqual(self.state(), 'needs_review')
        await self.r.dispatch('provider_job', self.report)
        await self.advance(1, 5)
        self.assertEqual(self.state(), 'discarded')
        self.assertEqual(self.f.core.summaries()[0]['phase'], 'cancelled')
        result = await self.r.dispatch('provider_job', self.report)
        self.assertEqual(result['provider_job']['status'], 'rejected')
        after = self.f.store.snapshot()
        self.assertEqual(before['spools'][0]['remaining_mg'], after['spools'][0]['remaining_mg'])
        self.assertEqual(before['orders'], after['orders'])
        with self.f.store.connection() as db:
            self.f.store._assert_dispatch_idle(db)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM events WHERE kind='provider_upload_not_started'").fetchone()[0], 1)

    async def test_brief_start_before_error(self):
        self.frame(1, gcode_state='PREPARE')
        self.frame(1)
        await self.r.dispatch('provider_job', self.report)
        await self.advance(5, 5, 5)
        self.assertEqual(self.state(), 'needs_review')

    async def test_short_progress_change(self):
        await self.r.dispatch('provider_job', self.report)
        self.frame(1, mc_percent=1)
        self.frame(1)
        await self.advance(5, 5, 5)
        self.assertEqual(self.state(), 'needs_review')

    async def test_gap(self):
        await self.r.dispatch('provider_job', self.report)
        await self.advance(16, 5)
        self.assertEqual(self.state(), 'needs_review')

    async def test_legacy_client(self):
        self.report['data'] = {'outcome':'uncertain'}
        await self.r.dispatch('provider_job', self.report)
        await self.advance(5, 5, 5)
        self.assertEqual(self.state(), 'needs_review')

    async def test_restart_and_receipt_replay(self):
        await self.r.dispatch('provider_job', self.report)
        self.r._upload_review = None
        await self.r.dispatch('provider_job', self.prepare)
        await self.r.dispatch('provider_job', self.report)
        await self.advance(5, 5, 5)
        self.assertEqual(self.state(), 'needs_review')

    async def test_late_start(self):
        await self.r.dispatch('provider_job', self.report)
        await self.advance(5, 5)
        self.f.store.observe_printer('running', 'Plate')
        await self.advance(5)
        self.assertEqual(self.state(), 'printing')

    async def test_bound_task(self):
        await self.r.dispatch('provider_job', self.report)
        self.f.store.provider_job(dict(command='bind_external_id', request_key='bind',
            job_uuid=self.f.job, data=dict(provider='bambu:test', kind='job_id', value='abc')))
        await self.advance(5, 5, 5)
        self.assertEqual(self.state(), 'needs_review')

    async def test_missing_telemetry(self):
        await self.r.dispatch('provider_job', self.report)
        self.r.telemetry.read = lambda: {}
        await self.advance(5, 5, 5)
        self.assertEqual(self.state(), 'needs_review')

    async def test_stockless_retry(self):
        f = stockless.ManagedStocklessTests()
        f.setUp()
        self.addCleanup(f.tearDown)
        f.store.observe_printer('finish', 'Yesterday')
        f.reserve_stockless()
        f.prepare_stockless()
        read = self.r.telemetry.read
        review = UploadReview.begin(f.job, 'P2S-test', read())
        data = failure()
        f.store.provider_job(f.job_request('dispatch_result', data))
        review.report(f.job, data, 'uncertain', read())
        for step in (5, 5, 5):
            self.frame(step)
            review.check(f.store, read(), read)
        self.assertEqual(f.store.snapshot()['jobs'][0]['state'], 'discarded')
        result = f.store.provider_job(f.stockless_request('new'))
        self.assertEqual(result['provider_job']['status'], 'reserved')

    async def test_validation(self):
        for code in (-4020, -2130, -4010, -2040, -3090, -2100, -3070):
            validate_result(failure(code))
        for data in (failure(-4030), failure(-4020.0), failure(-2060), failure(-5010),
                     dict(failure(), outcome='accepted'), dict(failure(), extra=1),
                     dict(outcome='uncertain', failure=dict(phase='sending', code=-4020))):
            with self.assertRaises(ValueError):
                validate_result(data)
        snap = dict(job_preheat_enabled=True, spools=[])
        self.assertTrue(provider_view(provider_view(snap))['capabilities']['upload_review_v1'])
