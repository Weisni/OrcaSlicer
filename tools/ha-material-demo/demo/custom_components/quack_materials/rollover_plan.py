"""Pure validations for optional two-roll reservation and confirmed booking.

Use authoritative spool snapshots, not data supplied by a print client. The
caller owns authorization, transaction isolation, reservation and idempotency.
Nothing here selects an AMS slot, controls the printer or changes inventory.
"""
from collections.abc import Mapping
from decimal import Decimal, InvalidOperation
from uuid import UUID


MAX_WEIGHT_MG = 10**10


class RolloverPlanError(ValueError):
    """Invalid roll selection, plan, or settlement."""

    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def _weight(value, *, positive=False):
    if type(value) is not int or not int(positive) <= value <= MAX_WEIGHT_MG:
        raise RolloverPlanError("invalid_weight", "Expected integral milligrams within stock limits")
    return value


def _identity(value):
    try:
        if isinstance(value, str) and str(UUID(value)) == value:
            return value
    except ValueError:
        pass
    raise RolloverPlanError("invalid_roll", "Expected a canonical roll UUID")


def _spool(row):
    if not isinstance(row, Mapping) or row.get("status") != "active":
        raise RolloverPlanError("inactive_roll", "Choose an active roll")
    ident = _identity(row.get("uuid"))
    remaining = _weight(row.get("remaining_mg"), positive=True)
    available = _weight(row.get("available_mg"))
    if available > remaining:
        raise RolloverPlanError("invalid_stock", "Available stock exceeds physical stock")
    material = row.get("material_type")
    try:
        diameter = Decimal(str(row.get("diameter_mm")))
    except InvalidOperation:
        diameter = Decimal("NaN")
    if not isinstance(material, str) or not material.strip() or not diameter.is_finite() or diameter <= 0:
        raise RolloverPlanError("invalid_material", "Expected a known filament type and diameter")
    return ident, (material.strip().casefold(), diameter), remaining, available


def _allocation(spool_uuid, weight_mg, role):
    return {"spool_uuid": spool_uuid, "weight_mg": weight_mg, "role": role}


def plan_rollover(estimate_mg, primary, successor=None, *, untracked=False):
    """Plan a single roll, a first roll run to empty, or no booking at all."""
    estimate_mg = _weight(estimate_mg, positive=True)
    if type(untracked) is not bool:
        raise RolloverPlanError("invalid_mode", "Choose whether to track this print")
    if untracked:
        return {"mode": "untracked", "estimated_mg": estimate_mg, "allocations": []}
    first, first_material, remaining, available = _spool(primary)
    if estimate_mg <= available:
        return {"mode": "single", "estimated_mg": estimate_mg,
                "allocations": [_allocation(first, estimate_mg, "primary")]}
    if available != remaining:
        raise RolloverPlanError("reserved_stock", "Running the first roll empty would consume reserved stock")
    if successor is None:
        raise RolloverPlanError("successor_required", "Choose a successor roll or continue untracked")
    second, second_material, _, spare_available = _spool(successor)
    if first == second:
        raise RolloverPlanError("same_roll", "The successor must be a different physical roll")
    if first_material != second_material:
        raise RolloverPlanError("incompatible_roll", "Use the same filament type and diameter")
    shortfall = estimate_mg - remaining
    if shortfall > spare_available:
        raise RolloverPlanError("insufficient_stock", "The successor does not cover the shortfall")
    return {"mode": "rollover", "estimated_mg": estimate_mg,
            "allocations": [_allocation(first, remaining, "primary"),
                            _allocation(second, shortfall, "successor")]}


def plan_rollover_settlement(plan, consumption_mg, bookable_mg, *, confirmed, quality):
    """Return exact deltas only after confirmation, not on printer completion.

    The server supplies a previously persisted plan, confirmed amounts and
    authoritative bookable stock (physical stock minus other jobs' holds).
    A roll not used, e.g. after cancellation before the swap, must be explicit
    with zero use. No reservation or stock receives a delta in untracked mode.
    """
    if confirmed is not True or quality not in ("estimated", "measured"):
        raise RolloverPlanError("confirmation_required", "Confirm which rolls were used and how much")
    if not isinstance(plan, Mapping) or plan.get("mode") not in ("single", "rollover"):
        raise RolloverPlanError("invalid_plan", "No tracked reservation exists")
    rows = plan.get("allocations")
    roles = ("primary",) if plan["mode"] == "single" else ("primary", "successor")
    if not isinstance(rows, list) or len(rows) != len(roles):
        raise RolloverPlanError("invalid_plan", "Invalid reservation allocations")
    reserved_ids = set()
    reserved_total = 0
    for row, role in zip(rows, roles):
        if not isinstance(row, Mapping) or row.get("role") != role:
            raise RolloverPlanError("invalid_plan", "Invalid reservation allocation role")
        ident = _identity(row.get("spool_uuid"))
        if ident in reserved_ids:
            raise RolloverPlanError("invalid_plan", "Duplicate roll in reservation")
        reserved_ids.add(ident)
        reserved_total += _weight(row.get("weight_mg"), positive=True)
    if reserved_total != _weight(plan.get("estimated_mg"), positive=True):
        raise RolloverPlanError("invalid_plan", "Reservation estimates do not balance")
    if not isinstance(consumption_mg, Mapping) or set(consumption_mg) != reserved_ids:
        raise RolloverPlanError("invalid_consumption", "Confirm consumption for every reserved roll")
    if not isinstance(bookable_mg, Mapping) or not reserved_ids.issubset(bookable_mg):
        raise RolloverPlanError("invalid_stock", "Current bookable stock is missing")
    consumption = {}
    for roll, amount in consumption_mg.items():
        amount = _weight(amount)
        if amount > _weight(bookable_mg[roll]):
            raise RolloverPlanError("reserved_stock", "Consumption exceeds currently bookable stock")
        consumption[roll] = amount
    return {"quality": quality, "consumption_mg": consumption, "total_mg": sum(consumption.values()),
            "stock_deltas_mg": {roll: -amount for roll, amount in consumption.items() if amount}}
