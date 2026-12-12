"""HTTP service: JSON in, JSON out, raw bodies where a body is the payload.

Design notes worth keeping:

  * The metadata listing (/api/v1/sync) never returns bodies. A board asks "what
    does the cloud have", compares it with its own table, and then fetches only
    the keys that differ. Returning bodies in the listing would make every sync
    a full download, which is the thing this endpoint exists to avoid.

  * Version numbers, not timestamps, decide who is stale. A board without SNTP
    reports seconds since boot, so trusting its clock would make it look
    permanently newest or permanently oldest.

  * A conflict is never resolved silently. If the writer's `base` version is not
    the current one, the request is refused with the remote metadata; with
    ?on_conflict=archive the incoming body is kept under <key>@conflict-<stamp>
    instead of overwriting anything. Same rule as protocol/sync_core.c, because
    two implementations of one decision table must agree.

  * Deleting is a tombstone, not a row removal: the other devices have to learn
    that the object is gone, and an absent row cannot say that.
"""

import http.server
import json
import os
import socketserver
import sys
import time
import traceback
import urllib.parse

import authz
import db as dbmod
import tarfile
import io
import hashlib

MAX_OBJECT_BYTES = 96 * 1024
MAX_BACKUP_BYTES = 512 * 1024
MAX_BODY_BYTES = 1024 * 1024
VERSIONS_KEEP = 8
BACKUPS_KEEP = 8
LIST_LIMIT = 400


def log(fmt, *args):
    sys.stderr.write('[cloud] ' + (fmt % args if args else fmt) + '\n')
    sys.stderr.flush()


class ApiError(Exception):
    def __init__(self, status, message, **extra):
        Exception.__init__(self, message)
        self.status = status
        self.message = message
        self.extra = extra


class Context:
    """Everything a handler needs: the store, the caller, the parsed request."""

    def __init__(self, store, method, path, query, headers, body):
        self.store = store
        self.method = method
        self.path = path
        self.query = query
        self.headers = headers
        self.body = body
        self.account = None
        self.device = None

    def q(self, name, default=None):
        values = self.query.get(name)
        return values[0] if values else default

    def q_int(self, name, default=0):
        raw = self.q(name)
        if raw is None or raw == '':
            return default
        try:
            return int(raw)
        except ValueError:
            raise ApiError(400, '参数 %s 必须是整数' % name)


def day():
    return dbmod.utc_day()


def bump(c, ctx, kind, count=1, nbytes=0):
    c.execute(
        'INSERT INTO usage(account_id, day, kind, count, bytes) VALUES(?,?,?,?,?) '
        'ON CONFLICT(account_id, day, kind) DO UPDATE SET '
        'count = count + excluded.count, bytes = bytes + excluded.bytes',
        (ctx.account['id'], day(), kind, count, nbytes))


def audit(ctx, action, key=None, detail=None):
    c = ctx.store.conn()
    c.execute(
        'INSERT INTO audit(at, account_id, device_id, action, key, detail) '
        'VALUES(?,?,?,?,?,?)',
        (dbmod.now(), ctx.account['id'] if ctx.account else None,
         ctx.device['id'] if ctx.device else None, action, key, detail))
    c.commit()


# --------------------------------------------------------------------- auth

def authenticate(ctx):
    """Accepts `Authorization: Bearer <token>` or `X-Device-Token: <token>`.

    The page relay's shared `X-Board-Key` is deliberately NOT accepted: a key
    that grants read access to public pages must not double as a credential that
    can write and delete every synced object.
    """
    token = None
    auth = ctx.headers.get('Authorization', '')
    if auth.lower().startswith('bearer '):
        token = auth[7:].strip()
    if not token:
        token = ctx.headers.get('X-Device-Token', '').strip()
    if not token:
        raise ApiError(401, '缺少设备令牌', need_login=True)
    c = ctx.store.conn()
    row = c.execute(
        'SELECT d.id AS did, d.name AS dname, d.revoked, a.* FROM devices d '
        'JOIN accounts a ON a.id = d.account_id WHERE d.token_hash = ?',
        (authz.token_hash(token),)).fetchone()
    if row is None:
        raise ApiError(401, '令牌不认识', need_login=True)
    if row['revoked']:
        raise ApiError(403, '这台设备的令牌已经被吊销')
    if row['disabled']:
        raise ApiError(403, '账号已停用')
    ctx.account = row
    ctx.device = {'id': row['did'], 'name': row['dname']}
    c.execute('UPDATE devices SET last_seen = ? WHERE id = ?',
              (dbmod.now(), row['did']))
    c.commit()


