"""Family membership and exact-context recipes. Caller owns the transaction."""
import json
import uuid

SCHEMA = {
    'profile_members': """CREATE TABLE profile_members(
        spool_uuid TEXT PRIMARY KEY REFERENCES spools(uuid), family_uuid TEXT NOT NULL) STRICT""",
    'profile_variants': """CREATE TABLE profile_variants(
        family_uuid TEXT NOT NULL, printer_model TEXT NOT NULL, nozzle_diameter TEXT NOT NULL,
        flow_type TEXT NOT NULL CHECK(flow_type IN ('standard','high_flow')),
        sha256 TEXT NOT NULL REFERENCES profile_contents(sha256),
        PRIMARY KEY(family_uuid, printer_model, nozzle_diameter, flow_type)) STRICT""",
}
PROJECTION = """SELECT spool_uuid,printer_model,nozzle_diameter,flow_type,sha256
                FROM profile_members JOIN profile_variants USING(family_uuid)"""


def family(db, ident):
    row = db.execute('SELECT family_uuid FROM profile_members WHERE spool_uuid=?', (ident,)).fetchone()
    return row[0] if row else str(uuid.uuid5(uuid.NAMESPACE_URL, 'quack:profile:' + ident))


def ensure_member(db, ident):
    key = family(db, ident)
    db.execute('INSERT OR IGNORE INTO profile_members VALUES (?,?)', (ident, key))
    return key


def migrate(db):
    for sql in SCHEMA.values():
        db.execute(sql.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS '))
    for ident, in db.execute('SELECT uuid FROM spools EXCEPT SELECT spool_uuid FROM profile_members'):
        ensure_member(db, ident)
    previous = db.execute('SELECT COUNT(*) FROM profile_nozzle_bindings').fetchone()[0]
    if not previous:
        return
    db.execute("""INSERT INTO profile_variants SELECT family_uuid, printer_model, nozzle_diameter,
                  flow_type, sha256 FROM profile_nozzle_bindings JOIN profile_members USING(spool_uuid)""")
    if db.execute('SELECT changes()').fetchone()[0] != previous:
        raise ValueError('Incomplete legacy profile migration')
    # Keep the empty legacy schema for recovery and explicit downgrade.
    db.execute('DELETE FROM profile_nozzle_bindings')


def downgrade(db):
    if not db.in_transaction:
        raise ValueError('Downgrade requires an offline transaction')
    db.execute('INSERT INTO profile_nozzle_bindings ' + PROJECTION)
    db.execute('DROP TABLE profile_variants')
    db.execute('DROP TABLE profile_members')


def members(db, key):
    return [r[0] for r in db.execute(
        'SELECT spool_uuid FROM profile_members WHERE family_uuid=? ORDER BY spool_uuid', (key,))]


def check_review(db, ident, review):
    from .store import Conflict
    key = ensure_member(db, ident)
    ids = members(db, key)
    if review is None and len(ids) == 1:
        return key
    if (not isinstance(review, dict) or review.get('uuid') != key or
            not isinstance(review.get('members'), list) or not all(isinstance(i, str) for i in review['members'])
            or sorted(review['members']) != ids):
        raise Conflict('Review all affected rolls or detach the roll in Quack Materials')
    return key


def assign(db, ident, target):
    """Adopt a reviewed family as a whole, or fork all current contexts."""
    from .store import Conflict
    from .profiles import material_family
    old = ensure_member(db, ident)
    if target is None:
        target = str(uuid.uuid4())
        db.execute("""INSERT INTO profile_variants SELECT ?,printer_model,nozzle_diameter,flow_type,sha256
                      FROM profile_variants WHERE family_uuid=?""", (target, old))
    else:
        if not isinstance(target, str) or str(uuid.UUID(target)) != target or target == old:
            raise ValueError('Select another family')
        ids = members(db, target)
        if not ids:
            raise Conflict('Unknown target family')
        def material(i):
            return material_family(json.loads(db.execute(
                'SELECT data FROM spool_state WHERE uuid=?', (i,)).fetchone()[0])['material_type'])
        if any(material(i) != material(ident) for i in ids):
            raise Conflict('Incompatible family material')
    db.execute('UPDATE profile_members SET family_uuid=? WHERE spool_uuid=?', (target, ident))
    if not members(db, old):
        db.execute('DELETE FROM profile_variants WHERE family_uuid=?', (old,))
    return target


def merge_reviewed(db, reference, plan):
    """Adopt only exact-context content from the reviewed active group."""
    from .store import Conflict
    from .profiles import validate_context_key, material_family

    if not isinstance(plan, dict) or set(plan) != {'members', 'variants'}:
        raise ValueError('Review the rolls and exact variants')
    ids, variants = plan['members'], plan['variants']
    if (not isinstance(ids, list) or not 1 <= len(ids) <= 500 or
            not all(isinstance(i, str) and str(uuid.UUID(i)) == i for i in ids) or
            len(set(ids)) != len(ids) or reference not in ids or
            not isinstance(variants, dict) or not 1 <= len(variants) <= 64):
        raise ValueError('Invalid family selection')
    target = family(db, reference)
    if not set(members(db, target)) <= set(ids):
        raise Conflict('Refresh the complete target membership')
    available = set()
    materials = set()
    for ident in ids:
        row = db.execute('SELECT data FROM spool_state WHERE uuid=?', (ident,)).fetchone()
        if not row:
            raise Conflict('Missing family member')
        roll = json.loads(row[0])
        if roll.get('status', 'active') != 'active':
            raise Conflict('Only active rolls can join a reviewed group')
        materials.add(material_family(roll['material_type']))
        available.update(tuple(r) for r in db.execute(
            'SELECT printer_model,nozzle_diameter,flow_type,sha256 FROM profile_variants WHERE family_uuid=?',
            (family(db, ident),)))
    if len(materials) != 1:
        raise Conflict('Incompatible group materials')
    for context, digest in variants.items():
        fields = validate_context_key(context).split('|')
        if not isinstance(digest, str) or (*fields, digest) not in available:
            raise Conflict('No reviewed source for this exact context')
        content = db.execute('SELECT material_type FROM profile_contents WHERE sha256=?', (digest,)).fetchone()
        if material_family(content[0]) not in materials:
            raise Conflict('Incompatible profile material')
    current = {'|'.join(row[:3]): row[3] for row in db.execute(
        'SELECT printer_model,nozzle_diameter,flow_type,sha256 FROM profile_variants WHERE family_uuid=?', (target,))}
    if any(variants.get(k) != v for k, v in current.items()):
        raise Conflict('Keep all reference variants or resolve the reference first')
    changed = False
    for context, digest in variants.items():
        if context not in current:
            db.execute('INSERT INTO profile_variants VALUES (?,?,?,?,?)', (target, *context.split('|'), digest))
            changed = True
    for ident in ids:
        if family(db, ident) != target:
            assign(db, ident, target)
            changed = True
    return target, changed
