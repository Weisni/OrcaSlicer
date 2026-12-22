"""Owner-managed roll permissions, independent of HA roles and the ledger."""
import asyncio
import json
import logging
import re
import sqlite3
from pathlib import Path

from .access import ROLL_PERMISSIONS
from .account_storage import imported, load_permissions, save_permissions

_LOGGER = logging.getLogger(__name__)
_ID = re.compile(r"[A-Za-z0-9_-]{1,64}")
_MAX_STORAGE = 65536
_PERMISSIONS = tuple(dict.fromkeys(ROLL_PERMISSIONS.values()))
_EXTRA_PERMISSIONS = set(_PERMISSIONS) - {"create"}


def _valid_permissions(value, fields, *, complete=False):
    return (isinstance(value, dict) and value.keys() <= fields
            and (not complete or value.keys() == fields)
            and all(type(enabled) is bool for enabled in value.values()))


def is_permission_owner(user):
    return bool(user and user.is_owner and user.is_active
                and not user.system_generated) if hasattr(user, "is_owner") else False


class PermissionConflict(Exception):
    """The displayed assignment has changed."""


class RollPermissions:
    def __init__(self, hass, yaml_users, allowed, inventory):
        self.hass = hass
        self.fallback = frozenset(yaml_users)
        self.allowed = frozenset(allowed)
        self.inventory = inventory
        self.path = Path(hass.config.path(".storage", "quack_materials_roll_permissions.json"))
        self.overrides = {}
        self.extra_permissions = {}
        self.available = True
        self.lock = asyncio.Lock()

    def _read_legacy(self):
        try:
            with self.path.open("rb") as stream:
                raw = stream.read(_MAX_STORAGE + 1)
        except FileNotFoundError:
            return {}, {}
        if len(raw) > _MAX_STORAGE:
            raise ValueError("Invalid permission store size")
        data = json.loads(raw)
        if (not isinstance(data, dict) or set(data) - {"version","overrides","roll_permissions"}
                or type(data.get("version")) is not int
                or data["version"] != 1 or not isinstance(data.get("overrides"), dict)
                or any(not _ID.fullmatch(key) or type(value) is not bool
                       for key, value in data["overrides"].items())):
            raise ValueError("Invalid permission store format")
        extra = data.get("roll_permissions", {})
        if not isinstance(extra, dict) or any(
            not _ID.fullmatch(key) or not _valid_permissions(value, _EXTRA_PERMISSIONS)
            for key, value in extra.items()
        ):
            raise ValueError("Invalid roll permissions")
        return data["overrides"], extra

    def _read(self):
        with self.inventory.connection() as db:
            db.execute('BEGIN IMMEDIATE')
            if not imported(db, 'roll_permissions'):
                save_permissions(db, *self._read_legacy())
            return load_permissions(db)

    async def load(self):
        try:
            self.overrides, self.extra_permissions = await self.hass.async_add_executor_job(self._read)
        except (sqlite3.Error, OSError, ValueError):
            self.available = False
            _LOGGER.error("Roll permission storage could not be read; delegation disabled")

    def enabled(self, user_id, permission="create"):
        if not self.available or user_id not in self.allowed:
            return False
        if permission == "create":
            return self.overrides.get(user_id, user_id in self.fallback)
        return self.extra_permissions.get(user_id, {}).get(permission, False)

    def eligible(self, user):
        return bool(user and user.id in self.allowed and getattr(user, "is_active", True)
                    and not getattr(user, "system_generated", False)
                    and not getattr(user, "is_owner", False) and not user.is_admin)

    def for_account(self, user_id):
        return {permission: self.enabled(user_id, permission) for permission in _PERMISSIONS}

    async def list_accounts(self):
        users = await self.hass.auth.async_get_users()
        rows = [{"user_id": u.id, "name": u.name or "Konto " + u.id[-6:],
                 "enabled": self.enabled(u.id), "permissions": self.for_account(u.id)}
                for u in users if self.eligible(u)]
        return {"available": self.available,
                "accounts": sorted(rows, key=lambda row: (row["name"].casefold(), row["user_id"]))}

    def _save(self, overrides, extra_permissions):
        contents = json.dumps({"version": 1, "overrides": overrides,
                               "roll_permissions": extra_permissions}, sort_keys=True)
        if len(contents) > _MAX_STORAGE:
            raise ValueError("Invalid permission store size")
        try:
            with self.inventory.connection() as db:
                db.execute('BEGIN IMMEDIATE')
                save_permissions(db, overrides, extra_permissions)
        except sqlite3.Error as error:
            raise OSError('Could not persist roll grants') from error

    async def set_account(self, data):
        if (not isinstance(data, dict) or not isinstance(data.get("user_id"), str)
                or not _ID.fullmatch(data["user_id"])):
            raise ValueError("Invalid roll permission request")
        legacy = data.keys() == {"user_id", "enabled", "expected"}
        if legacy and type(data["enabled"]) is bool and type(data["expected"]) is bool:
            desired, expected = {"create": data["enabled"]}, {"create": data["expected"]}
        elif data.keys() == {"user_id", "permissions", "expected"} and all(
            _valid_permissions(data[key], set(_PERMISSIONS), complete=True)
            for key in ("permissions", "expected")
        ):
            desired, expected = data["permissions"], data["expected"]
        else:
            raise ValueError("Invalid roll permission request")
        # A disconnected client must not leave the persisted and effective settings divergent.
        result = await asyncio.shield(self._set(data["user_id"], desired, expected))
        return {"enabled": result["create"]} if legacy else {"permissions": result}

    async def _set(self, user_id, desired, expected):
        async with self.lock:
            if not self.available:
                raise OSError("Roll permission storage unavailable")
            if user_id not in self.allowed or not self.eligible(await self.hass.auth.async_get_user(user_id)):
                raise ValueError("Account is not eligible")
            current = {permission: self.enabled(user_id, permission) for permission in desired}
            if current == desired:
                return current
            if current != expected:
                raise PermissionConflict
            overrides = dict(self.overrides)
            extra = dict(self.extra_permissions)
            granted = dict(extra.get(user_id, {}))
            for permission, enabled in desired.items():
                if enabled == current[permission]:
                    continue
                if permission == "create":
                    overrides[user_id] = enabled
                else:
                    granted[permission] = enabled
            if granted:
                extra[user_id] = granted
            await self.hass.async_add_executor_job(self._save, overrides, extra)
            self.overrides, self.extra_permissions = overrides, extra
            return desired
