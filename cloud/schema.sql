-- Cloud schema for the board's optional sync/backup backend.
--
-- One SQLite file holds everything: accounts, devices, the synced objects, the
-- content-addressed blobs they point at, per-object version history, usage
-- records and backup packages. Keeping the metadata in one file is what makes
-- "export/delete an account" a single transaction instead of a directory walk.
--
-- Conventions that matter:
--   * keys are the board's storage names ("sess.<id>", "page.<name>", "wsp",
--     "kbc<account><doc><chunk>", ...). The prefix is the kind; no separate
--     kind column, because two sources of truth for the same fact drift.
--   * blob bodies live on disk under the content hash, never in the database.
--     A 64 KiB attachment in a table turns every VACUUM into a rewrite.
--   * a deleted object keeps its row (deleted=1) so the tombstone can travel to
--     the other devices. A tombstone is data, not an absence.
--   * mtime is the client's clock and is kept for conflict display only. All
--     decisions compare hashes and versions, because a board without SNTP
--     reports seconds since boot.

PRAGMA journal_mode = WAL;
PRAGMA foreign_keys = ON;
PRAGMA synchronous = FULL;

CREATE TABLE IF NOT EXISTS schema_meta (
  name  TEXT PRIMARY KEY,
  value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS accounts (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  name       TEXT NOT NULL UNIQUE,
  role       TEXT NOT NULL DEFAULT 'user',      -- 'admin' | 'user'
  pass_salt  TEXT NOT NULL,
  pass_hash  TEXT NOT NULL,                     -- pbkdf2_sha256, hex
  objects_max INTEGER NOT NULL DEFAULT 2000,
  bytes_max  INTEGER NOT NULL DEFAULT 67108864,  -- 64 MiB
  created    INTEGER NOT NULL,
  disabled   INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS devices (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
  name       TEXT NOT NULL,
  token_hash TEXT NOT NULL UNIQUE,              -- sha256 of the bearer token
  created    INTEGER NOT NULL,
  last_seen  INTEGER NOT NULL DEFAULT 0,
  revoked    INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX IF NOT EXISTS devices_account ON devices(account_id);

-- Content-addressed bodies. refs is a convenience counter: it can be wrong
-- after a crash and is only used by gc, never for correctness.
CREATE TABLE IF NOT EXISTS blobs (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  sha256     TEXT NOT NULL UNIQUE,
  bytes      INTEGER NOT NULL,
  created    INTEGER NOT NULL,
  refs       INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE IF NOT EXISTS objects (
  account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
  key        TEXT NOT NULL,
  hash       TEXT NOT NULL,                     -- sha256 of the body, '' if tombstone
  bytes      INTEGER NOT NULL,
  version    INTEGER NOT NULL,                  -- increments on every accepted write
  mtime      INTEGER NOT NULL,                  -- the writer's clock
  deleted    INTEGER NOT NULL DEFAULT 0,
  blob_id    INTEGER REFERENCES blobs(id),
  updated    INTEGER NOT NULL,
  device_id  INTEGER,
  PRIMARY KEY (account_id, key)
);
CREATE INDEX IF NOT EXISTS objects_account ON objects(account_id);

-- History. Bounded by a per-account policy (keep the last N versions of a key),
-- because an unbounded history is a slow-motion disk leak.
CREATE TABLE IF NOT EXISTS object_versions (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
  key        TEXT NOT NULL,
  version    INTEGER NOT NULL,
  hash       TEXT NOT NULL,
  bytes      INTEGER NOT NULL,
  blob_id    INTEGER REFERENCES blobs(id),
  created    INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS versions_key ON object_versions(account_id, key, version DESC);

-- Backup packages are opaque bytes: the board owns the format
-- ("iflytek-backup/1"), the server only stores and returns them. Parsing a
-- format the server does not define would put two implementations of one truth
-- in two languages.
CREATE TABLE IF NOT EXISTS backups (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
  label      TEXT NOT NULL,
  bytes      INTEGER NOT NULL,
  sha256     TEXT NOT NULL,
  entries    INTEGER NOT NULL DEFAULT 0,
  created    INTEGER NOT NULL,
  blob_id    INTEGER REFERENCES blobs(id)
);
CREATE INDEX IF NOT EXISTS backups_account ON backups(account_id, created DESC);

-- Usage records: one row per (account, day, kind). Counters, not logs.
CREATE TABLE IF NOT EXISTS usage (
  account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
  day        TEXT NOT NULL,                     -- 'YYYY-MM-DD' UTC
  kind       TEXT NOT NULL,
  count      INTEGER NOT NULL DEFAULT 0,
  bytes      INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (account_id, day, kind)
);

CREATE TABLE IF NOT EXISTS audit (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  at         INTEGER NOT NULL,
  account_id INTEGER,
  device_id  INTEGER,
  action     TEXT NOT NULL,
  key        TEXT,
  detail     TEXT
);
CREATE INDEX IF NOT EXISTS audit_at ON audit(at DESC);