def require_admin(ctx):
    authenticate(ctx)
    if ctx.account['role'] != 'admin':
        raise ApiError(403, '需要管理员')


# ------------------------------------------------------------------- account

def find_account_by_name(c, name):
    return c.execute('SELECT * FROM accounts WHERE name = ?', (name,)).fetchone()


def create_account(store, name, password, role='user'):
    if not authz.account_name_ok(name):
        raise ApiError(400, '账号名只能用字母数字和 . _ - @，长度 1..32')
    if not authz.password_ok(password):
        raise ApiError(400, '密码至少 8 位')
    salt, digest = authz.hash_password(password)
    c = store.conn()
    try:
        cur = c.execute(
            'INSERT INTO accounts(name, role, pass_salt, pass_hash, created) '
            'VALUES(?,?,?,?,?)', (name, role, salt, digest, dbmod.now()))
        c.commit()
    except Exception:
        c.rollback()
        raise ApiError(409, '账号已存在')
    return cur.lastrowid


def login_fields(body):
    """Three spellings for the same two fields.

    `account`/`user`/`name` all appear in the wild (the board's portal calls it
    `user`, a browser form calls it `name`), and a missing field must say so:
    answering 401 for a missing key makes an honest caller check their password
    over and over.
    """
    name = body.get('account') or body.get('user') or body.get('name')
    password = body.get('password') or body.get('pass')
    if not name:
        raise ApiError(400, '要带 account（或 user、name）')
    if not password:
        raise ApiError(400, '要带 password（或 pass）')
    return name, password


def check_login(store, name, password):
    c = store.conn()
    row = find_account_by_name(c, name)
    if row is None:
        # Still hash, so a missing account and a wrong password take the same
        # time. Otherwise the response time enumerates account names.
        authz.hash_password(password or '')
        raise ApiError(401, '账号或密码不对')
    if row['disabled']:
        raise ApiError(403, '账号已停用')
    if not authz.verify_password(password or '', row['pass_salt'], row['pass_hash']):
        raise ApiError(401, '账号或密码不对')
    return row


def issue_device(store, account_id, name):
    name = (name or 'board')[:32]
    token, thash = authz.new_token()
    c = store.conn()
    cur = c.execute(
        'INSERT INTO devices(account_id, name, token_hash, created) VALUES(?,?,?,?)',
        (account_id, name, thash, dbmod.now()))
    c.commit()
    return cur.lastrowid, token


# ---------------------------------------------------------------------- sync

def object_row(c, account_id, key):
    return c.execute('SELECT * FROM objects WHERE account_id = ? AND key = ?',
                     (account_id, key)).fetchone()


def object_meta(row):
    return {
        'key': row['key'],
        'hash': row['hash'],
        'bytes': row['bytes'],
        'version': row['version'],
        'mtime': row['mtime'],
        'deleted': bool(row['deleted']),
    }


def record_version(c, account_id, key, version, sha, nbytes, blob_id):
    c.execute(
        'INSERT INTO object_versions(account_id, key, version, hash, bytes, blob_id, created) '
        'VALUES(?,?,?,?,?,?,?)',
        (account_id, key, version, sha, nbytes, blob_id, dbmod.now()))
    c.execute(
        'DELETE FROM object_versions WHERE account_id = ? AND key = ? AND id NOT IN '
        '(SELECT id FROM object_versions WHERE account_id = ? AND key = ? '
        ' ORDER BY version DESC LIMIT ?)',
        (account_id, key, account_id, key, VERSIONS_KEEP))


def archive_key(key, stamp, sequence=0):
    # base36 keeps it short and free of characters the board's name rule bans.
    digits = '0123456789abcdefghijklmnopqrstuvwxyz'
    out = ''
    n = max(1, int(stamp))
    while n:
        out = digits[n % 36] + out
        n //= 36
    suffix = '@conflict-' + out
    if sequence:
        suffix += '-%d' % sequence
    return key[:dbmod.KEY_MAX - len(suffix)] + suffix


