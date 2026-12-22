"""Exercise the actual registered HA views with simulated HA identities."""
import asyncio
from pathlib import Path
import sys
import unittest
from unittest.mock import patch
import tempfile
from types import SimpleNamespace

from custom_components.quack_materials.store import Store
from test_profile_families import recipe

sys.path.append(str(Path(__file__).resolve().parents[1] / 'smoke'))
from test_release_tracked_rest_http import integration, MANAGER, ADMIN


class Request(dict):
    def __init__(self, account, payload):
        super().__init__(hass_user=SimpleNamespace(id=account, is_admin=account == ADMIN,
                         is_active=True, system_generated=False, is_owner=False))
        self.payload = payload

    async def json(self):
        return self.payload


async def run(root):
    (root / '.storage').mkdir()
    Store(root / '.storage' / 'quack_material_inventory.sqlite3')
    views = []
    store = await integration(root, views)
    routes = {v.url: v for v in views}
    edit = routes['/api/quack_materials/profile_variant']
    publish = routes['/api/quack_materials/action/{action}']
    initial = store.snapshot()
    a, _, b = initial['spools']
    key = a['profile_family_uuid']
    move = dict(uuid=b['uuid'], revision=initial['revision'], request_key='link', family_target=key)
    assert (await edit.post(Request(MANAGER, move)))[0] == 403
    status, result = await edit.post(Request(ADMIN, move))
    assert status == 200, result
    change = dict(spool_uuid=a['uuid'], fields={}, expected={}, expected_profile_sha256=None,
                  material_profile=recipe('0.035'), profile_context=dict(printer_model='P2S',
                  nozzle_diameter='0.8', flow_type='high_flow'))
    save = dict(changes=[change], request_key='publish', confirmed=True, response='ack',
                revision=result['revision'], concurrency='fields')
    assert (await publish.post(Request(MANAGER, save), 'native_apply'))[0] == 409
    change['family_review'] = dict(uuid=key, members=[a['uuid'], b['uuid']])
    status, result = await publish.post(Request(MANAGER, save), 'native_apply')
    assert status == 200, result
    assert store.snapshot()['spools'][2]['material_profile_variants']['P2S|0.8|high_flow'] == recipe('0.035')
    print('Registered HA views OK')


class FamilyViews(unittest.TestCase):
    def test_registered_views(self):
        with patch.dict(sys.modules), tempfile.TemporaryDirectory() as tmp:
            asyncio.run(run(Path(tmp)))


if __name__ == '__main__':
    unittest.main()
