"""Typed roll masters and ordered rainbow stops."""
import json

from .rainbow import validate_preview


FIELDS = {
    'product': 'TEXT', 'manufacturer': 'TEXT', 'material_type': 'TEXT', 'color': 'TEXT',
    'material_preset': 'TEXT', 'preset_revision': 'TEXT', 'bambu_material': 'TEXT',
    'weight_quality': 'TEXT', 'status': 'TEXT', 'created_at': 'TEXT', 'updated_at': 'TEXT',
    'notes': 'TEXT', 'nominal_mg': 'INTEGER', 'material_price_per_kg_micros': 'INTEGER',
    'warning_value': 'INTEGER', 'warning_mode': 'TEXT', 'price_currency': 'TEXT',
    'diameter_mm': 'REAL', 'density_g_cm3': 'REAL', 'demo': 'INTEGER', 'profile_unresolved': 'INTEGER',
    'legacy_preset_id': 'TEXT',
}
BOOLEAN_FIELDS = {'demo', 'profile_unresolved'}
PREVIEW_BIT = 1 << (len(FIELDS) - 1)
FIELD_BITS = {field: 1 << bit for bit, field in enumerate(FIELDS)}
FIELD_BITS['legacy_preset_id'] = PREVIEW_BIT << 1


def roll_records(db):
    colors = {}
    for row in db.execute('SELECT spool_uuid, color FROM roll_rainbow_colors ORDER BY spool_uuid, position'):
        colors.setdefault(row['spool_uuid'], []).append(row['color'])
    result = []
    columns = ','.join('m.' + field for field in FIELD_BITS)
    rows = db.execute(f'''SELECT s.uuid, s.remaining_mg, m.present, m.rainbow_spacing, m.rainbow_grams, {columns}
                          FROM spools s JOIN roll_metadata m ON m.spool_uuid=s.uuid ORDER BY s.rowid''')
    for ident, remaining, present, spacing, grams, *values in rows:
        metadata = {name: value for (name, bit), value in zip(FIELD_BITS.items(), values) if present & bit}
        for field in BOOLEAN_FIELDS & metadata.keys():
            if metadata[field] is not None:
                metadata[field] = bool(metadata[field])
        if present & PREVIEW_BIT:
            metadata['rainbow_preview'] = (dict(colors=colors.get(ident, []), spacing=spacing,
                grams=bool(grams)) if spacing is not None else None)
        metadata['uuid'] = ident
        result.append((ident, remaining, metadata))
    return result


def save_roll(db, ident, metadata, *, amount=None):
    unknown = metadata.keys() - FIELDS.keys() - {'uuid', 'rainbow_preview'}
    if unknown:
        raise ValueError(f'Unmapped roll metadata fields: {", ".join(sorted(unknown))}')
    if metadata.get('uuid') != ident:
        raise ValueError('Roll metadata UUID differs from its stored identity')
    preview = validate_preview(metadata.get('rainbow_preview'))
    present = sum(bit for field, bit in FIELD_BITS.items() if field in metadata)
    if 'rainbow_preview' in metadata:
        present |= PREVIEW_BIT
    columns = ('present', *FIELDS, 'rainbow_spacing', 'rainbow_grams')
    values = (present, *(metadata.get(field) for field in FIELDS),
              preview['spacing'] if preview else None, preview['grams'] if preview else None)
    if 'material_type' in metadata:
        from .profiles import material_family
        from .store import Conflict
        previous = db.execute("SELECT material_type FROM roll_metadata WHERE spool_uuid=?", (ident,)).fetchone()
        if previous and material_family(previous[0]) != material_family(metadata['material_type']):
            from .profile_families import family, members
            if len(members(db, family(db, ident))) > 1:
                raise Conflict('Detach this roll before changing its shared material type')
    if amount is not None:
        db.execute("""INSERT INTO spools VALUES (?, ?) ON CONFLICT(uuid)
            DO UPDATE SET remaining_mg=excluded.remaining_mg""", (ident, amount))
        from .profile_families import ensure_member
        ensure_member(db, ident)
    db.execute(f"""INSERT INTO roll_metadata (spool_uuid,{','.join(columns)})
        VALUES ({','.join('?' for _ in range(1 + len(columns)))}) ON CONFLICT(spool_uuid)
        DO UPDATE SET {','.join(f'{name}=excluded.{name}' for name in columns)}""", (ident, *values))
    colors = tuple(preview['colors']) if preview else ()
    old = tuple(row[0] for row in db.execute(
        'SELECT color FROM roll_rainbow_colors WHERE spool_uuid=? ORDER BY position', (ident,)))
    if old != colors:
        db.execute('DELETE FROM roll_rainbow_colors WHERE spool_uuid=?', (ident,))
        db.executemany('INSERT INTO roll_rainbow_colors VALUES (?,?,?)',
                       ((ident, position, color) for position, color in enumerate(colors)))