def check_quota(store, account, incoming_bytes, row):
    quota = store.quota_of(account)
    replacing = row is not None and not row['deleted']
    old_bytes = row['bytes'] if replacing else 0
    if incoming_bytes > account['bytes_max']:
        raise ApiError(413, '一个对象最多 %d 字节' % account['bytes_max'],
                       quota=quota)
    if not replacing and quota['objects'] + 1 > account['objects_max']:
        raise ApiError(413, '对象数量到上限了（%d）' % account['objects_max'],
                       quota=quota)
    if quota['bytes'] - old_bytes + incoming_bytes > account['bytes_max']:
        raise ApiError(413, '云端空间用完了', quota=quota)
    return quota


# ------------------------------------------------------------------ handlers

def h_healthz(ctx):
    return 200, {'ok': True, 'service': 'esp32-cloud', 'time': dbmod.now(),
                 'schema': dbmod.SCHEMA_VERSION}


def h_login(ctx):
    body = ctx.json()
    name, password = login_fields(body)
    account = check_login(ctx.store, name, password)
    device_id, token = issue_device(ctx.store, account['id'],
                                    body.get('device') or 'web')
    return 200, {
        'ok': True,
        'token': token,
        'deviceId': device_id,
        'account': {'id': account['id'], 'name': account['name'],
                    'role': account['role']},
        'quota': ctx.store.quota_of(account),
    }


def h_device_create(ctx):
    """Register a device token. Requires the account password, so a stolen
    token cannot mint more tokens for itself."""
    body = ctx.json()
    name, password = login_fields(body)
    account = check_login(ctx.store, name, password)
    device_id, token = issue_device(ctx.store, account['id'], body.get('name'))
    ctx.account = account
    audit(ctx, 'device.create', None, body.get('name'))
    return 200, {'ok': True, 'deviceId': device_id, 'token': token}


def h_whoami(ctx):
    authenticate(ctx)
    return 200, {
        'ok': True,
        'account': {'id': ctx.account['id'], 'name': ctx.account['name'],
                    'role': ctx.account['role']},
        'device': ctx.device,
        'quota': ctx.store.quota_of(ctx.account),
    }


def h_quota(ctx):
    authenticate(ctx)
    return 200, dict(ok=True, **ctx.store.quota_of(ctx.account))


def h_sync_list(ctx):
    """Metadata only. This is the endpoint a board calls on every sync tick, so
    it must not read a single blob."""
    authenticate(ctx)
    c = ctx.store.conn()
    rows = c.execute(
        'SELECT key, hash, bytes, version, mtime, deleted FROM objects '
        'WHERE account_id = ? ORDER BY key LIMIT ?',
        (ctx.account['id'], LIST_LIMIT)).fetchall()
    # 一页装不下的情况必须说出来。板子拿到一份被截断的清单会以为"云端没有那些对象"，
    # 于是把自己那几份推上去、把别人的删掉——悄悄截断是这里最坏的失败方式。
    # 多查一行比 COUNT(*) 便宜，语义也够：还有下一行就是 truncated。
    more = c.execute(
        'SELECT 1 FROM objects WHERE account_id = ? ORDER BY key LIMIT 1 OFFSET ?',
        (ctx.account['id'], LIST_LIMIT)).fetchone()
    quota = ctx.store.quota_of(ctx.account)
    return 200, {
        'ok': True,
        'count': len(rows),
        'truncated': more is not None,
        'limit': LIST_LIMIT,
        'objects': [{'key': r['key'], 'hash': r['hash'], 'bytes': r['bytes'],
                     'version': r['version'], 'mtime': r['mtime'],
                     'deleted': bool(r['deleted'])} for r in rows],
        'quota': quota,
        'server': 'esp32-cloud/1',
    }


def h_object_get(ctx):
    authenticate(ctx)
    key = ctx.q('key')
    if not authz.key_ok(key):
        raise ApiError(400, 'key 不合法')
    c = ctx.store.conn()
    row = object_row(c, ctx.account['id'], key)
    if row is None:
        raise ApiError(404, '云端没有这个对象')
    if row['deleted']:
        # Zero bytes plus the header. Not 404: "deleted" and "never existed" lead
        # to opposite decisions on the board (leave it alone vs push it back).
        return 200, ('raw', b'', {
            'Content-Type': 'application/octet-stream',
            'X-Object-Hash': '',
            'X-Object-Version': str(row['version']),
            'X-Object-Mtime': str(row['mtime']),
            'X-Object-Deleted': '1',
        })
    data = ctx.store.get_blob(row['blob_id'])
    if data is None:
        raise ApiError(500, '对象存在但正文不见了（存储不一致）')
    bump(c, ctx, 'sync.download', 1, len(data))
    c.commit()
    return 200, ('raw', data, {
        'Content-Type': 'application/octet-stream',
        'X-Object-Hash': row['hash'],
        'X-Object-Version': str(row['version']),
        'X-Object-Mtime': str(row['mtime']),
    })


