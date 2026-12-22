"""Validate and persist HA order intake details alongside the native order."""

from urllib.parse import urlsplit
from uuid import UUID

from .order_reminders import normalize_reminder, optional_date
from .order_details_storage import load_details


def order_intake_details(db, ident):
    return load_details(db, ident)


def text(value, maximum, field):
    if not isinstance(value, str) or len(value) > maximum:
        raise ValueError(f'Invalid {field}')
    return value.strip()


def order_intake_payload(request, previous=None):
    previous = previous or {}
    old_sketches = {item['id']: item.get('sketch', []) for item in previous.get('components', [])}
    rows = request.get('components', [])
    if not isinstance(rows, list) or len(rows) > 50:
        raise ValueError('Invalid order components')
    ids = set()
    components = []
    sketch = request.get('sketch', previous.get('sketch', []))
    point_count = sketch_points(sketch)
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError('Invalid order component')
        link = text(row.get('url', ''), 4096, 'component URL')
        title = text(row.get('title', ''), 256, 'component title')
        notes = text(row.get('notes', ''), 4000, 'component notes')
        drawing = row.get('sketch', old_sketches.get(row.get('id'), []))
        point_count += sketch_points(drawing)
        if point_count > 16000:
            raise ValueError('The combined sketches are too detailed')
        if not (link or title or notes or drawing):
            continue
        if link:
            if not (link.lower().startswith(('http://', 'https://'))):
                raise ValueError('Use an HTTP or HTTPS component URL')
            if any(char.isspace() or ord(char) < 32 or ord(char) == 127 for char in link) or '\\' in link:
                raise ValueError('Invalid component URL')
            parsed = urlsplit(link)
            if not parsed.hostname or parsed.username is not None or parsed.password is not None:
                raise ValueError('Invalid component URL')
            if parsed.port == 0:
                raise ValueError('Invalid component URL port')
        ident = str(UUID(text(row.get('id'), 36, 'component ID')))
        if ident in ids:
            raise ValueError('Duplicate component ID')
        ids.add(ident)
        item = {'id': ident, 'url': link, 'title': title, 'notes': notes}
        if drawing:
            item['sketch'] = drawing
        components.append(item)

    details = {'components': components, 'sketch': sketch}
    due_date = optional_date(request.get('due_date', previous.get('due_date')))
    reminder = request.get('reminder', previous.get('reminder'))
    if due_date:
        details['due_date'] = due_date
    if reminder is not None:
        details['reminder'] = normalize_reminder(reminder)
    return details


def sketch_points(sketch):
    if not isinstance(sketch, list) or len(sketch) > 100:
        raise ValueError('Invalid order sketch')
    point_count = 0
    for stroke in sketch:
        if not isinstance(stroke, list) or not stroke:
            raise ValueError('Invalid sketch stroke')
        point_count += len(stroke)
        if point_count > 8000:
            raise ValueError('Order sketch is too detailed')
        for point in stroke:
            if not isinstance(point, list) or len(point) != 2 or any(
                type(value) is not int or not 0 <= value <= maximum
                for value, maximum in zip(point, (1000, 500))
            ):
                raise ValueError('Invalid sketch point')
    return point_count


def intake_title(details, ident):
    for component in details['components']:
        if component['title']:
            return component['title']
    for component in details['components']:
        if component['url']:
            return f"Druckauftrag · {urlsplit(component['url']).hostname[:160]} · {ident[:8]}"
    return f'Druckauftrag · {ident[:8]}'
