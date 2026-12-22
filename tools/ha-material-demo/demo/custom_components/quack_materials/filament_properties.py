"""Manage descriptive filament data separately from stock and slicer profiles."""

import json
from .filament_catalog_storage import load_catalog, save_catalog
from unicodedata import normalize
from uuid import uuid4


PROPERTY_CHOICES = {
    'color_type': {'solid': 'Einfarbig', 'gradient': 'Mehrfarbig · Verlauf', 'unknown': 'Unbekannt'},
    'finish': {'matte': 'Matt', 'glossy': 'Glänzend', 'unknown': 'Unbekannt'},
    'effect': {'glitter': 'Glitzer', 'wood_look': 'Holzoptik', 'copper_look': 'Kupferoptik', 'unknown': 'Unbekannt'},
    'filler': {'wood_fiber': 'Holzfaser', 'copper_filled': 'Metallgefüllt · Kupfer',
               'unfilled': 'Ohne Füllstoff', 'unknown': 'Unbekannt'},
}
EDITABLE_FIELDS = ('finish', 'effect', 'filler')


def _read_state(db):
    return load_catalog(db)


def read_filament_catalog(db):
    data = _read_state(db)
    choices = {field: {**defaults, **data['custom'].get(field, {})} for field, defaults in PROPERTY_CHOICES.items()}
    return {**data, 'choices': choices}


def read_filament_properties(db):
    return _read_state(db)['rolls']


def uses_standard_color_family(traits):
    return traits.get('color_type') != 'gradient' and traits.get('filler', 'unknown') in ('unknown', 'unfilled')


def _save_choice(data, field, ident, name):
    if field not in EDITABLE_FIELDS or not isinstance(name, str):
        raise ValueError('Ungültige Eigenschaft.')
    name = normalize('NFC', ' '.join(name.split()))
    if not name or len(name) > 80:
        raise ValueError('Gib eine Bezeichnung mit höchstens 80 Zeichen ein.')
    custom = data['custom'].setdefault(field, {})
    if ident and ident not in custom:
        raise ValueError('Der Wert ist unbekannt oder gehört zu den Vorgaben.')
    for key, label in {**PROPERTY_CHOICES[field], **custom}.items():
        if key != ident and label.casefold() == name.casefold():
            if not ident:
                return key
            raise ValueError('Diese Bezeichnung ist bereits vorhanden.')
    ident = ident or ('custom-' + str(uuid4()))
    custom[ident] = name
    return ident


def _save_roll(db, data, payload):
    ident, values, names = payload['roll'], payload['values'], payload['new_values']
    if (not isinstance(ident, str) or not db.execute('SELECT 1 FROM spool_state WHERE uuid=?', (ident,)).fetchone()
            or not isinstance(values, dict) or set(values) != set(PROPERTY_CHOICES)
            or not isinstance(names, dict) or set(names) - set(EDITABLE_FIELDS)):
        raise ValueError('Ungültige Rolleneigenschaften.')
    previous = data['rolls'].get(ident, {})
    traits = {field: value for field, value in previous.items() if field not in PROPERTY_CHOICES}
    for field in PROPERTY_CHOICES:
        value = _save_choice(data, field, '', names[field]) if field in names else values[field]
        if not isinstance(value, str) or (value not in PROPERTY_CHOICES[field] and value not in data['custom'].get(field, {})):
            raise ValueError('Wähle einen gültigen Eigenschaftswert.')
        if value != 'unknown':
            traits[field] = value
    data['rolls'][ident] = traits


def manage_filament_properties(store, payload=None):
    from .store import Conflict

    with store.connection() as db:
        if payload is None:
            return read_filament_catalog(db)
        db.execute('BEGIN IMMEDIATE')
        data = _read_state(db)
        previous = json.dumps(data, sort_keys=True)
        if not isinstance(payload, dict) or type(payload.get('revision')) is not int:
            raise ValueError('Ungültige Revision der Materialeigenschaften.')
        if data['revision'] != payload['revision']:
            raise Conflict('Die Materialeigenschaften wurden geändert. Öffne den Dialog erneut.')
        action = payload.get('action')
        common = {'action', 'revision'}
        if action == 'save-roll' and set(payload) == common | {'roll', 'values', 'new_values'}:
            _save_roll(db, data, payload)
        elif action == 'save-choice' and set(payload) == common | {'field', 'id', 'name'}:
            _save_choice(data, payload['field'], payload['id'], payload['name'])
        elif action == 'delete-choice' and set(payload) == common | {'field', 'id'}:
            field, ident = payload['field'], payload['id']
            if field not in EDITABLE_FIELDS or ident not in data['custom'].get(field, {}):
                raise ValueError('Der eigene Wert ist unbekannt.')
            if any(traits.get(field) == ident for traits in data['rolls'].values()):
                raise ValueError('Entferne den Wert zuerst von den zugeordneten Rollen.')
            del data['custom'][field][ident]
        else:
            raise ValueError('Ungültige Änderung der Materialeigenschaften.')
        if json.dumps(data, sort_keys=True) != previous:
            data['revision'] += 1
            save_catalog(db, data)
        return read_filament_catalog(db)
