from concurrent.futures import ThreadPoolExecutor
import tempfile
import unittest
from pathlib import Path
from custom_components.quack_materials.store import Conflict, Store


class ObservedRolloverTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.store = Store(Path(tmp.name) / "rollover.db", seed_demo=False, settings={"mode": "pilot"})
        self.first = self.roll("Copper one", "PLA", 35000)
        self.second = self.roll("Copper two", "PLA", 190000)
        self.other = self.roll("Wrong material", "PETG", 190000)
        self.store.observe_printer("running", "rest roll print")
        self.store.observe_printer("finish", "rest roll print")
        snap = self.store.snapshot()
        self.job = snap["jobs"][0]["uuid"]
        self.request = dict(job_uuid=self.job, spool_uuid=self.first, successor_spool_uuid=self.second,
            consumed_mg=35000, successor_consumed_mg=85000, confirmed=True, outcome="completed",
            quality="measured", revision=snap["revision"], request_key="one-confirmed-observed-rollover")

    def roll(self, name, material, amount):
        return self.store.dispatch("create", dict(product=name, material_type=material,
            manufacturer="Test", color="#A86500", diameter_mm=1.75, density_g_cm3=1.26,
            remaining_mg=amount))["uuid"]

    def balances(self):
        return {r["uuid"]:r["remaining_mg"] for r in self.store.snapshot()["spools"]}

    def test_explicit_successor_books_two_rolls_exactly_once(self):
        a = self.store.dispatch("reconcile_observed", self.request)
        b = self.store.dispatch("reconcile_observed", self.request)
        self.assertEqual(a,b)
        self.assertEqual(self.balances(),{self.first:0,self.second:105000,self.other:190000})
        self.assertEqual(self.store.snapshot()["jobs"][0]["settlement"]["consumption"],
                         {self.first:35000,self.second:85000})
        with self.assertRaises(Conflict):
            self.store.dispatch("reconcile_observed",dict(self.request,successor_consumed_mg=80000))

    def test_invalid_or_unconfirmed_successor_cannot_book_primary(self):
        original = self.balances()
        for change in (dict(successor_spool_uuid=self.other), dict(confirmed=False),
                       dict(successor_consumed_mg=999999), dict(successor_spool_uuid=self.first)):
            with self.subTest(change=change):
                with self.assertRaises((Conflict,ValueError)):
                    self.store.dispatch("reconcile_observed",dict(self.request,**change))
                self.assertEqual(self.balances(),original)
                self.assertIsNone(self.store.snapshot()["jobs"][0]["settlement"])

    def test_legacy_observed_settlement_remains_single_roll(self):
        old = {k:v for k,v in self.request.items() if not k.startswith("successor") and k != "confirmed"}
        self.assertEqual(self.store.dispatch("reconcile_observed", old)["state"],"completed")
        self.assertEqual(self.balances()[self.second],190000)

    def test_aborted_before_replacement_can_explicitly_book_zero_on_second(self):
        self.store.dispatch("reconcile_observed",dict(self.request,consumed_mg=1000,successor_consumed_mg=0,outcome="failed"))
        snap=self.store.snapshot()
        self.assertEqual(self.balances()[self.first],34000)
        self.assertEqual(self.balances()[self.second],190000)
        self.assertEqual(snap["jobs"][0]["settlement"]["consumption"],{self.first:1000,self.second:0})

    def test_simultaneous_retries_cannot_debit_either_roll_twice(self):
        def book(_):
            return self.store.dispatch("reconcile_observed", self.request)
        with ThreadPoolExecutor(max_workers=2) as pool:
            outcomes = list(pool.map(book,range(2)))
        self.assertEqual(outcomes[0],outcomes[1])
        self.assertEqual(self.balances()[self.first],0)
        self.assertEqual(self.balances()[self.second],105000)
        restarted = Store(self.store.path, seed_demo=False, settings={"mode":"pilot"})
        self.assertEqual(restarted.dispatch("reconcile_observed",self.request),outcomes[0])
        self.assertEqual(restarted.snapshot()["jobs"][0]["settlement"]["consumption"],
                         {self.first:35000,self.second:85000})

    def test_stale_successor_weight_never_partially_books(self):
        self.store.dispatch("weigh",dict(spool_uuid=self.second,remaining_mg=50000))
        before=self.balances()
        with self.assertRaises(Conflict):
            self.store.dispatch("reconcile_observed",self.request)
        with self.assertRaises(Conflict):
            self.store.dispatch("reconcile_observed",dict(self.request,revision=self.store.snapshot()["revision"]))
        self.assertEqual(self.balances(),before)

    def test_existing_receipt_with_redundant_confirmation_replays(self):
        import json
        old = {k:v for k,v in self.request.items() if not k.startswith("successor")}
        result = self.store.dispatch("reconcile_observed",old)
        with self.store.connection() as db:
            db.execute("UPDATE operation_receipts SET fingerprint=? WHERE request_key=?",
                       (json.dumps(old,sort_keys=True),old["request_key"]))
        current = {k:v for k,v in old.items() if k != "confirmed"}
        self.assertEqual(self.store.dispatch("reconcile_observed",current),result)
        self.assertEqual(self.balances()[self.first],0)
