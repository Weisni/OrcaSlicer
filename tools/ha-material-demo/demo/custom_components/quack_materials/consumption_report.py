"""Summarize booked use independently of printer reservations and estimates."""

import json
import re
from collections import Counter, defaultdict
from colorsys import rgb_to_hls, rgb_to_hsv
from datetime import datetime, timezone
from hashlib import sha256
from uuid import NAMESPACE_URL, UUID, uuid5
from zoneinfo import ZoneInfo

from .roll_metadata import roll_records
from .filament_catalog_storage import load_groups, save_groups
from .filament_properties import (PROPERTY_CHOICES, read_filament_catalog, read_filament_properties,
                                  uses_standard_color_family)
from .order_reminders import optional_date


COLOR_PATTERN = re.compile(r'#[0-9a-fA-F]{6}')
DEFAULT_SWATCHES = {'Rot': '#DD6674', 'Orange': '#F1A46B', 'Braun': '#A47B56', 'Gelb': '#EAD45E',
                    'Grün': '#78B878', 'Türkis': '#4EC0B6', 'Blau': '#679EE4', 'Violett': '#AB97EE',
                    'Rosa': '#E486BB', 'Weiß': '#F1EFEA', 'Grau': '#A0A9B3', 'Schwarz': '#444C58'}
DEFAULT_IDS = {name: str(uuid5(NAMESPACE_URL, 'quack-materials/default-color-family/' + name))
               for name in DEFAULT_SWATCHES}
ROLL_STATE_FIELDS = {'uuid', 'status', 'created_at', 'updated_at', 'weight_quality', 'remaining_mg',
                     'reserved_mg', 'available_mg', 'demo', 'preset_revision', 'profile_unresolved',
                     'material_price_per_kg_micros', 'price_currency', 'bambu_material'}


def _hex(value):
    return value.upper() if isinstance(value, str) and COLOR_PATTERN.fullmatch(value) else ''


def _identity(spool, metadata, material, color, preset):
    if not all((metadata.get('manufacturer'), metadata.get('product'), material, color)):
        return 'roll:' + spool
    description = {key: value for key, value in metadata.items() if key not in ROLL_STATE_FIELDS}
    description.update(material_type=material, color=color, material_preset=preset)
    encoded = json.dumps(description, sort_keys=True, ensure_ascii=False, separators=(',', ':')).encode()
    return 'filament:' + sha256(encoded).hexdigest()


def _roll_name(metadata, spool, material=None):
    return ' · '.join(filter(None, (metadata.get('manufacturer'), material or metadata.get('material_type'),
                                  metadata.get('product'), metadata.get('color_name')))) or spool


def _group_settings(db):
    settings = load_groups(db)
    groups = [dict(group, use_default=group.get('use_default', False), excluded_rolls=group.get('excluded_rolls', []))
              for group in settings['groups']]
    if not settings.get('default_families_version'):
        names = {group['name'].casefold() for group in groups if group['kind'] == 'family'}
        groups.extend({'id': DEFAULT_IDS[name], 'kind': 'family', 'name': name, 'color': color,
                       'rolls': [], 'excluded_rolls': [], 'range': None, 'enabled': True, 'use_default': True}
                      for name, color in DEFAULT_SWATCHES.items() if name.casefold() not in names)
    return {**settings, 'groups': groups, 'default_families_version': 1}


def _hues(color_range):
    start, end = color_range['hue_from'], color_range['hue_to']
    return set(range(start, end + 1)) if start <= end else set(range(start, 360)) | set(range(end + 1))


