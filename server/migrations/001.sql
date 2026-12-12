PRAGMA application_id = 0x5A505331;
CREATE TABLE users (
    id TEXT PRIMARY KEY NOT NULL,
    login TEXT NOT NULL UNIQUE,
    passhash TEXT,
    provider_key TEXT UNIQUE,
    admin INTEGER NOT NULL DEFAULT 0 CHECK(admin IN (0,1)),
    disabled INTEGER NOT NULL DEFAULT 0 CHECK(disabled IN (0,1)),
    bootstrap INTEGER NOT NULL DEFAULT 1 CHECK(bootstrap IN (0,1))
) STRICT;
CREATE UNIQUE INDEX first_admin ON users(admin) WHERE admin=1;
CREATE TABLE invites (
    id TEXT PRIMARY KEY NOT NULL,
    digest TEXT NOT NULL UNIQUE,
    account TEXT REFERENCES users(id),
    expires INTEGER NOT NULL
) STRICT;
CREATE TABLE devices (
    id TEXT PRIMARY KEY NOT NULL,
    user_id TEXT NOT NULL REFERENCES users(id),
    public_key TEXT NOT NULL UNIQUE,
    name TEXT NOT NULL,
    state TEXT NOT NULL CHECK(state IN ('active','pending','revoked')),
    paused INTEGER NOT NULL DEFAULT 0 CHECK(paused IN (0,1))
) STRICT;
CREATE INDEX user_devices ON devices(user_id);
CREATE TABLE trust (
    host TEXT NOT NULL REFERENCES devices(id),
    viewer TEXT NOT NULL REFERENCES devices(id),
    scopes TEXT NOT NULL,
    PRIMARY KEY(host,viewer),
    CHECK(host <> viewer)
) STRICT;
CREATE TABLE audit (
    id INTEGER PRIMARY KEY,
    at INTEGER NOT NULL,
    action TEXT NOT NULL,
    object TEXT NOT NULL
) STRICT;
PRAGMA user_version = 1;
