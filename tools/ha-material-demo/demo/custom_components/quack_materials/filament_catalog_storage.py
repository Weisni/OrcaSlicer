"""Relational filament properties, ordered palettes and consumption groups."""
from .bridge_records import read_record
from .typed_records import delete_record, get_record, put_record


SCHEMA = {
    'filament_catalog': """CREATE TABLE filament_catalog(
        catalog_id INTEGER PRIMARY KEY CHECK(catalog_id=1), revision INTEGER NOT NULL
    ) STRICT""",
    'filament_traits': """CREATE TABLE filament_traits(
        roll_id TEXT PRIMARY KEY, color_type TEXT, finish TEXT, effect TEXT, filler TEXT,
        product_variant TEXT, product_variant_name TEXT, has_palette INTEGER NOT NULL
    ) STRICT""",
    'filament_palette': """CREATE TABLE filament_palette(
        roll_id TEXT NOT NULL REFERENCES filament_traits(roll_id) ON DELETE CASCADE,
        position INTEGER NOT NULL, color TEXT NOT NULL, PRIMARY KEY(roll_id,position)
    ) STRICT""",
    'filament_choice_fields': 'CREATE TABLE filament_choice_fields(field TEXT PRIMARY KEY) STRICT',
    'filament_choices': """CREATE TABLE filament_choices(
        field TEXT NOT NULL REFERENCES filament_choice_fields(field) ON DELETE CASCADE,
        choice_id TEXT NOT NULL, label TEXT NOT NULL, PRIMARY KEY(field,choice_id)
    ) STRICT""",
    'consumption_group_sets': """CREATE TABLE consumption_group_sets(
        set_id INTEGER PRIMARY KEY CHECK(set_id=1),revision INTEGER NOT NULL,default_families_version INTEGER
    ) STRICT""",
    'consumption_groups': """CREATE TABLE consumption_groups(
        group_id TEXT PRIMARY KEY,position INTEGER NOT NULL,kind TEXT NOT NULL,name TEXT NOT NULL,
        color TEXT NOT NULL,enabled INTEGER NOT NULL,use_default INTEGER,has_exclusions INTEGER NOT NULL,
        hue_from INTEGER,hue_to INTEGER,light_from INTEGER,light_to INTEGER
    ) STRICT""",
    'consumption_group_members': """CREATE TABLE consumption_group_members(
        group_id TEXT NOT NULL REFERENCES consumption_groups(group_id) ON DELETE CASCADE,
        excluded INTEGER NOT NULL CHECK(excluded IN (0,1)), position INTEGER NOT NULL, roll_id TEXT NOT NULL,
        PRIMARY KEY(group_id,excluded,position)
    ) STRICT""",
}
TRAITS = ('color_type','finish','effect','filler','product_variant','product_variant_name')
RANGE_FIELDS = ('hue_from','hue_to','light_from','light_to')


def load_catalog(db):
    row = db.execute('SELECT revision FROM filament_catalog WHERE catalog_id=1').fetchone()
    if not row:
        return {'schema':1,'revision':0,'rolls':{},'custom':{}}
    rolls = {}
    for roll in db.execute('SELECT * FROM filament_traits ORDER BY rowid'):
        ident = roll['roll_id']
        item = {key: roll[key] for key in TRAITS if roll[key] is not None}
        item.update(get_record(db, 'filament_trait_extensions', ident, {}))
        if roll['has_palette']:
            item['palette'] = []
        rolls[ident] = item
    for ident, color in db.execute('SELECT roll_id,color FROM filament_palette ORDER BY position'):
        rolls[ident]['palette'].append(color)
    custom = {field:{} for (field,) in db.execute('SELECT field FROM filament_choice_fields')}
    for field, ident, label in db.execute('SELECT field,choice_id,label FROM filament_choices'):
        custom[field][ident] = label
    return {'schema':1,'revision':row['revision'],'rolls':rolls,'custom':custom}