def _validate_group(group, known_rolls):
    fields = {'id', 'kind', 'name', 'color', 'rolls', 'range', 'enabled'}
    if not isinstance(group, dict) or set(group) - (fields | {'use_default', 'excluded_rolls'}) or not fields <= set(group):
        raise ValueError('Ungültige Gruppeneinstellungen.')
    if str(UUID(group['id'])) != group['id'] or group['kind'] not in ('manual', 'family'):
        raise ValueError('Ungültige Gruppe.')
    name = group['name'].strip()
    if not name or len(name) > 100 or not _hex(group['color']) or type(group['enabled']) is not bool:
        raise ValueError('Gib der Gruppe einen Namen und eine gültige Farbe.')
    if not isinstance(group['rolls'], list) or set(group['rolls']) - known_rolls:
        raise ValueError('Mindestens eine Rolle ist unbekannt. Lade die Gruppeneinstellungen neu.')
    excluded = group.get('excluded_rolls', [])
    if (not isinstance(excluded, list) or set(excluded) - known_rolls
            or (excluded and group['kind'] != 'family') or set(excluded).intersection(group['rolls'])):
        raise ValueError('Ungültige ausgeschlossene Rollen.')
    color_range = group['range']
    use_default = group.get('use_default', False)
    if type(use_default) is not bool or (use_default and (group['id'] not in DEFAULT_IDS.values()
                                                          or group['kind'] != 'family' or color_range is not None)):
        raise ValueError('Ungültige Standardregel.')
    if color_range is not None:
        bounds = {'hue_from': 359, 'hue_to': 359, 'light_from': 100, 'light_to': 100}
        if (group['kind'] != 'family' or set(color_range) != set(bounds)
                or any(type(color_range[key]) is not int or not 0 <= color_range[key] <= end
                       for key, end in bounds.items()) or color_range['light_from'] > color_range['light_to']):
            raise ValueError('Ungültiger Farbton- oder Helligkeitsbereich.')
    if not group['rolls'] and color_range is None and not use_default:
        raise ValueError('Wähle mindestens eine Rolle oder einen Farbbereich.')
    return dict(group, name=name, color=_hex(group['color']), rolls=sorted(set(group['rolls'])),
                use_default=use_default, excluded_rolls=sorted(set(excluded)))


def _check_group_overlap(group, others):
    if not group['enabled']:
        return
    for other in others:
        if not other['enabled'] or other['kind'] != group['kind']:
            continue
        if other['name'].casefold() == group['name'].casefold():
            raise ValueError('Dieser Gruppenname ist schon vergeben.')
        if set(other['rolls']).intersection(group['rolls']):
            raise ValueError(f'Eine Rolle ist bereits „{other["name"]}“ zugeordnet.')
        left, right = group['range'], other['range']
        if (left and right and _hues(left) & _hues(right)
                and max(left['light_from'], right['light_from']) <= min(left['light_to'], right['light_to'])):
            raise ValueError(f'Der Farbbereich überschneidet sich mit „{other["name"]}“.')


def manage_consumption_groups(store, payload=None):
    from .store import Conflict

    with store.connection() as db:
        db.execute('BEGIN' if payload is None else 'BEGIN IMMEDIATE')
        settings = _group_settings(db)
        properties = read_filament_properties(db)
        rolls = {ident: meta for ident, _, meta in roll_records(db)}
        for row in db.execute("SELECT DISTINCT spool_uuid FROM job_consumed_material"):
            rolls.setdefault(row[0], {'status': 'historical'})
        if payload is not None:
            if (not isinstance(payload, dict) or set(payload) not in ({'revision', 'group'}, {'revision', 'delete'})
                    or type(payload['revision']) is not int):
                raise ValueError('Ungültige Gruppeneinstellungen.')
            if 'group' in payload:
                group = _validate_group(payload['group'], set(rolls))
                ident = group['id']
            else:
                ident, group = payload['delete'], None
                if not isinstance(ident, str) or str(UUID(ident)) != ident:
                    raise ValueError('Ungültige Gruppe.')
            current = next((item for item in settings['groups'] if item['id'] == ident), None)
            if current != group:
                if payload['revision'] != settings['revision']:
                    raise Conflict('Die Gruppen wurden geändert. Schließe den Dialog und öffne ihn erneut.')
                others = [item for item in settings['groups'] if item['id'] != ident]
                if group is not None:
                    _check_group_overlap(group, others)
                    others.append(group)
                settings.update(revision=settings['revision'] + 1, groups=others)
                save_groups(db, settings)
    result = {**settings, 'default_ids': list(DEFAULT_IDS.values()),
                'rolls': sorted(({'id': ident, 'name': _roll_name(meta, ident),
                                'color': _hex(meta.get('color')), 'status': meta.get('status'),
                                'color_type': properties.get(ident, {}).get('color_type', 'unknown'),
                                'standard_color_family': uses_standard_color_family(properties.get(ident, {}))}
                               for ident, meta in rolls.items()), key=lambda roll: (roll['name'].casefold(), roll['id']))}
    if payload is None:
        booked = consumption_report(store, {})['rows']
        result['automatic_rolls'] = _automatic_rolls(settings['groups'], result['rolls'], booked)
    return result