def h_object_put(ctx):
    authenticate(ctx)
    key = ctx.q('key')
    if not authz.key_ok(key):
        raise ApiError(400, 'key 不合法')
    if len(ctx.body) == 0:
        raise ApiError(400, '正文是空的（要删请用 DELETE）')
    if len(ctx.body) > MAX_OBJECT_BYTES:
        raise ApiError(413, '一个对象最多 %d 字节' % MAX_OBJECT_BYTES)
    base = ctx.q_int('base', -1)
    mtime = ctx.q_int('mtime', dbmod.now())
    on_conflict = (ctx.q('on_conflict') or 'refuse').lower()
    sha = hashlib.sha256(ctx.body).hexdigest()
    nbytes = len(ctx.body)
    account_id = ctx.account['id']
    archived = {}
    with ctx.store.write_transaction() as c:
        row = object_row(c, account_id, key)
        current = row['version'] if row is not None else 0
        if base >= 0 and base != current:
            if on_conflict != 'archive':
                return 409, {'ok': False, 'conflict': True,
                             'remote': object_meta(row) if row else None,
                             'message': '云端这一条已经变了，先拉下来再决定'}
            original = key
            stamp = dbmod.now()
            sequence = 0
            while True:
                key = archive_key(original, stamp, sequence)
                row = object_row(c, account_id, key)
                if row is None or (not row['deleted'] and row['hash'] == sha):
                    break
                sequence += 1
            archived['archived'] = key
            current = row['version'] if row is not None else 0
        if row is not None and row['hash'] == sha and not row['deleted']:
            return 200, {'ok': True, 'key': key, 'version': current, 'hash': sha,
                         'bytes': nbytes, 'unchanged': True, **archived}
        check_quota(ctx.store, ctx.account, nbytes, row)
        blob_id = ctx.store.put_blob(c, sha, ctx.body)
        version = current + 1
        c.execute(
            'INSERT INTO objects(account_id, key, hash, bytes, version, mtime, deleted, '
            'blob_id, updated, device_id) VALUES(?,?,?,?,?,?,0,?,?,?) '
            'ON CONFLICT(account_id, key) DO UPDATE SET hash=excluded.hash, '
            'bytes=excluded.bytes, version=excluded.version, mtime=excluded.mtime, '
            'deleted=0, blob_id=excluded.blob_id, updated=excluded.updated, '
            'device_id=excluded.device_id',
            (account_id, key, sha, nbytes, version, mtime, blob_id,
             dbmod.now(), ctx.device['id']))
        record_version(c, account_id, key, version, sha, nbytes, blob_id)
        bump(c, ctx, 'sync.upload', 1, nbytes)
        return 200, {'ok': True, 'key': key, 'version': version, 'hash': sha,
                     'bytes': nbytes, 'quota': ctx.store.quota_of(ctx.account), **archived}


def h_object_delete(ctx):
    authenticate(ctx)
    key = ctx.q('key')
    if not authz.key_ok(key):
        raise ApiError(400, 'key 不合法')
    base = ctx.q_int('base', -1)
    with ctx.store.write_transaction() as c:
        row = object_row(c, ctx.account['id'], key)
        if row is None:
            return 200, {'ok': True, 'key': key, 'version': 0, 'deleted': True,
                         'note': '本来就没有'}
        if base >= 0 and base != row['version']:
            return 409, {'ok': False, 'conflict': True, 'remote': object_meta(row),
                         'message': '云端这一条已经变了，先拉下来再决定'}
        version = row['version'] + 1
        c.execute(
            "UPDATE objects SET deleted = 1, hash = '', bytes = 0, version = ?, "
            "updated = ?, device_id = ?, blob_id = NULL WHERE account_id = ? AND key = ?",
            (version, dbmod.now(), ctx.device['id'], ctx.account['id'], key))
        bump(c, ctx, 'sync.delete', 1)
    return 200, {'ok': True, 'key': key, 'version': version, 'deleted': True}