def save_catalog(db, data):
    db.execute('INSERT OR REPLACE INTO filament_catalog VALUES (1,?)', (data['revision'],))
    for (ident,) in db.execute('SELECT roll_id FROM filament_traits').fetchall():
        delete_record(db, 'filament_trait_extensions', ident)
    db.execute('DELETE FROM filament_traits')
    for ident, row in data['rolls'].items():
        db.execute('INSERT INTO filament_traits VALUES (?,?,?,?,?,?,?,?)',
                   (ident, *(row.get(field) for field in TRAITS), 'palette' in row))
        db.executemany('INSERT INTO filament_palette VALUES (?,?,?)',
                       ((ident, position, color) for position,color in enumerate(row.get('palette', ()))))
        extras = {key:value for key,value in row.items() if key != 'palette' and (key not in TRAITS or value is None)}
        if extras:
            put_record(db, 'filament_trait_extensions', ident, extras)
    db.execute('DELETE FROM filament_choice_fields')
    for field, labels in data['custom'].items():
        db.execute('INSERT INTO filament_choice_fields VALUES (?)', (field,))
        db.executemany('INSERT INTO filament_choices VALUES (?,?,?)', ((field, ident, label) for ident,label in labels.items()))


def load_groups(db):
    header = db.execute('SELECT revision,default_families_version FROM consumption_group_sets WHERE set_id=1').fetchone()
    if not header:
        return {'revision':0,'groups':[]}
    settings = {'revision': header['revision'], 'groups': []}
    if header['default_families_version'] is not None:
        settings['default_families_version'] = header['default_families_version']
    members = {}
    for group_id, excluded, roll in db.execute('SELECT group_id,excluded,roll_id FROM consumption_group_members ORDER BY position'):
        members.setdefault((group_id,excluded), []).append(roll)
    for row in db.execute('SELECT * FROM consumption_groups ORDER BY position'):
        ident = row['group_id']
        group = {field: row[field] for field in ('kind','name','color')}
        group.update(id=ident, enabled=bool(row['enabled']), rolls=members.get((ident,0), []),
                     range={field: row[field] for field in RANGE_FIELDS} if row['hue_from'] is not None else None)
        if row['use_default'] is not None:
            group['use_default'] = bool(row['use_default'])
        if row['has_exclusions']:
            group['excluded_rolls'] = members.get((ident,1), [])
        settings['groups'].append(group)
    return settings


def save_groups(db, data):
    db.execute('INSERT OR REPLACE INTO consumption_group_sets VALUES (1,?,?)',
               (data['revision'],data.get('default_families_version')))
    db.execute('DELETE FROM consumption_groups')
    for position, group in enumerate(data['groups']):
        ident = group['id']
        color_range = group['range'] or {}
        db.execute('INSERT INTO consumption_groups VALUES (?,?,?,?,?,?,?,?,?,?,?,?)',
                   (ident, position, *(group[field] for field in ('kind','name','color','enabled')),
                    group.get('use_default'), 'excluded_rolls' in group, *(color_range.get(field) for field in RANGE_FIELDS)))
        db.executemany('INSERT INTO consumption_group_members VALUES (?,?,?,?)', (
            (ident,excluded,index,roll) for excluded, rolls in enumerate((group['rolls'],group.get('excluded_rolls', ())))
            for index,roll in enumerate(rolls)))


def migrate_filament_catalog(db):
    for sql in SCHEMA.values():
        db.execute(sql.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))
    for key,scope,load,save in (('filament-properties','filament_properties',load_catalog,save_catalog),
                                ('consumption-grouping','consumption_grouping',load_groups,save_groups)):
        legacy = read_record(db, key)
        if legacy is not None:
            if key == 'filament-properties' and 'custom' not in legacy:
                # Older catalog writers omitted the optional custom-choice map.
                legacy = dict(legacy, custom={})
            save(db, legacy)
            if load(db) != legacy:
                raise ValueError(f'Legacy filament fields require mapping: {key}')
            delete_record(db, scope, key)
            db.execute('DELETE FROM configuration_records WHERE record_key=?', (key,))