def _selected_values(query, key):
    values = query.getall(key, ()) if hasattr(query, 'getall') else (query.get(key),)
    return {value for value in values if value}


def _range_family(color, ranges):
    if not color or not ranges:
        return None
    hue, light, saturation = rgb_to_hls(*(int(color[i:i + 2], 16) / 255 for i in (1, 3, 5)))
    if saturation == 0:
        return None
    hue, light = round(hue * 360) % 360, round(light * 100)
    return next((group for group, hues in ranges if hue in hues
                 and group['range']['light_from'] <= light <= group['range']['light_to']), None)


def _default_family_id(color):
    if not color:
        return None
    rgb = [int(color[i:i + 2], 16) for i in (1, 3, 5)]
    high = max(rgb)
    if high - min(rgb) < 22:
        return DEFAULT_IDS['Weiß' if high > 219 else 'Schwarz' if high < 51 else 'Grau']
    hue = rgb_to_hsv(*(value / 255 for value in rgb))[0] * 360
    if hue < 17 or hue >= 343 or (hue >= 327 and high < 165):
        return DEFAULT_IDS['Rot']
    if hue < 46:
        return DEFAULT_IDS['Braun' if high < 165 else 'Orange']
    for boundary, family in ((70, 'Gelb'), (163, 'Grün'), (197, 'Türkis'), (255, 'Blau'), (300, 'Violett')):
        if hue < boundary:
            return DEFAULT_IDS[family]
    return DEFAULT_IDS['Rosa']


def _family_rules(groups):
    families = [group for group in groups if group['kind'] == 'family' and group['enabled']]
    return ({roll: group for group in families for roll in group['rolls']},
            [(group, _hues(group['range'])) for group in families if group['range']],
            {group['id']: group for group in families if group['use_default']},
            {group['id']: set(group['excluded_rolls']) for group in families if group['excluded_rolls']})


def _automatic_family(spool, color, ranges, defaults, exclusions, standard=True):
    ranged = _range_family(color, ranges)
    default = defaults.get(_default_family_id(color)) if standard else None
    for family in (ranged, default):
        if family and spool not in exclusions.get(family['id'], ()):
            return family
    return None


def _automatic_rolls(groups, rolls, bookings):
    explicit, ranges, defaults, exclusions = _family_rules(groups)
    colors = {(roll['id'], roll['color'], roll['standard_color_family'])
              for roll in rolls if roll['color'] and roll['color_type'] != 'gradient'}
    colors.update((row['roll'], row['color'], row['standard_color_family'])
                  for row in bookings if row['color'] and row['color_type'] != 'gradient')
    included = defaultdict(set)
    for spool, color, standard in colors:
        if spool in explicit:
            continue
        for blocked in ({}, exclusions):
            family = _automatic_family(spool, color, ranges, defaults, blocked, standard)
            if family:
                included[family['id']].add(spool)
    return {ident: sorted(members) for ident, members in included.items()}


def _day(value, zone):
    try:
        moment = datetime.fromisoformat(value)
        return (moment if moment.tzinfo else moment.replace(tzinfo=timezone.utc)).astimezone(zone).date().isoformat()
    except (ValueError, TypeError):
        return ''


