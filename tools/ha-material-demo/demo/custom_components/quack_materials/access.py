"""Only admins and the configured identity may access selective inventory writes."""
def may_read(user,allowed):
    return bool(user and (getattr(user,'is_admin',False) or getattr(user,'id',None) in allowed))
def may_write(user,allowed,action):
    return bool(user and (getattr(user,'is_admin',False) or (action in ('native_apply','provider_apply','provider_delta','provider_job') and getattr(user,'id',None) in allowed)))

MANAGER_ACTIONS = frozenset({
    'create', 'edit', 'weigh', 'archive', 'restore', 'rainbow_preview', 'profile', 'profile_variant',
    'assign', 'customer', 'order', 'quick_order', 'order_status', 'order_reminder_schedule',
    'job_order', 'create_invoice', 'order_cost_items', 'order_paid', 'restart_confirmation',
    'reconcile_observed', 'reconcile_provider', 'set_print_status', 'edit_print_status', 'discard_provider',
    'correct_consumption',
})


def inventory_manager(user, members):
    return bool(user and getattr(user, 'is_active', False)
                and not getattr(user, 'system_generated', False) and getattr(user, 'id', None) in members)


def manage_inventory(user, settings):
    return bool(getattr(user, 'is_admin', False) or
                inventory_manager(user, settings.get('inventory_manager_users', ())))


ROLL_CREATE_FIELDS = frozenset({
    'product', 'manufacturer', 'material_type', 'material_preset', 'color',
    'nominal_mg', 'remaining_mg', 'diameter_mm', 'density_g_cm3',
    'material_price_per_kg_micros', 'revision', 'request_key',
})

ROLL_PERMISSIONS = {'create': 'create', 'edit': 'edit', 'weigh': 'weigh',
                    'archive': 'archive', 'restore': 'archive'}
_ROLL_ID_FIELDS = frozenset({'spool_uuid', 'revision', 'request_key'})
_ROLL_EDIT_FIELDS = ROLL_CREATE_FIELDS - {'remaining_mg', 'nominal_mg'} | _ROLL_ID_FIELDS | {'expected'}


def may_create_roll(user, allowed_read, allowed_create):
    """Delegate only creation, without widening the existing read or sync policy."""
    return may_read(user, allowed_read) and (
        getattr(user, 'is_admin', False) or getattr(user, 'id', None) in allowed_create)


def validate_delegated_roll(data):
    """Prevent delegated creation from persisting internal fields or implicit updates."""
    if not isinstance(data, dict) or data.keys() - ROLL_CREATE_FIELDS:
        raise ValueError('Unexpected delegated roll fields')
    validate_roll_guard(data)


def validate_roll_guard(data):
    if type(data.get('revision')) is not int or data['revision'] < 0:
        raise ValueError('A current inventory revision is required')
    key = data.get('request_key')
    if not isinstance(key, str) or not key or len(key) > 128:
        raise ValueError('A bounded request key is required')


def validate_delegated_action(action, data, can_weigh):
    if action == 'create':
        return validate_delegated_roll(data)
    fields = _ROLL_ID_FIELDS
    if action == 'edit':
        fields = _ROLL_EDIT_FIELDS | ({'nominal_mg'} if can_weigh else set())
    elif action == 'weigh':
        fields = _ROLL_ID_FIELDS | {'remaining_mg', 'stock_revision'}
    if not isinstance(data, dict) or not _ROLL_ID_FIELDS <= data.keys() <= fields:
        raise ValueError('Unexpected delegated roll fields')
    validate_roll_guard(data)
    if not isinstance(data['spool_uuid'], str) or not 1 <= len(data['spool_uuid']) <= 64:
        raise ValueError('Invalid roll UUID')
