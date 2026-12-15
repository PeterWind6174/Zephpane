-- A device signature alone must not silently turn into a remembered login.
-- Only the digest of a separate, random, per-login secret is kept here.
CREATE TABLE remembered_devices (
    device TEXT PRIMARY KEY NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
    digest TEXT NOT NULL UNIQUE,
    issued INTEGER NOT NULL,
    expires INTEGER NOT NULL CHECK (expires > issued)
) STRICT;
CREATE TRIGGER forget_inactive_device AFTER UPDATE OF state,paused ON devices
WHEN NEW.state <> 'active' OR NEW.paused <> 0
BEGIN
    DELETE FROM remembered_devices WHERE device = NEW.id;
END;
CREATE TRIGGER forget_changed_account AFTER UPDATE OF passhash,disabled ON users
BEGIN
    DELETE FROM remembered_devices WHERE device IN
        (SELECT id FROM devices WHERE user_id = NEW.id);
END;
PRAGMA user_version = 3;