def h_versions(ctx):
    authenticate(ctx)
    key = ctx.q('key')
    if not authz.key_ok(key):
        raise ApiError(400, 'key 不合法')
    c = ctx.store.conn()
    rows = c.execute(
        'SELECT version, hash, bytes, created FROM object_versions '
        'WHERE account_id = ? AND key = ? ORDER BY version DESC',
        (ctx.account['id'], key)).fetchall()
    return 200, {'ok': True, 'key': key, 'versions': [
        {'version': r['version'], 'hash': r['hash'], 'bytes': r['bytes'],
         'created': r['created']} for r in rows]}


def h_version_blob(ctx):
    authenticate(ctx)
    key = ctx.q('key')
    version = ctx.q_int('version')
    c = ctx.store.conn()
    row = c.execute(
        'SELECT * FROM object_versions WHERE account_id = ? AND key = ? AND version = ?',
        (ctx.account['id'], key, version)).fetchone()
    if row is None:
        raise ApiError(404, '没有这个版本')
    data = ctx.store.get_blob(row['blob_id'])
    if data is None:
        raise ApiError(500, '这个版本的正文不见了')
    return 200, ('raw', data, {'Content-Type': 'application/octet-stream',
                               'X-Object-Version': str(version)})


def h_backup_put(ctx):
    authenticate(ctx)
    if not ctx.body:
        raise ApiError(400, '包是空的')
    if len(ctx.body) > MAX_BACKUP_BYTES:
        raise ApiError(413, '一份备份最多 %d 字节' % MAX_BACKUP_BYTES)
    label = (ctx.q('label') or time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()))
    sha = hashlib.sha256(ctx.body).hexdigest()
    nbytes = len(ctx.body)
    with ctx.store.write_transaction() as c:
        blob_id = ctx.store.put_blob(c, sha, ctx.body)
        cur = c.execute(
            'INSERT INTO backups(account_id, label, bytes, sha256, entries, created, blob_id) '
            'VALUES(?,?,?,?,?,?,?)',
            (ctx.account['id'], label, nbytes, sha, ctx.q_int('entries', 0),
             dbmod.now(), blob_id))
        backup_id = cur.lastrowid
        c.execute(
            'DELETE FROM backups WHERE account_id = ? AND id NOT IN '
            '(SELECT id FROM backups WHERE account_id = ? ORDER BY created DESC, id DESC LIMIT ?)',
            (ctx.account['id'], ctx.account['id'], BACKUPS_KEEP))
        bump(c, ctx, 'backup.push', 1, nbytes)
    return 200, {'ok': True, 'id': backup_id, 'bytes': nbytes, 'sha256': sha,
                 'label': label,
                 'quota': ctx.store.quota_of(ctx.account)}


def h_backup_list(ctx):
    authenticate(ctx)
    c = ctx.store.conn()
    rows = c.execute(
        'SELECT id, label, bytes, sha256, entries, created FROM backups '
        'WHERE account_id = ? ORDER BY created DESC, id DESC',
        (ctx.account['id'],)).fetchall()
    return 200, {'ok': True, 'count': len(rows), 'backups': [
        {'id': r['id'], 'label': r['label'], 'bytes': r['bytes'],
         'sha256': r['sha256'], 'entries': r['entries'],
         'created': r['created']} for r in rows]}


def h_backup_get(ctx, backup_id=None):
    authenticate(ctx)
    c = ctx.store.conn()
    row = c.execute('SELECT * FROM backups WHERE id = ? AND account_id = ?',
                    (backup_id, ctx.account['id'])).fetchone()
    if row is None:
        raise ApiError(404, '没有这份备份')
    data = ctx.store.get_blob(row['blob_id'])
    if data is None:
        raise ApiError(500, '备份记录在但正文不见了')
    bump(c, ctx, 'backup.pull', 1, len(data))
    c.commit()
    return 200, ('raw', data, {
        'Content-Type': 'application/octet-stream',
        'X-Backup-Sha256': row['sha256'],
        'X-Backup-Label': urllib.parse.quote(row['label']),
    })


