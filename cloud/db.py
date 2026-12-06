"""Storage layer: connections, schema migration, blob bodies, quotas.

Everything that touches SQLite or the blob directory lives here so the HTTP
layer above it stays a translation between JSON and function calls.
"""

import hashlib
import os
import sqlite3
import threading

SCHEMA_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'schema.sql')
SCHEMA_VERSION = '1'

# A key is the board's storage name. These rules are deliberately the same ones
# protocol/storage_core.c enforces on the board, so a name that survives on the
# board never gets refused here for a different reason.
KEY_MAX = 96


class Store:
    def __init__(self, data_dir):
        self.data_dir = os.path.abspath(data_dir)
        self.db_path = os.path.join(self.data_dir, 'cloud.db')
        self.blob_dir = os.path.join(self.data_dir, 'blobs')
        os.makedirs(self.blob_dir, exist_ok=True)
        self._local = threading.local()
        self._migrate()

    # ---------------------------------------------------------------- plumbing

    def conn(self):
        """One connection per thread: sqlite3 objects are not thread safe, and a
        global lock around every query would serialise the whole service."""
        c = getattr(self._local, 'conn', None)
        if c is None:
            c = sqlite3.connect(self.db_path, timeout=15.0)
            c.row_factory = sqlite3.Row
            c.execute('PRAGMA foreign_keys = ON')
            c.execute('PRAGMA busy_timeout = 15000')
            self._local.conn = c
        return c

    def _migrate(self):
        c = self.conn()
        with open(SCHEMA_PATH, 'r', encoding='utf-8') as f:
            c.executescript(f.read())
        row = c.execute("SELECT value FROM schema_meta WHERE name='version'").fetchone()
        if row is None:
            c.execute("INSERT INTO schema_meta(name, value) VALUES('version', ?)",
                      (SCHEMA_VERSION,))
        c.commit()

    # ------------------------------------------------------------------- blobs

    def blob_path(self, sha):
        return os.path.join(self.blob_dir, sha[:2], sha)

    def put_blob(self, data):
        """Store a body under its content hash. Returns (sha, bytes, blob_id).

        The file is written to a temporary name and renamed, so a crash leaves
        either the old file or the new one: a half-written body that still
        matches its name would be the one unrecoverable corruption here.
        """
        sha = hashlib.sha256(data).hexdigest()
        path = self.blob_path(sha)
        if not os.path.exists(path):
            os.makedirs(os.path.dirname(path), exist_ok=True)
            tmp = path + '.tmp.%d' % os.getpid()
            with open(tmp, 'wb') as f:
                f.write(data)
                f.flush()
                os.fsync(f.fileno())
            os.replace(tmp, path)
        blob_id, refs = self._blob_row(sha, len(data))
        self.conn().execute('UPDATE blobs SET refs = refs + 1 WHERE id = ?', (blob_id,))
        return sha, len(data), blob_id

    def _blob_row(self, sha, size):
        c = self.conn()
        row = c.execute('SELECT id FROM blobs WHERE sha256 = ?', (sha,)).fetchone()
        if row is not None:
            return row['id'], True
        cur = c.execute(
            'INSERT INTO blobs(sha256, bytes, created, refs) VALUES(?,?,?,0)',
            (sha, size, now()))
        return cur.lastrowid, False

    def get_blob(self, blob_id):
        c = self.conn()
        row = c.execute('SELECT sha256 FROM blobs WHERE id = ?', (blob_id,)).fetchone()
        if row is None:
            return None
        path = self.blob_path(row['sha256'])
        if not os.path.exists(path):
            return None
        with open(path, 'rb') as f:
            return f.read()

    def gc_blobs(self, dry_run=False):
        """Drop bodies nothing points at. Safe to run while serving: it only
        deletes files whose blob row has no reference, and every reference check
        and delete happens in one transaction."""
        c = self.conn()
        rows = c.execute(
            'SELECT id, sha256 FROM blobs WHERE refs <= 0 '
            'AND id NOT IN (SELECT blob_id FROM objects WHERE blob_id IS NOT NULL) '
            'AND id NOT IN (SELECT blob_id FROM object_versions WHERE blob_id IS NOT NULL) '
            'AND id NOT IN (SELECT blob_id FROM backups WHERE blob_id IS NOT NULL)'
        ).fetchall()
        removed = 0
        for row in rows:
            if not dry_run:
                path = self.blob_path(row['sha256'])
                if os.path.exists(path):
                    os.remove(path)
                c.execute('DELETE FROM blobs WHERE id = ?', (row['id'],))
            removed += 1
        if not dry_run:
            c.commit()
        return removed

    def prune_tombstones(self, max_age_seconds, dry_run=False):
        """Drop "this was deleted" rows that are older than max_age_seconds.

        A tombstone exists so the other side learns that something was deleted
        instead of pushing its old copy back. Once every device has had a fair
        chance to sync, the tombstone is just a row nobody reads, and keeping it
        forever means an account that churns files grows a graveyard.
        """
        cutoff = now() - int(max_age_seconds)
        c = self.conn()
        rows = c.execute(
            'SELECT account_id, key FROM objects WHERE deleted = 1 AND updated <= ?',
            (cutoff,)).fetchall()
        if not dry_run:
            for row in rows:
                c.execute('DELETE FROM object_versions WHERE account_id = ? AND key = ?',
                          (row['account_id'], row['key']))
                c.execute('DELETE FROM objects WHERE account_id = ? AND key = ?',
                          (row['account_id'], row['key']))
            c.commit()
        return len(rows)

    # ------------------------------------------------------------------ quotas

    def account_usage(self, account_id):
        c = self.conn()
        row = c.execute(
            'SELECT COUNT(*) AS n, COALESCE(SUM(bytes), 0) AS b FROM objects '
            'WHERE account_id = ? AND deleted = 0', (account_id,)).fetchone()
        return row['n'], row['b']

    def quota_of(self, account):
        used_n, used_b = self.account_usage(account['id'])
        return {
            'objects': used_n,
            'bytes': used_b,
            'objectsMax': account['objects_max'],
            'bytesMax': account['bytes_max'],
        }


def now():
    import time
    return int(time.time())


def utc_day(stamp=None):
    import time
    t = time.gmtime(stamp if stamp is not None else time.time())
    return '%04d-%02d-%02d' % (t.tm_year, t.tm_mon, t.tm_mday)