def consumption_report(store, query):
    filter_keys = ('color', 'family', 'palette', 'material', 'roll', 'quality', *PROPERTY_CHOICES)
    if set(query) - {'from', 'to', *filter_keys}:
        raise ValueError('Invalid consumption filter')
    filters = {key: _selected_values(query, key) for key in filter_keys}
    if filters['quality'] - {'measured', 'estimated', 'unknown'}:
        raise ValueError('Invalid consumption quality')
    first, last = optional_date(query.get('from')), optional_date(query.get('to'))
    if first and last and first > last:
        raise ValueError('Consumption period ends before it starts')
    zone_name = store.settings.get('restart_timezone', 'UTC')
    zone = timezone.utc if zone_name == 'UTC' else ZoneInfo(zone_name)

    with store.connection() as db:
        db.execute('BEGIN')
        groups = [group for group in _group_settings(db)['groups'] if group['enabled']]
        catalog = read_filament_catalog(db)
        properties = catalog['rolls']
        orders = dict(db.execute('SELECT id,title FROM native_customer_orders'))
        native_jobs = {row['id']: dict(row) for row in db.execute(
            'SELECT id,customer_order_id,completed_at FROM native_print_jobs')}
        native_allocations = defaultdict(list)
        for allocation in db.execute('SELECT job_id,spool_id,color_hex,material_type,filament_preset_id FROM native_allocations'):
            native_allocations[allocation['job_id'], allocation['spool_id']].append(dict(allocation))
        rolls = {ident: meta for ident, _, meta in roll_records(db)}
        booked = defaultdict(Counter)
        booked_at = {}
        for job, roll, size, created_at in db.execute(
                "SELECT job_id,spool_id,delta_mg,created_at FROM native_stock_events "
                "WHERE event_type='consumption' AND job_id IS NOT NULL AND spool_id IS NOT NULL AND delta_mg<0"):
            booked[job][roll] -= size
            day = _day(created_at, zone)
            if day:
                booked_at[job] = min(booked_at.get(job, day), day)
        for event in db.execute("SELECT created_at, subject_uuid AS uuid FROM events "
                                "WHERE kind='job_settlement' ORDER BY id"):
            day = _day(event['created_at'], zone)
            if day:
                ident = event['uuid']
                booked_at[ident] = min(booked_at.get(ident, day), day)
        records = db.execute('SELECT j.uuid,j.name,j.state,j.updated_at,l.order_uuid '
                             'FROM jobs j LEFT JOIN joblinks l ON l.job_uuid=j.uuid').fetchall()
        recorded_allocations = defaultdict(list)
        for entry in db.execute('SELECT job_uuid,spool_uuid,color,material_preset FROM job_allocations'):
            recorded_allocations[entry['job_uuid'], entry['spool_uuid']].append(entry)
        settlements = {row['job_uuid']: {'quality':row['quality'],'consumption':{}}
                       for row in db.execute('SELECT job_uuid,quality FROM job_settlements')}
        for row in db.execute('SELECT job_uuid,spool_uuid,weight_mg FROM job_consumed_material'):
            settlements[row['job_uuid']]['consumption'][row['spool_uuid']] = row['weight_mg']

    manual_rolls = {roll: group for group in groups if group['kind'] == 'manual' for roll in group['rolls']}
    explicit_families, ranges, defaults, exclusions = _family_rules(groups)
    rows = []
    unknown_jobs = set()
    unplaced_jobs = set(booked) - {record['uuid'] for record in records}
    for record in records:
        ident = record['uuid']
        settlement = settlements.get(ident, {})
        native_job = native_jobs.get(ident, {})
        order = record['order_uuid'] or native_job.get('customer_order_id')
        day = booked_at.get(ident) or _day(native_job.get('completed_at') or record['updated_at'], zone)
        # An empty historical settlement is not evidence that no material was used.
        consumption = settlement.get('consumption') or booked.get(ident, {})
        amounts = [(spool, amount) for spool, amount in consumption.items()
                   if type(amount) is int and amount >= 0]
        if not day:
            if amounts or record['state'] in ('completed', 'failed', 'needs_review', 'cancelled'):
                unplaced_jobs.add(ident)
            continue
        if (first and day < first) or (last and day > last):
            continue
        if not amounts:
            if record['state'] in ('completed', 'failed', 'needs_review', 'cancelled'):
                unknown_jobs.add(ident)
            continue
        quality = settlement.get('quality')
        quality = quality if quality in ('measured', 'estimated') else 'unknown'
        for spool, amount in amounts:
            native = native_allocations[ident, spool]
            meta = rolls.get(spool, {})
            recorded_colors = {_hex(item.get('color_hex')) for item in native} - {''}
            if not recorded_colors:
                recorded_colors = {_hex(item['color']) for item in recorded_allocations[ident, spool]} - {''}
            color = next(iter(recorded_colors)) if len(recorded_colors) == 1 else ''
            materials = {item.get('material_type') for item in native if item.get('material_type')}
            material = next(iter(materials)) if len(materials) == 1 else (meta.get('material_type') or '')
            presets = {item.get('filament_preset_id') for item in native if item.get('filament_preset_id')}
            if not presets:
                presets = {item['material_preset'] for item in recorded_allocations[ident, spool] if item['material_preset']}
            preset = next(iter(presets)) if len(presets) == 1 else meta.get('material_preset')
            if not recorded_colors:
                color = _hex(meta.get('color'))
            ambiguous = max(len(recorded_colors), len(materials), len(presets)) > 1
            filament = 'roll:' + spool if ambiguous else _identity(spool, meta, material, color, preset)
            traits = properties.get(spool, {})
            variant = traits.get('product_variant')
            if variant and not ambiguous:
                filament = 'variant:' + variant
            descriptors = {key: traits.get(key, 'unknown') for key in PROPERTY_CHOICES}
            palette = [value for value in map(_hex, traits.get('palette', ())) if value]
            family = explicit_families.get(spool)
            standard = uses_standard_color_family(traits)
            if not family and descriptors['color_type'] != 'gradient':
                family = _automatic_family(spool, color, ranges, defaults, exclusions, standard)
            manual = manual_rolls.get(spool)
            rows.append({'job': ident, 'name': record['name'], 'order': order, 'order_title': orders.get(order),
                         'roll': spool, 'roll_name': _roll_name(meta, spool, material), 'roll_status': meta.get('status'),
                         'filament': filament, 'preset': preset, 'day': day, 'date_inferred': ident not in booked_at,
                         'mg': amount, 'color': color, 'family': family['id'] if family else '',
                         'manual': manual['id'] if manual else '', 'material': material, 'material_inferred': not bool(materials),
                         'variant_label': traits.get('product_variant_name') if variant and not ambiguous else None,
                         'palette': palette, 'standard_color_family': standard, **descriptors,
                         'quality': quality})

    choices = {'color': sorted({row['color'] for row in rows if row['color'] and row['color_type'] != 'gradient'}),
               'families': sorted((group['id'], group['name']) for group in groups if group['kind'] == 'family'),
               'palette': sorted({color for row in rows for color in row['palette']}),
               'material': sorted({row['material'] for row in rows if row['material']}),
               'roll': sorted({(row['roll'], f'{row["roll_name"]} · {row["roll"][-8:]}') for row in rows})}
    for key, labels in catalog['choices'].items():
        seen = {row[key] for row in rows}
        choices[key] = [(value, label) for value, label in labels.items() if value in seen]
    selected = [row for row in rows
                if (not (filters['color'] or filters['family'] or filters['palette'])
                    or (row['color_type'] != 'gradient' and row['color'] in filters['color'])
                    or row['family'] in filters['family'] or filters['palette'].intersection(row['palette']))
                and all(not filters[key] or row[key] in filters[key] for key in ('material', 'roll', 'quality', *PROPERTY_CHOICES))]
    selected.sort(key=lambda row: (row['day'], row['name'], row['job']), reverse=True)
    days = Counter()
    for row in selected:
        days[row['day']] += row['mg']
    group_names = {group['id']: {'name': group['name'], 'color': group['color']} for group in groups}
    return {'rows': selected, 'filters': choices, 'groups': group_names, 'days': sorted(days.items()), 'total_mg': sum(days.values()),
            'print_count': len({row['job'] for row in selected}),
            'order_count': len({row['order'] for row in selected if row['order']}),
            'unknown_print_count': len(unknown_jobs), 'undated_print_count': len(unplaced_jobs),
            'can_identify_purge': False}
