"""Versioned REST DTOs over the existing Quack Materials authority."""
import re
from .read_api import materials
from .rollover_plan import plan_rollover

UUID = re.compile(r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}")
TRANSITIONS = frozenset(("reserve_untracked", "release_untracked", "prepare_print", "dispatch_result", "bind_external_id"))


def bind_transition(job_uuid, command, body):
    if not isinstance(job_uuid, str) or not UUID.fullmatch(job_uuid) or command not in TRANSITIONS:
        raise ValueError("Invalid print transition")
    if not isinstance(body, dict) or set(body) - {"request_key", "data", "response"}:
        raise ValueError("Invalid print transition body")
    key = body.get("request_key")
    if not isinstance(key, str) or not 0 < len(key.strip()) <= 128 or not isinstance(body.get("data"), dict):
        raise ValueError("An idempotency key and command data are required")
    if "response" in body and body["response"] not in ("snapshot", "provider"):
        raise ValueError("Invalid response representation")
    return dict(body, command=command, job_uuid=job_uuid)


def preview_rollover(store, body):
    fields = {"revision", "estimated_mg", "mode", "primary_spool_uuid", "successor_spool_uuid"}
    if not isinstance(body, dict) or set(body) - fields or type(body.get("revision")) is not int:
        raise ValueError("A current inventory revision is required")
    mode = body.get("mode")
    if mode not in ("tracked", "untracked"):
        raise ValueError("Choose tracked or untracked")
    if mode == "untracked" and set(body) & {"primary_spool_uuid", "successor_spool_uuid"}:
        raise ValueError("Untracked plans cannot book a roll")
    snapshot = materials(store, {"view": "provider", "revision": body["revision"]})
    def roll(key, required=False):
        if key not in body and not required:
            return None
        ident = body.get(key)
        if not isinstance(ident, str) or not UUID.fullmatch(ident):
            raise ValueError("Expected a roll UUID")
        value = next((dict(spool) for spool in snapshot["spools"] if spool["uuid"] == ident), None)
        if value is None:
            raise ValueError("Unknown roll UUID")
        value.setdefault("status", "active" if value["remaining_mg"] > 0 else "empty")
        return value
    return dict(plan_rollover(body.get("estimated_mg"), roll("primary_spool_uuid", mode == "tracked"),
                              roll("successor_spool_uuid"), untracked=mode == "untracked"),
                revision=snapshot["revision"], reserved=False)


def bind_observed_settlement(job_uuid, body):
    required = {"request_key", "spool_uuid", "consumed_mg", "outcome", "quality", "revision", "confirmed"}
    optional = {"successor_spool_uuid", "successor_consumed_mg", "slot", "customer_order_uuid"}
    if (not isinstance(job_uuid, str) or not UUID.fullmatch(job_uuid)
            or not isinstance(body, dict) or not required <= set(body)
            or set(body) - required - optional or body["confirmed"] is not True):
        raise ValueError("Confirm the observed print and its roll usage")
    key = body["request_key"]
    if not isinstance(key, str) or not 0 < len(key.strip()) <= 128:
        raise ValueError("An idempotency key is required")
    if type(body["revision"]) is not int or body["revision"] < 0:
        raise ValueError("A current revision is required")
    for field in ("consumed_mg", "successor_consumed_mg"):
        if field in body and (type(body[field]) is not int or body[field] < 0):
            raise ValueError("Consumption must be specified in whole milligrams")
    if ("successor_spool_uuid" in body) != ("successor_consumed_mg" in body):
        raise ValueError("Specify the successor and its consumption together")
    for name in ("spool_uuid", "successor_spool_uuid"):
        if name in body and (not isinstance(body[name], str) or not UUID.fullmatch(body[name])):
            raise ValueError("Expected a roll UUID")
    if "successor_spool_uuid" not in body:
        body = {key: value for key, value in body.items() if key != "confirmed"}
    return dict(body,job_uuid=job_uuid)
