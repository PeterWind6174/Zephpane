CREATE TABLE nodes (
    id TEXT PRIMARY KEY NOT NULL,
    enabled INTEGER NOT NULL DEFAULT 0 CHECK(enabled IN (0,1)),
    sessions INTEGER NOT NULL DEFAULT 1 CHECK(sessions>0),
    kbps INTEGER NOT NULL DEFAULT 0 CHECK(kbps>=0),
    quota INTEGER NOT NULL DEFAULT 0 CHECK(quota>=0),
    reported INTEGER NOT NULL DEFAULT 0,
    bytes INTEGER NOT NULL DEFAULT 0 CHECK(bytes>=0),
    load INTEGER NOT NULL DEFAULT 0 CHECK(load>=0),
    healthy INTEGER NOT NULL DEFAULT 0 CHECK(healthy IN (0,1))
) STRICT;
CREATE TABLE leases (
    node TEXT NOT NULL REFERENCES nodes(id),
    session TEXT NOT NULL,
    expires INTEGER NOT NULL,
    PRIMARY KEY(node,session)
) STRICT;
PRAGMA user_version = 2;
