"""Send scheduled reminders to the assigned Companion device of one account."""

import re

from .access import may_read
from .order_reminders import ORDER_NOTICE_PREFIX


async def resolve_order_reminder_service(hass, user_id, allowed):
    from homeassistant.components.mobile_app.util import get_notify_service, webhook_id_from_device_id
    from homeassistant.const import CONF_WEBHOOK_ID

    if not user_id:
        return None
    user = await hass.auth.async_get_user(user_id)
    if not may_read(user, allowed) or not user.is_active:
        return None
    broker = hass.data.get('quack_material_demo_nfc')
    device_id = broker.defaults.get(user_id) if broker is not None else None
    if not device_id:
        return None
    try:
        webhook = webhook_id_from_device_id(hass, device_id)
        if not webhook:
            return None
        entries = [entry for entry in hass.config_entries.async_entries('mobile_app')
                   if entry.data.get(CONF_WEBHOOK_ID) == webhook]
        if len(entries) != 1 or entries[0].data.get('user_id') != user_id:
            return None
        service = get_notify_service(hass, webhook)
    except KeyError:
        return None  # The mobile app integration can still be starting.
    if service and service.startswith('mobile_app_') and hass.services.has_service('notify', service):
        return service
    return None


def order_push_payload(ident, title, message):
    body = message.partition('\n\n')[0]
    body = re.sub(r'\\([\\`*_{}\[\]<>#!|])', r'\1', body)
    url = '/dashboard-filament/orders'
    if ident.startswith(ORDER_NOTICE_PREFIX):
        url += '?open_order=' + ident[len(ORDER_NOTICE_PREFIX):]
    return {'title': title, 'message': body, 'data': {'url': url, 'clickAction': url, 'tag': ident}}