def h_backup_delete(ctx, backup_id=None):
    authenticate(ctx)
    c = ctx.store.conn()
    row = c.execute('SELECT id FROM backups WHERE id = ? AND account_id = ?',
                    (backup_id, ctx.account['id'])).fetchone()
    if row is None:
        raise ApiError(404, '没有这份备份')
    c.execute('DELETE FROM backups WHERE id = ?', (backup_id,))
    c.commit()
    audit(ctx, 'backup.delete', None, str(backup_id))
    return 200, {'ok': True, 'id': backup_id}


def h_usage(ctx):
    authenticate(ctx)
    c = ctx.store.conn()
    rows = c.execute(
        'SELECT day, kind, count, bytes FROM usage WHERE account_id = ? '
        'ORDER BY day DESC, kind', (ctx.account['id'],)).fetchall()
    return 200, {'ok': True, 'usage': [
        {'day': r['day'], 'kind': r['kind'], 'count': r['count'],
         'bytes': r['bytes']} for r in rows]}


def h_export(ctx):
    """One tar.gz with a manifest, every live object and every backup.

    A tar archive instead of JSON-with-base64: the bodies are already bytes, and
    base64 would make a 47 MB export 63 MB. The manifest names each file and its
    hash so the receiver can check what it got.
    """
    authenticate(ctx)
    c = ctx.store.conn()
    rows = c.execute('SELECT * FROM objects WHERE account_id = ? AND deleted = 0',
                     (ctx.account['id'],)).fetchall()
    backups = c.execute('SELECT * FROM backups WHERE account_id = ?',
                        (ctx.account['id'],)).fetchall()
    buf = io.BytesIO()
    manifest = {
        'format': 'esp32-cloud-export/1',
        'account': ctx.account['name'],
        'created': dbmod.now(),
        'objects': [],
        'backups': [],
    }
    with tarfile.open(fileobj=buf, mode='w:gz') as tf:
        for row in rows:
            data = ctx.store.get_blob(row['blob_id'])
            if data is None:
                continue
            name = 'objects/%s' % row['key']
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mtime = row['mtime']
            tf.addfile(info, io.BytesIO(data))
            manifest['objects'].append({'key': row['key'], 'hash': row['hash'],
                                        'bytes': row['bytes'],
                                        'version': row['version'],
                                        'path': name})
        for row in backups:
            data = ctx.store.get_blob(row['blob_id'])
            if data is None:
                continue
            name = 'backups/%d.bin' % row['id']
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mtime = row['created']
            tf.addfile(info, io.BytesIO(data))
            manifest['backups'].append({'id': row['id'], 'label': row['label'],
                                        'sha256': row['sha256'],
                                        'path': name})
        blob = json.dumps(manifest, ensure_ascii=False, indent=1).encode('utf-8')
        info = tarfile.TarInfo('manifest.json')
        info.size = len(blob)
        tf.addfile(info, io.BytesIO(blob))
    body = buf.getvalue()
    bump(c, ctx, 'export', 1, len(body))
    c.commit()
    audit(ctx, 'export')
    return 200, ('raw', body, {
        'Content-Type': 'application/gzip',
        'Content-Disposition': 'attachment; filename="esp32-cloud-export.tar.gz"',
    })


def h_account_delete(ctx):
    """Delete an account and everything it owns. Admin, or the account itself
    confirmed with its password: a token is a device, not a person."""
    body = ctx.json(allow_empty=True)
    name = body.get('account')
    if not name:
        raise ApiError(400, '要带 account')
    c = ctx.store.conn()
    row = find_account_by_name(c, name)
    if row is None:
        raise ApiError(404, '没有这个账号')
    caller_ok = False
    try:
        authenticate(ctx)
        caller_ok = (ctx.account['role'] == 'admin' and ctx.account['id'] != row['id']) \
            or (ctx.account['id'] == row['id'])
    except ApiError:
        caller_ok = False
    if not caller_ok:
        check_login(ctx.store, name, body.get('password'))
    c.execute('DELETE FROM accounts WHERE id = ?', (row['id'],))
    c.commit()
    log('account deleted: %s', name)
    return 200, {'ok': True, 'deleted': name}


def h_account_create(ctx):
    require_admin(ctx)
    body = ctx.json()
    account_id = create_account(ctx.store, body.get('account') or body.get('name'),
                                body.get('password') or body.get('pass'),
                                body.get('role') or 'user')
    audit(ctx, 'account.create', None, str(account_id))
    return 200, {'ok': True, 'id': account_id}


