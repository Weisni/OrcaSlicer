"""Managed stockless print attempts must retain safety without booking stock."""
import copy
import unittest
import uuid

from test_provider import ProviderFixture
from custom_components.quack_materials.store import Conflict, Store
from custom_components.quack_materials.preheat import Preheat


class ManagedStocklessTests(ProviderFixture):
    store_class = Store

    def stockless_request(self, suffix="primary"):
        snap = self.store.snapshot()
        self.job = str(uuid.uuid4())
        binding = dict(filament_index=0, spool_uuid=self.roll, slot="A1",
                       revision=snap["slots"][0]["revision"])
        self.stockless = self.job_request("reserve_untracked",
            dict(printer_id="P2S-test", print_name="Rest roll", allocations=[binding],
                 confirmed=True), key="untracked-" + suffix)
        self.stockless["response"] = "provider"
        return self.stockless

    def reserve_stockless(self):
        return self.store.dispatch("provider_job", self.stockless_request())

    def prepare_stockless(self, **overrides):
        data = {k:v for k,v in self.stockless["data"].items() if k != "confirmed"}
        return self.store.dispatch("provider_job", self.job_request("prepare_print",
            {**data, **overrides}, key="prepare-untracked"))

    def test_terminal_review_does_not_own_an_idle_printer(self):
        now = 100000.0
        core = self.store.preheat = Preheat(self.store, clock=lambda: now)
        observation = dict(status='idle', printer_id='P2S-test', status_at=now,
                           door_closed=True, door_closed_at=now)
        def request(key):
            return dict(request_key=key, instance_id='client', printer_id='P2S-test',
                        parameters=dict(enabled=False, chamber_target=0, print_bed_target=0,
                                        preheat_bed_target=0))

        self.reserve_stockless()
        old = self.job
        first = core.request(old, request('first'), observation)
        self.prepare_stockless(preheat=dict(instance_id='client', version=first['version']))
        self.store.dispatch('provider_job', self.job_request('dispatch_result', {'outcome': 'accepted'}))
        self.store.observe_printer('running', 'Rest roll')
        self.store.observe_printer('finish', 'Rest roll')
        self.store.dispatch('provider_job', self.stockless_request('next'))
        new = self.job
        before = self.store.snapshot()
        for change, reason in (({'status':'running'}, 'printer_busy_or_unknown'),
                               ({'status':'pause'}, 'printer_busy_or_unknown'),
                               ({'status':'unknown'}, 'printer_busy_or_unknown'),
                               ({'status_at':now - 31}, 'stale_status'),
                               ({'door_closed':False}, 'door_open_or_unknown')):
            with self.subTest(change=change), self.assertRaisesRegex(Conflict, reason):
                core.request(new, request('next'), {**observation, **change})
        self.assertEqual([x['job_uuid'] for x in core.summaries(active_only=True)], [old])
        second = core.request(new, request('next'), observation)
        self.assertTrue(second['ready'])
        self.assertTrue(core.request(new, request('next'), observation)['ready'])
        self.assertEqual([x['job_uuid'] for x in core.summaries(active_only=True)], [new])
        after = self.store.snapshot()
        previous = next(job for job in after['jobs'] if job['uuid'] == old)
        self.assertEqual(previous['state'], 'needs_review')
        self.assertIsNone(previous['settlement'])
        self.assertEqual(before['spools'], after['spools'])
        self.assertEqual(before['native_bundle'], after['native_bundle'])
        data = {k: v for k, v in self.stockless['data'].items() if k != 'confirmed'}
        data['preheat'] = dict(instance_id='client', version=second['version'])
        prepare = self.job_request('prepare_print', data, key='prepare-next')
        self.assertEqual(self.store.dispatch('provider_job', prepare)['provider_job']['status'], 'prepared')

    def test_idle_telemetry_alone_cannot_clear_an_uncertain_dispatch(self):
        core = self.store.preheat = Preheat(self.store, clock=lambda: 100000.)
        observation = dict(status='idle', printer_id='P2S-test', status_at=100000.,
                           door_closed=True, door_closed_at=100000.)
        self.reserve_stockless()
        request = dict(request_key='first', instance_id='client', printer_id='P2S-test',
                       parameters=dict(enabled=False, chamber_target=0, print_bed_target=0,
                                       preheat_bed_target=0))
        first = core.request(self.job, request, observation)
        self.prepare_stockless(preheat=dict(instance_id='client', version=first['version']))
        self.store.dispatch('provider_job', self.job_request('dispatch_result', {'outcome': 'uncertain'}))
        self.assertEqual(core.status(self.job, observation)['phase'], 'handoff')
        with self.assertRaises(Conflict):
            self.store.dispatch('provider_job', self.stockless_request('next'))

    def test_reserved_and_completed_attempt_never_debits_stock(self):
        reservation = self.reserve_stockless()
        self.assertEqual(reservation["provider_job"]["status"], "reserved")
        self.assertTrue(reservation["capabilities"]["stockless_print_v1"])
        self.assertEqual(self.store.dispatch("provider_job", self.stockless)["provider_job"]["status"], "reserved")
        snap = self.store.snapshot()
        self.assertTrue(snap["jobs"][0]["stockless_attempt"])
        self.assertEqual(snap["jobs"][0]["allocations"], [])
        self.assertEqual(snap["spools"][0]["available_mg"], 500000)
        self.assertEqual(self.prepare_stockless()["provider_job"]["status"], "prepared")
        request = self.job_request("dispatch_result", {"outcome":"accepted"})
        self.store.dispatch("provider_job", request)
        self.store.observe_printer("running", "Rest roll")
        self.store.observe_printer("finish", "Rest roll")
        after = self.store.snapshot()
        self.assertEqual(after["spools"][0]["remaining_mg"], 500000)
        self.assertEqual(after["jobs"][0]["state"], "needs_review")
        self.assertIsNone(after["jobs"][0]["settlement"])
        self.assertEqual(self.store.dispatch("provider_job", self.stockless)["provider_job"]["status"], "terminal")

    def test_untracked_reserve_checks_confirmation_physical_pairing_and_bindings(self):
        request = self.stockless_request()
        for change in (
                {"confirmed":False},
                {"printer_id":"another printer"},
                {"allocations":[]},
                {"allocations":[{**request["data"]["allocations"][0],"revision":999}]},
                {"allocations":[{**request["data"]["allocations"][0],"slot":"A2"}]},
                {"allocations":request["data"]["allocations"] * 2}):
            candidate = {**request, "data": {**request["data"], **change}}
            with self.subTest(change=change), self.assertRaises((Conflict, ValueError)):
                self.store.dispatch("provider_job", candidate)
            self.assertEqual(self.store.snapshot()["jobs"], [])

    def test_prepare_rejects_changed_slot_or_mismatched_confirmed_job(self):
        self.reserve_stockless()
        with self.assertRaises(Conflict):
            self.prepare_stockless(print_name="Another file")
        current = self.store.snapshot()["slots"][0]["revision"]
        self.store.assign("A1", None, current)
        with self.assertRaises(Conflict):
            self.prepare_stockless()

    def test_release_is_idempotent_and_cannot_release_prepared_dispatch(self):
        self.reserve_stockless()
        release = self.job_request("release_untracked", {"confirmed":True})
        self.assertEqual(self.store.dispatch("provider_job",release)["provider_job"]["status"], "discarded")
        self.assertEqual(self.store.dispatch("provider_job",release)["provider_job"]["status"], "discarded")
        self.assertEqual(self.store.dispatch("provider_job",self.stockless)["provider_job"]["status"], "discarded")
        with self.assertRaises(Conflict):
            self.prepare_stockless()
        reserve = self.stockless_request("second")
        self.store.dispatch("provider_job", reserve)
        self.store.dispatch("provider_job", self.job_request("prepare_print",
            {k:v for k,v in reserve["data"].items() if k != "confirmed"}, key="prepare-second"))
        with self.assertRaises(Conflict):
            self.store.dispatch("provider_job", self.job_request("release_untracked",
                {"confirmed":True}, key="release-second"))

    def test_an_active_dispatch_prevents_parallel_stockless_reservation(self):
        self.reserve()
        self.prepare()
        request = self.stockless_request()
        with self.assertRaises(Conflict):
            self.store.dispatch("provider_job", request)
        self.assertEqual(len(self.store.snapshot()["jobs"]), 1)

    def test_stockless_uses_normal_preheat_checker(self):
        self.reserve_stockless()
        class Coordinator:
            def claim_in_transaction(self, db, ident, metadata):
                if metadata != {"version":1,"instance_id":"ready"}:
                    raise Conflict("Current preheat claim missing")
                assert db.in_transaction
        self.store.preheat = Coordinator()
        with self.assertRaises(Conflict):
            self.prepare_stockless()
        with self.assertRaises(Conflict):
            self.prepare_stockless(preheat={"version":1,"instance_id":"stale"})
        self.assertEqual(self.prepare_stockless(preheat={"version":1,"instance_id":"ready"})["provider_job"]["status"],"prepared")

    def test_real_preheat_claim_rechecks_open_door_and_can_release_before_prepare(self):
        from custom_components.quack_materials.preheat import Preheat
        self.reserve_stockless()
        now = 100000.0
        observation = dict(printer_id="P2S-test", status="idle", status_at=now,
                           door_closed=True, door_closed_at=now)
        core = self.store.preheat = Preheat(self.store, clock=lambda: now, observation_reader=lambda: observation)
        params = dict(request_key="admission", instance_id="quack-stockless", printer_id="P2S-test",
                      parameters=dict(enabled=False, chamber_target=0, print_bed_target=0, preheat_bed_target=0))
        result = core.request(self.job, params, observation)
        self.assertTrue(result["ready"])
        claim = dict(instance_id="quack-stockless",version=result["version"])
        observation["door_closed"] = False
        with self.assertRaises(Conflict):
            self.prepare_stockless(preheat=claim)
        release = self.job_request("release_untracked",{"confirmed":True})
        with self.assertRaisesRegex(Conflict,"Cancel the active HA preheat"):
            self.store.dispatch("provider_job",release)
        observation["door_closed"] = True
        status = core.status(self.job, observation)
        core.cancel(self.job,dict(instance_id="quack-stockless",version=status["version"],
                                  request_key="cancel-admission"),observation)
        self.assertEqual(self.store.dispatch("provider_job",release)["provider_job"]["status"],"discarded")
        with self.store.connection() as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM provider_dispatch").fetchone()[0],0)
            self.assertEqual(db.execute("SELECT COUNT(*) FROM events WHERE kind='job_preheat_claim'").fetchone()[0],0)

    def test_reopened_store_recognizes_lost_reserve_receipt_and_nothing_can_book_implicitly(self):
        request = self.stockless_request()
        reserved = self.store.dispatch("provider_job", request)
        self.store = Store(self.store.path, seed_demo=False, settings={"mode":"pilot","provider_printer_id":"P2S-test"})
        retried = self.store.dispatch("provider_job", request)
        self.assertEqual(reserved["provider_job"], retried["provider_job"])
        self.assertTrue(retried["capabilities"]["rest_v1_routes"])
        self.assertEqual(len(self.store.snapshot()["jobs"]),1)
        with self.assertRaises(Conflict):
            self.store.dispatch("provider_job",dict(request,request_key="new-key"))
        self.assertEqual(self.prepare_stockless()["provider_job"]["status"],"prepared")
        self.store.dispatch("provider_job",self.job_request("dispatch_result",{"outcome":"rejected"}))
        self.assertEqual(self.store.snapshot()["spools"][0]["remaining_mg"],500000)
        self.assertEqual(self.store.snapshot()["jobs"][0]["settlement"]["consumption"],{})

    def test_release_can_follow_an_idempotent_reserve_replay_after_lost_reply(self):
        request = self.stockless_request()
        self.store.dispatch("provider_job", request)  # Server commits; caller never sees the reply.
        self.store = Store(self.store.path, seed_demo=False, settings={"mode":"pilot","provider_printer_id":"P2S-test"})
        self.assertEqual(self.store.dispatch("provider_job", request)["provider_job"]["status"], "reserved")
        release = self.job_request("release_untracked", {"confirmed": True})
        self.assertEqual(self.store.dispatch("provider_job", release)["provider_job"]["status"], "discarded")
        self.assertEqual(self.store.dispatch("provider_job", request)["provider_job"]["status"], "discarded")
        self.assertEqual(self.store.snapshot()["spools"][0]["remaining_mg"], 500000)
        with self.store.connection() as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM provider_dispatch").fetchone()[0], 0)


    def spare(self, material="PLA", diameter=1.75, remaining=80000):
        return self.store.dispatch("create", dict(product="Spare roll", material_type=material,
            manufacturer="Test", color="#FFFFFF", diameter_mm=diameter,
            density_g_cm3=1.26, remaining_mg=remaining))["uuid"]

    def test_successor_is_remembered_but_never_reserves_or_books(self):
        spare = self.spare()
        request = self.stockless_request()
        request["data"]["successor"] = dict(primary_spool_uuid=self.roll,spool_uuid=spare,estimated_mg=560000)
        self.store.dispatch("provider_job", request)
        after = self.store.snapshot()
        self.assertEqual(after["jobs"][0]["primary_spool_uuid"],self.roll)
        self.assertEqual(after["jobs"][0]["successor_spool_uuid"],spare)
        self.assertEqual(after["jobs"][0]["allocations"],[])
        self.assertEqual({spool["uuid"]:spool["available_mg"] for spool in after["spools"]},
                         {self.roll:500000,spare:80000})
        data = {k:v for k,v in request["data"].items() if k not in ("confirmed","successor")}
        self.assertEqual(self.store.dispatch("provider_job",self.job_request(
            "prepare_print",data))["provider_job"]["status"],"prepared")

    def test_successor_rejects_mismatched_known_roll_and_invalid_shortfall(self):
        compatible = self.spare()
        other_type = self.spare(material="PETG")
        other_diameter = self.spare(diameter=2.85)
        request = self.stockless_request()
        for primary, spare, estimate in (
                (compatible, other_type, 560000), (self.roll, self.roll, 560000),
                (self.roll, other_type, 560000), (self.roll, other_diameter, 560000),
                (self.roll, compatible, 495000), (self.roll, compatible, 590000)):
            request["data"]["successor"] = dict(primary_spool_uuid=primary,spool_uuid=spare,estimated_mg=estimate)
            with self.subTest(primary=primary,spare=spare,estimate=estimate),self.assertRaises((Conflict, ValueError)):
                self.store.dispatch("provider_job",request)
            self.assertEqual(self.store.snapshot()["jobs"],[])

    def test_confirmed_historical_settlement_can_project_without_breaking_next_native_delta(self):
        spare = self.spare()
        request = self.stockless_request()
        request["data"]["successor"] = dict(primary_spool_uuid=self.roll,spool_uuid=spare,estimated_mg=560000)
        self.store.dispatch("provider_job", request)
        data = {k:v for k,v in request["data"].items() if k not in ("confirmed","successor")}
        self.store.dispatch("provider_job",self.job_request("prepare_print",data))
        self.store.dispatch("provider_job",self.job_request("dispatch_result",{"outcome":"accepted"}))
        self.store.observe_printer("running","Rest roll")
        self.store.observe_printer("finish","Rest roll")
        result = self.store.dispatch("reconcile_observed",dict(job_uuid=self.job,spool_uuid=self.roll,
            successor_spool_uuid=spare,consumed_mg=500000,successor_consumed_mg=35000,
            confirmed=True,outcome="completed",quality="measured",revision=self.store.snapshot()["revision"],
            request_key="manual-two-roll-actuals"))
        self.assertEqual(result["state"],"completed")
        after = self.store.snapshot()
        self.assertEqual({spool["uuid"]:spool["remaining_mg"] for spool in after["spools"]},
                         {self.roll:0,spare:45000})
        allocations = after["native_bundle"]["tables"]["allocations"]
        self.assertEqual({a["spool_id"]:a["actual_weight_mg"] for a in allocations},
                         {self.roll:500000,spare:35000})
        old = next(row for row in after["native_bundle"]["tables"]["spools"] if row["id"]==spare)
        changed = self.store.dispatch("provider_delta",dict(request_key="unrelated-later-edit",
            revision=after["revision"],changes=[dict(table="spools",before=old,after=dict(old,name="Still available"))]))
        self.assertTrue(changed["accepted"])
        self.assertEqual(self.store.snapshot()["jobs"][0]["settlement"]["consumption"],
                         {self.roll:500000,spare:35000})

    def check_ams_rollover_trace(self, trace):
        spare = self.spare()
        self.store.assign("A2", spare, 0)
        reserve = self.stockless_request()
        reserve["data"]["successor"] = dict(primary_spool_uuid=self.roll, spool_uuid=spare, estimated_mg=560000)
        self.store.dispatch("provider_job", reserve)
        prepare = self.job_request("prepare_print", {
            key: value for key, value in reserve["data"].items() if key not in {"confirmed", "successor"}})
        self.store.dispatch("provider_job", prepare)
        self.store.dispatch("provider_job", self.job_request("dispatch_result", {"outcome": "accepted"}))
        for state, active_slot in trace:
            # Slot evidence must never be treated as a measured weight.
            telemetry = {} if active_slot is None else {"active_slot": active_slot}
            self.store.observe_printer(state, "Rest roll", telemetry=telemetry)
        self.store = Store(self.store.path, seed_demo=False, settings={"mode": "pilot", "provider_printer_id": "P2S-test"})
        self.assertEqual(self.store.dispatch("provider_job", prepare)["provider_job"]["status"], "observing")
        self.store.observe_printer("finish", "Rest roll", telemetry={"active_slot": "A2"})
        self.store.observe_printer("finish", "Rest roll", telemetry={"active_slot": "A2"})
        after = self.store.snapshot()
        self.assertEqual([(job["uuid"], job["state"], job["settlement"]) for job in after["jobs"]],
                         [(self.job, "needs_review", None)])
        self.assertEqual({spool["uuid"]: spool["remaining_mg"] for spool in after["spools"]},
                         {self.roll: 500000, spare: 80000})
        self.assertEqual(self.store.dispatch("provider_job", prepare)["provider_job"]["status"], "terminal")
        with self.assertRaises(Conflict):
            self.store.dispatch("provider_job", dict(prepare, request_key="duplicate-prepare"))
        with self.store.connection() as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM provider_dispatch").fetchone()[0], 1)

    def test_ams_successor_can_be_active_before_running_without_booked_mass(self):
        self.check_ams_rollover_trace([("prepare", "A1"), ("prepare", "A2"),
                                       ("running", "A2")])

    def test_ams_successor_switch_with_missing_telemetry_never_guesses_or_duplicates(self):
        self.check_ams_rollover_trace([("prepare", "A1"), ("unknown", None),
                                       ("running", "A2")])

    def test_ams_midprint_successor_pause_does_not_close_or_duplicate_attempt(self):
        self.check_ams_rollover_trace([("prepare", "A1"), ("running", "A1"), ("pause", "A2"),
                                       ("unknown", None), ("running", "A2")])


    def test_native_graph_cannot_turn_stockless_attempt_into_stock_hold(self):
        self.reserve_stockless()
        request = self.request("attach-unapproved-stock-hold")
        request["bundle"]["tables"]["allocations"].append(dict(id=str(uuid.uuid4()),job_id=self.job,
            spool_id=self.roll,filament_index=0,estimated_weight_mg=1000,actual_weight_mg=None,
            filament_preset_id="PLA exact",color_hex="#FFFFFF"))
        with self.assertRaises(Conflict):
            self.store.dispatch("provider_apply", request)
        self.assertEqual(self.store.snapshot()["spools"][0]["available_mg"], 500000)
