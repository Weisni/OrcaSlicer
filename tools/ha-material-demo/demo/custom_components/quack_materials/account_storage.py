"""Quack grants, Companion bindings and per-account defaults."""


SCHEMA = {
    'account_migrations': """CREATE TABLE account_migrations(
        name TEXT PRIMARY KEY
    ) STRICT""",
    'roll_permission_grants': """CREATE TABLE roll_permission_grants(
        user_id TEXT NOT NULL, permission TEXT NOT NULL, enabled INTEGER NOT NULL CHECK(enabled IN (0,1)),
        PRIMARY KEY(user_id,permission)
    ) STRICT""",
    'nfc_client_bindings': """CREATE TABLE nfc_client_bindings(
        key_hash TEXT PRIMARY KEY, user_id TEXT NOT NULL, device_id TEXT NOT NULL UNIQUE
    ) STRICT""",
    'nfc_account_defaults': """CREATE TABLE nfc_account_defaults(
        user_id TEXT PRIMARY KEY, device_id TEXT
    ) STRICT""",
    'nfc_roll_labels': """CREATE TABLE nfc_roll_labels(
        spool_uuid TEXT NOT NULL, kind TEXT NOT NULL, confirmed INTEGER NOT NULL CHECK(confirmed IN (0,1)),
        source TEXT NOT NULL, updated_at REAL NOT NULL, PRIMARY KEY(spool_uuid,kind)
    ) STRICT""",
}


def create_account_schema(db):
    for sql in SCHEMA.values():
        db.execute(sql.replace('CREATE TABLE ', 'CREATE TABLE IF NOT EXISTS ', 1))


def imported(db, name):
    return bool(db.execute('SELECT 1 FROM account_migrations WHERE name=?', (name,)).fetchone())


def mark_imported(db, name):
    db.execute('INSERT OR IGNORE INTO account_migrations VALUES (?)', (name,))


def load_permissions(db):
    overrides, extra = {}, {}
    for user,permission,enabled in db.execute('SELECT user_id,permission,enabled FROM roll_permission_grants'):
        if permission == 'create':
            overrides[user] = bool(enabled)
        else:
            extra.setdefault(user,{})[permission] = bool(enabled)
    return overrides, extra


def save_permissions(db, overrides, extra):
    db.execute('DELETE FROM roll_permission_grants')
    db.executemany('INSERT INTO roll_permission_grants VALUES (?,?,?)',
        ((user,permission,enabled) for user, grants in extra.items() for permission, enabled in grants.items()))
    db.executemany('INSERT INTO roll_permission_grants VALUES (?,?,?)',
                   ((user,'create',enabled) for user,enabled in overrides.items()))
    mark_imported(db, 'roll_permissions')


def load_nfc(db):
    bindings = [dict(row) for row in db.execute('SELECT * FROM nfc_client_bindings ORDER BY rowid')]
    defaults = dict(db.execute('SELECT user_id,device_id FROM nfc_account_defaults'))
    labels = {}
    for row in db.execute('SELECT * FROM nfc_roll_labels'):
        labels.setdefault(row['spool_uuid'], {})[row['kind']] = dict(
            confirmed=bool(row['confirmed']), source=row['source'], updated_at=row['updated_at'])
    return bindings, dict(defaults=defaults,labels=labels)


def save_nfc(db, *, bindings=None, preferences=None):
    if bindings is not None:
        db.execute('DELETE FROM nfc_client_bindings')
        db.executemany('INSERT INTO nfc_client_bindings VALUES (?,?,?)',
                       ((row['key_hash'],row['user_id'],row['device_id']) for row in bindings))
    if preferences is not None:
        db.execute('DELETE FROM nfc_account_defaults')
        db.execute('DELETE FROM nfc_roll_labels')
        db.executemany('INSERT INTO nfc_account_defaults VALUES (?,?)', preferences['defaults'].items())
        db.executemany('INSERT INTO nfc_roll_labels VALUES (?,?,?,?,?)',
                       ((roll,kind,row['confirmed'],row['source'],row['updated_at'])
                        for roll, labels in preferences['labels'].items() for kind,row in labels.items()))
    stored_bindings, stored_preferences = load_nfc(db)
    if (bindings is not None and stored_bindings != bindings
            or preferences is not None and stored_preferences != preferences):
        raise ValueError('Relational NFC storage changed legacy bindings or defaults')
    mark_imported(db, 'nfc')