def h_devices(ctx):
    authenticate(ctx)
    c = ctx.store.conn()
    query = 'SELECT id, name, created, last_seen, revoked FROM devices WHERE account_id = ?'
    params = [ctx.account['id']]
    if ctx.account['role'] == 'admin' and ctx.q('account'):
        target = find_account_by_name(c, ctx.q('account'))
        if target is None:
            raise ApiError(404, '没有这个账号')
        query = 'SELECT id, name, created, last_seen, revoked FROM devices WHERE account_id = ?'
        params = [target['id']]
    rows = c.execute(query + ' ORDER BY created DESC', params).fetchall()
    return 200, {'ok': True, 'devices': [
        {'id': r['id'], 'name': r['name'], 'created': r['created'],
         'lastSeen': r['last_seen'], 'revoked': bool(r['revoked'])} for r in rows]}


def h_device_revoke(ctx, device_id=None):
    authenticate(ctx)
    c = ctx.store.conn()
    row = c.execute('SELECT * FROM devices WHERE id = ?', (device_id,)).fetchone()
    if row is None:
        raise ApiError(404, '没有这台设备')
    if row['account_id'] != ctx.account['id'] and ctx.account['role'] != 'admin':
        raise ApiError(403, '不是你的设备')
    c.execute('UPDATE devices SET revoked = 1 WHERE id = ?', (device_id,))
    c.commit()
    audit(ctx, 'device.revoke', None, str(device_id))
    return 200, {'ok': True, 'id': device_id}


# ------------------------------------------------------------------- routing

ROUTES = [
    ('GET', r'^/healthz$', h_healthz),
    ('GET', r'^/api/v1/healthz$', h_healthz),
    ('POST', r'^/api/v1/login$', h_login),
    ('POST', r'^/api/v1/devices$', h_device_create),
    ('GET', r'^/api/v1/devices$', h_devices),
    ('POST', r'^/api/v1/devices/(?P<device_id>\d+)/revoke$', h_device_revoke),
    ('POST', r'^/api/v1/accounts$', h_account_create),
    ('DELETE', r'^/api/v1/accounts$', h_account_delete),
    ('GET', r'^/api/v1/whoami$', h_whoami),
    ('GET', r'^/api/v1/quota$', h_quota),
    ('GET', r'^/api/v1/sync$', h_sync_list),
    ('GET', r'^/api/v1/sync/object$', h_object_get),
    ('PUT', r'^/api/v1/sync/object$', h_object_put),
    ('DELETE', r'^/api/v1/sync/object$', h_object_delete),
    ('GET', r'^/api/v1/versions$', h_versions),
    ('GET', r'^/api/v1/versions/blob$', h_version_blob),
    ('POST', r'^/api/v1/backups$', h_backup_put),
    ('GET', r'^/api/v1/backups$', h_backup_list),
    ('GET', r'^/api/v1/backups/(?P<backup_id>\d+)$', h_backup_get),
    ('DELETE', r'^/api/v1/backups/(?P<backup_id>\d+)$', h_backup_delete),
    ('GET', r'^/api/v1/usage$', h_usage),
    ('GET', r'^/api/v1/export$', h_export),
]

_ROUTE_CACHE = None


def compile_routes():
    global _ROUTE_CACHE
    if _ROUTE_CACHE is None:
        import re
        _ROUTE_CACHE = [(m, re.compile(p), fn) for (m, p, fn) in ROUTES]
    return _ROUTE_CACHE


def dispatch(ctx):
    import re
    path = ctx.path
    allowed = []
    for method, pattern, handler in compile_routes():
        match = pattern.match(path)
        if match is None:
            continue
        if method != ctx.method:
            allowed.append(method)
            continue
        kwargs = {k: (int(v) if k.endswith('_id') else v)
                  for k, v in match.groupdict().items()}
        return handler(ctx, **kwargs)
    if allowed:
        raise ApiError(405, '这个地址只接受 ' + ', '.join(sorted(set(allowed))))
    raise ApiError(404, '没有这个接口')