def migrate_rolls(db):
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='roll_metadata'").fetchone():
        if 'legacy_preset_id' not in {row['name'] for row in db.execute('PRAGMA table_info(roll_metadata)')}:
            db.execute('ALTER TABLE roll_metadata ADD COLUMN legacy_preset_id TEXT')
            db.execute('DROP VIEW spool_state')
            create_roll_view(db)
        return
    db.execute("""CREATE TABLE roll_metadata (
        spool_uuid TEXT PRIMARY KEY REFERENCES spools(uuid), present INTEGER NOT NULL,
        """ + ','.join(f'{name} {kind}' for name, kind in FIELDS.items() if name != 'legacy_preset_id') + """,
        rainbow_spacing REAL, rainbow_grams INTEGER CHECK(rainbow_grams IN (0,1)), legacy_preset_id TEXT
    ) STRICT""")
    db.execute("""CREATE TABLE roll_rainbow_colors (
        spool_uuid TEXT NOT NULL REFERENCES roll_metadata(spool_uuid),
        position INTEGER NOT NULL CHECK(position >= 0),
        color TEXT NOT NULL,
        PRIMARY KEY(spool_uuid, position)
    ) STRICT""")
    old = [(row['uuid'], json.loads(row['data'])) for row in db.execute('SELECT uuid, data FROM spools')]
    for ident, metadata in old:
        save_roll(db, ident, metadata)
    db.execute('ALTER TABLE spools DROP COLUMN data')
    create_roll_view(db)
    for ident, metadata in old:
        current = db.execute('SELECT data FROM spool_state WHERE uuid=?', (ident,)).fetchone()
        if json.loads(current[0]) != metadata:
            raise ValueError('Relational roll migration changed legacy metadata')


def create_roll_view(db):
    empty = "CASE WHEN m.rainbow_spacing IS NULL THEN 'null' ELSE json_object(" \
            "'spacing',m.rainbow_spacing,'grams',json(CASE m.rainbow_grams WHEN 1 THEN 'true' ELSE 'false' END)," \
            "'colors',json((SELECT json_group_array(color) FROM " \
            "(SELECT color FROM roll_rainbow_colors WHERE spool_uuid=s.uuid ORDER BY position)))) END"
    fields = [f"SELECT 'uuid' AS key, json_quote(s.uuid) AS value"]
    for name, bit in FIELD_BITS.items():
        value = (f"CASE m.{name} WHEN 1 THEN 'true' WHEN 0 THEN 'false' ELSE 'null' END"
                 if name in BOOLEAN_FIELDS else f'json_quote(m.{name})')
        fields.append(f"SELECT '{name}', {value} WHERE m.present & {bit}")
    fields.append(f"SELECT 'rainbow_preview', {empty} WHERE m.present & {PREVIEW_BIT}")
    db.execute("""CREATE VIEW spool_state AS
        SELECT s.rowid, s.uuid, (SELECT json_group_object(key,json(value)) FROM ("""
        + ' UNION ALL '.join(fields) + """)) AS data, s.remaining_mg
        FROM spools s JOIN roll_metadata m ON m.spool_uuid = s.uuid""")
