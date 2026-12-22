"""Compare and update the status of one order, preserving all other fields."""

import json
from uuid import UUID

from .receipt_storage import insert_receipt, read_receipt
from .native_graph import load_graph, save_graph
from .native_bridge import stamp
from .receipts import canonical_request, digest, matches


STATUSES = ('draft', 'active', 'completed', 'cancelled')


def read_order_status(store, query):
    if set(query) != {'uuid'}:
        raise ValueError('Select an order')
    ident = str(UUID(query['uuid']))
    with store.connection() as db:
        result = db.execute("SELECT status, archived FROM native_customer_orders WHERE id=?", (ident,)).fetchone()
    if result is None:
        raise ValueError('Unknown order')
    return dict(result)


def save_order_status(store, request):
    from .store import Conflict

    if set(request) != {'uuid', 'request_key', 'expected_status', 'status'}:
        raise ValueError('Invalid order status request')
    ident = str(UUID(request['uuid']))
    key = request['request_key']
    expected, desired = request['expected_status'], request['status']
    if not isinstance(key, str) or not 1 <= len(key) <= 128 or expected not in STATUSES or desired not in STATUSES:
        raise ValueError('Invalid order status request')
    fingerprint = canonical_request('order_status', request)
    with store.connection() as db:
        db.execute('BEGIN IMMEDIATE')
        prior = read_receipt(db, key)
        if prior:
            if not matches(prior['payload'], fingerprint):
                raise Conflict('Request key reused for another order status')
            return prior['result']
        bridge = load_graph(db)
        bundle = bridge
        record = next((order for order in bundle['tables']['customer_orders'] if order['id'] == ident), None) if bundle else None
        if record is None:
            raise ValueError('Unknown order')
        current = record['status']
        if current != desired:
            if record.get('archived') or current != expected:
                raise Conflict('Der Auftrag wurde zwischenzeitlich anders geändert. Prüfe den aktuellen Status.')
            record.update(status=desired, updated_at=stamp())
            save_graph(db, bundle)
            store.event(db, 'order_status', {'uuid': ident, 'before': current, 'after': desired})
        result = {'uuid': ident, 'status': desired, 'revision': store._revision(db)}
        insert_receipt(db, key, digest(fingerprint), result)
        return result
