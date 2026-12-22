"""Read small workspace projections without building the native ledger export."""

from .native_graph import table_rows
from .filament_properties import read_filament_catalog
from .order_details_storage import due_dates
from .order_reminders import DEFAULT_SCHEDULE, SCHEDULE_KEY, read_setting


def workspace(store, query, include_published_profiles=False):
    view = query.get('view')
    if set(query) - {'view'} or view not in ('rolls', 'slots', 'orders', 'customers', 'costs', 'prints', 'history', 'sync'):
        raise ValueError('Unknown workspace view')
    if view in ('prints', 'history', 'sync'):
        return store.management_snapshot(include_published_profiles)
    with store.connection() as db:
        db.execute('BEGIN')
        if view in ('rolls', 'slots'):
            data = store.snapshot(db, workspace_stock=True)
            catalog = read_filament_catalog(db)
            data['filament_properties'] = catalog['rolls']
            data['filament_property_labels'] = catalog['choices']
            data['profile_catalog'] = store.settings.get('profile_catalog', [])
            if include_published_profiles and view == 'rolls':
                from .profiles import published_profiles
                data['published_material_profiles'] = published_profiles(db)
        else:
            customers, orders = table_rows(db, 'customers'), table_rows(db, 'customer_orders')
            dates = due_dates(db)
            data = {'revision': store._revision(db), 'customers': customers,
                    'orders': [dict(order, due_date=dates.get(order['id'])) for order in orders],
                    'order_reminder_schedule': read_setting(db, SCHEDULE_KEY, DEFAULT_SCHEDULE)}
    recovery = getattr(store, 'restart_recovery', None)
    data['restart_reviews'] = recovery.reviews() if recovery is not None else []
    return data
