"""Regression contract for estimates, roll compatibility, and explicit booking."""
import copy
import unittest

from custom_components.quack_materials.rollover_plan import (
    RolloverPlanError, plan_rollover, plan_rollover_settlement,
)


FIRST = "11111111-1111-4111-8111-111111111111"
SECOND = "22222222-2222-4222-8222-222222222222"
OTHER = "33333333-3333-4333-8333-333333333333"


def spool(ident, remaining, **overrides):
    info = dict(uuid=ident, status="active", material_type="PLA", diameter_mm=1.75,
                remaining_mg=remaining, available_mg=remaining)
    return {**info, **overrides}


class RolloverPlanTests(unittest.TestCase):
    def setUp(self):
        self.first = spool(FIRST, 30000)
        self.second = spool(SECOND, 80000)

    def test_rollover_reserves_estimates_without_changing_stock(self):
        rolls = [self.first, self.second]
        original = copy.deepcopy(rolls)
        plan = plan_rollover(100000, *rolls)
        self.assertEqual(plan["mode"], "rollover")
        self.assertEqual(plan["estimated_mg"], 100000)
        self.assertEqual(plan["allocations"], [
            {"spool_uuid": FIRST, "weight_mg": 30000, "role": "primary"},
            {"spool_uuid": SECOND, "weight_mg": 70000, "role": "successor"},
        ])
        self.assertEqual(rolls, original)

    def test_skip_inventory_neither_requires_nor_reserves_any_roll(self):
        self.assertEqual(plan_rollover(100000, None, untracked=True), {
            "mode": "untracked", "estimated_mg": 100000, "allocations": [],
        })
        plan = plan_rollover(100000, self.first, self.second, untracked=True)
        self.assertEqual(plan["allocations"], [])

    def test_spare_is_not_reserved_when_primary_is_sufficient(self):
        plan = plan_rollover(30000, self.first, self.second)
        self.assertEqual(plan["mode"], "single")
        self.assertEqual([r["spool_uuid"] for r in plan["allocations"]], [FIRST])

    def test_rollover_cannot_substitute_archived_empty_mismatched_or_duplicate_roll(self):
        for candidate in (
            spool(SECOND, 80000, status="archived"),
            spool(SECOND, 0),
            spool(SECOND, 80000, material_type="PETG"),
            spool(SECOND, 80000, diameter_mm=2.85),
            spool(FIRST, 80000),
        ):
            with self.subTest(candidate=candidate), self.assertRaises(RolloverPlanError):
                plan_rollover(100000, self.first, candidate)

    def test_tracked_plan_does_not_spend_stock_reserved_for_another_job(self):
        with self.assertRaises(RolloverPlanError):
            plan_rollover(100000, {**self.first, "available_mg": 20000}, self.second)
        with self.assertRaises(RolloverPlanError):
            plan_rollover(100000, self.first, {**self.second, "available_mg": 65000})

    def test_missing_successor_keeps_stock_warning_unless_user_skips(self):
        with self.assertRaises(RolloverPlanError) as cm:
            plan_rollover(100000, self.first)
        self.assertEqual(cm.exception.code, "successor_required")
        self.assertEqual(plan_rollover(100000, self.first, untracked=True)["mode"], "untracked")

    def test_wrong_weight_or_mode_is_invalid(self):
        for value in (True, 0, -1, 0.1, "1000", 10**10 + 1):
            with self.subTest(value=value), self.assertRaises(RolloverPlanError):
                plan_rollover(value, self.first, self.second)
        with self.assertRaises(RolloverPlanError):
            plan_rollover(100000, self.first, self.second, untracked="true")

    def test_finished_job_cannot_auto_book_an_estimate(self):
        plan = plan_rollover(100000, self.first, self.second)
        with self.assertRaises(RolloverPlanError):
            plan_rollover_settlement(plan, {FIRST: 30000, SECOND: 70000},
                                     {FIRST: 30000, SECOND: 80000},
                                     confirmed=False, quality="estimated")

    def test_actual_confirmed_use_is_not_assumed_to_match_estimate(self):
        plan = plan_rollover(100000, self.first, self.second)
        actual = {FIRST: 24000, SECOND: 71000}
        result = plan_rollover_settlement(plan, actual, {FIRST: 30000, SECOND: 80000},
                                          confirmed=True, quality="measured")
        self.assertEqual(result["quality"], "measured")
        self.assertEqual(result["consumption_mg"], actual)
        self.assertEqual(result["stock_deltas_mg"], {FIRST: -24000, SECOND: -71000})
        self.assertEqual(result["total_mg"], 95000)

    def test_cancelled_before_swap_books_zero_on_successor_when_confirmed(self):
        plan = plan_rollover(100000, self.first, self.second)
        result = plan_rollover_settlement(plan, {FIRST: 12000, SECOND: 0},
                                          {FIRST: 30000, SECOND: 80000},
                                          confirmed=True, quality="estimated")
        self.assertEqual(result["stock_deltas_mg"], {FIRST: -12000})

    def test_settlement_rejects_missing_extra_and_unavailable_rolls(self):
        plan = plan_rollover(100000, self.first, self.second)
        for actual, available in (
            ({FIRST: 30000}, {FIRST: 30000, SECOND: 80000}),
            ({FIRST: 30000, OTHER: 70000}, {FIRST: 30000, OTHER: 80000}),
            ({FIRST: 30000, SECOND: 70000}, {FIRST: 20000, SECOND: 80000}),
            ({FIRST: 30000, SECOND: 70000}, {FIRST: 30000}),
            ({FIRST: True, SECOND: 70000}, {FIRST: 30000, SECOND: 80000}),
        ):
            with self.subTest(actual=actual, available=available), self.assertRaises(RolloverPlanError):
                plan_rollover_settlement(plan, actual, available, confirmed=True, quality="measured")

    def test_untrusted_or_corrupted_plan_cannot_produce_a_delta(self):
        plan = plan_rollover(100000, self.first, self.second)
        variants = [copy.deepcopy(plan) for _ in range(3)]
        variants[0]["allocations"][1]["spool_uuid"] = FIRST
        variants[1]["allocations"][1]["role"] = "primary"
        variants[2]["estimated_mg"] += 1
        for suspect in variants:
            with self.subTest(suspect=suspect), self.assertRaises(RolloverPlanError):
                plan_rollover_settlement(suspect, {FIRST: 30000, SECOND: 70000},
                                         {FIRST: 30000, SECOND: 80000},
                                         confirmed=True, quality="measured")

    def test_all_successful_plans_conserve_the_estimate_without_overreservation(self):
        for first_mg in (1, 5, 15):
            for second_mg in (1, 5, 15):
                for estimate_mg in range(1, first_mg + second_mg + 1):
                    plan = plan_rollover(estimate_mg, spool(FIRST, first_mg),
                                         spool(SECOND, second_mg))
                    amounts = [row["weight_mg"] for row in plan["allocations"]]
                    self.assertEqual(sum(amounts), estimate_mg)
                    self.assertLessEqual(amounts[0], first_mg)
                    if len(amounts) == 2:
                        self.assertEqual(amounts[0], first_mg)
                        self.assertLessEqual(amounts[1], second_mg)

    def test_untracked_cannot_later_be_settled_as_a_reserved_job(self):
        plan = plan_rollover(100000, None, untracked=True)
        with self.assertRaises(RolloverPlanError):
            plan_rollover_settlement(plan, {}, {}, confirmed=True, quality="measured")


if __name__ == "__main__":
    unittest.main()