class Handler(http.server.BaseHTTPRequestHandler):
    server_version = 'esp32-cloud/1'
    protocol_version = 'HTTP/1.1'

    def log_message(self, fmt, *args):
        # The default writes to stderr with the client address; keep that, but
        # drop the per-request line for /healthz (it would be all of it).
        if '/healthz' in (args[0] if args else ''):
            return
        log('%s - %s', self.address_string(), fmt % args)

    # ------------------------------------------------------------ plumbing
    def _read_body(self):
        length = self.headers.get('Content-Length')
        if length is None:
            if self.headers.get('Transfer-Encoding', '').lower() == 'chunked':
                return self._read_chunked()
            return b''
        try:
            length = int(length)
        except ValueError:
            raise ApiError(400, 'Content-Length 不是整数')
        if length < 0 or length > MAX_BODY_BYTES:
            raise ApiError(413, '请求体太大（上限 %d 字节）' % MAX_BODY_BYTES)
        return self.rfile.read(length) if length else b''

    def _read_chunked(self):
        chunks = []
        total = 0
        while True:
            line = self.rfile.readline(64).strip()
            if not line:
                break
            try:
                size = int(line, 16)
            except ValueError:
                raise ApiError(400, 'chunked 长度不对')
            if size == 0:
                self.rfile.readline(64)
                break
            total += size
            if total > MAX_BODY_BYTES:
                raise ApiError(413, '请求体太大（上限 %d 字节）' % MAX_BODY_BYTES)
            chunks.append(self.rfile.read(size))
            self.rfile.readline(64)
        return b''.join(chunks)

    def _send(self, status, payload=None, headers=None):
        if payload is None:
            body = b''
        elif isinstance(payload, tuple) and payload and payload[0] == 'raw':
            body = payload[1]
            extra = payload[2] if len(payload) > 2 else {}
            headers = dict(headers or {})
            headers.update(extra)
        else:
            body = json.dumps(payload, ensure_ascii=False).encode('utf-8')
            headers = dict(headers or {})
            headers.setdefault('Content-Type', 'application/json; charset=utf-8')
        self.send_response(status)
        for name, value in (headers or {}).items():
            self.send_header(name, value)
        self.send_header('Content-Length', str(len(body)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        if body:
            self.wfile.write(body)

    def _serve(self, method):
        started = time.time()
        try:
            self.connection.settimeout(30)
            parsed = urllib.parse.urlsplit(self.path)
            query = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
            body = self._read_body() if method in ('POST', 'PUT', 'PATCH', 'DELETE') else b''
            ctx = Context(self.server.store, method, parsed.path, query,
                          self.headers, body)
            status, payload = dispatch(ctx)
            self._send(status, payload)
            log('%s %s -> %d (%d B, %.0f ms)', method, parsed.path, status,
                len(body), (time.time() - started) * 1000.0)
        except ApiError as err:
            payload = dict(ok=False, message=err.message, **err.extra)
            try:
                self._send(err.status, payload)
            except Exception:
                pass
            log('%s %s -> %d %s', method, self.path, err.status, err.message)
        except BrokenPipeError:
            pass
        except Exception:
            log('unhandled error on %s %s\n%s', method, self.path,
                traceback.format_exc())
            try:
                self._send(500, {'ok': False, 'message': '服务端出错了'})
            except Exception:
                pass
        finally:
            self.server.store.close_connection()

    def do_GET(self):
        self._serve('GET')

    def do_POST(self):
        self._serve('POST')

    def do_PUT(self):
        self._serve('PUT')

    def do_DELETE(self):
        self._serve('DELETE')

    def do_OPTIONS(self):
        self.send_response(204)
        self.send_header('Allow', 'GET, POST, PUT, DELETE, OPTIONS')
        self.send_header('Access-Control-Allow-Methods', 'GET, POST, PUT, DELETE, OPTIONS')
        self.send_header('Access-Control-Allow-Headers', 'Authorization, Content-Type, X-Device-Token')
        self.send_header('Content-Length', '0')
        self.end_headers()


class _Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def _ctx_json(self, allow_empty=False):
    if not self.body:
        if allow_empty:
            return {}
        raise ApiError(400, '要带 JSON 正文')
    try:
        value = json.loads(self.body.decode('utf-8'))
    except Exception:
        raise ApiError(400, '正文不是 JSON')
    if not isinstance(value, dict):
        raise ApiError(400, 'JSON 正文必须是对象')
    return value


Context.json = _ctx_json


def make_server(host, port, store):
    server = _Server((host, port), Handler)
    server.store = store
    return server
