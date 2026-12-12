"""Command line: serve, and the few admin actions that must work without a
running web server (bootstrap, account creation, blob collection).

`python3 -m cloud.main init` and `account-add` are the only way in: the service
ships with no default password, because a default password is a published
password. Deploying it means running one command on the server once.
"""

import argparse
import getpass
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import authz          # noqa: E402
import db as dbmod    # noqa: E402
import service        # noqa: E402


def cmd_init(args):
    store = dbmod.Store(args.data)
    print(json.dumps({'ok': True, 'dataDir': store.data_dir,
                      'db': store.db_path, 'blobDir': store.blob_dir},
                     ensure_ascii=False))


def cmd_account_add(args):
    store = dbmod.Store(args.data)
    password = args.password
    if not password:
        password = getpass.getpass('password for %s: ' % args.name)
    account_id = service.create_account(store, args.name, password, args.role)
    print(json.dumps({'ok': True, 'id': account_id, 'name': args.name,
                      'role': args.role}, ensure_ascii=False))


def cmd_account_list(args):
    store = dbmod.Store(args.data)
    rows = store.conn().execute(
        'SELECT id, name, role, created, disabled, objects_max, bytes_max '
        'FROM accounts ORDER BY id').fetchall()
    for row in rows:
        used_n, used_b = store.account_usage(row['id'])
        print('%3d  %-20s %-6s objects %d/%d  bytes %d/%d%s' % (
            row['id'], row['name'], row['role'], used_n, row['objects_max'],
            used_b, row['bytes_max'], '  (disabled)' if row['disabled'] else ''))


def cmd_account_delete(args):
    store = dbmod.Store(args.data)
    c = store.conn()
    row = service.find_account_by_name(c, args.name)
    if row is None:
        print('no such account', file=sys.stderr)
        return 1
    c.execute('DELETE FROM accounts WHERE id = ?', (row['id'],))
    c.commit()
    print(json.dumps({'ok': True, 'deleted': args.name}, ensure_ascii=False))
    return 0


def cmd_device_add(args):
    store = dbmod.Store(args.data)
    c = store.conn()
    row = service.find_account_by_name(c, args.account)
    if row is None:
        print('no such account', file=sys.stderr)
        return 1
    device_id, token = service.issue_device(store, row['id'], args.name)
    print(json.dumps({'ok': True, 'deviceId': device_id, 'token': token,
                      'account': args.account, 'name': args.name},
                     ensure_ascii=False))
    return 0


def cmd_device_list(args):
    store = dbmod.Store(args.data)
    rows = store.conn().execute(
        'SELECT d.id, d.name, d.created, d.last_seen, d.revoked, a.name AS account '
        'FROM devices d JOIN accounts a ON a.id = d.account_id ORDER BY d.id').fetchall()
    for row in rows:
        print('%3d  %-20s %-16s created %d last %d%s' % (
            row['id'], row['account'], row['name'], row['created'],
            row['last_seen'], '  (revoked)' if row['revoked'] else ''))
    return 0


def cmd_device_revoke(args):
    store = dbmod.Store(args.data)
    c = store.conn()
    c.execute('UPDATE devices SET revoked = 1 WHERE id = ?', (args.id,))
    c.commit()
    print(json.dumps({'ok': True, 'revoked': args.id}))
    return 0


def cmd_gc(args):
    store = dbmod.Store(args.data)
    tombstones = store.prune_tombstones(args.tombstone_days * 86400,
                                       dry_run=args.dry_run)
    blobs = store.gc_blobs(dry_run=args.dry_run)
    store.close_connection()
    print(json.dumps({'ok': True, 'dryRun': bool(args.dry_run),
                      'blobs': blobs, 'tombstones': tombstones,
                      'tombstoneDays': args.tombstone_days}, ensure_ascii=False))


def cmd_serve(args):
    store = dbmod.Store(args.data)
    httpd = service.make_server(args.host, args.port, store)
    print('[cloud] listening on %s:%d, data %s'
          % (args.host, args.port, store.data_dir), flush=True)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        httpd.server_close()
    return 0


def cmd_selftest(args):
    """One shot end-to-end check against a running instance."""
    import http.client
    import time

    host, port = args.host, args.port
    conn = http.client.HTTPConnection(host, port, timeout=15)

    def call(method, path, body=None, headers=None):
        hdrs = dict(headers or {})
        if body is not None and not isinstance(body, bytes):
            body = json.dumps(body).encode('utf-8')
            hdrs['Content-Type'] = 'application/json'
        conn.request(method, path, body=body, headers=hdrs)
        resp = conn.getresponse()
        data = resp.read()
        return resp.status, dict(resp.getheaders()), data

    status, _, _ = call('GET', '/healthz')
    print('healthz', status)
    status, _, data = call('POST', '/api/v1/login',
                           {'account': args.account, 'password': args.password,
                            'device': 'selftest'})
    print('login', status, data[:120])
    if status != 200:
        return 1
    token = json.loads(data)['token']
    auth = {'Authorization': 'Bearer ' + token}
    key = 'selftest.cli'
    body = ('hello %d' % int(time.time())).encode('utf-8')
    status, hdrs, data = call('PUT', '/api/v1/sync/object?key=%s&mtime=1' % key,
                              body, auth)
    print('put', status, data[:160])
    version = json.loads(data).get('version') if status == 200 else 0
    status, hdrs, data = call('GET', '/api/v1/sync/object?key=%s' % key, None, auth)
    print('get', status, resp_len := len(data), data[:40])
    status, _, data = call('PUT', '/api/v1/sync/object?key=%s&base=%d' % (key, version - 1),
                           b'stale', auth)
    print('stale put (expect 409)', status, data[:120])
    status, _, data = call('DELETE', '/api/v1/sync/object?key=%s' % key, None, auth)
    print('delete', status, data[:120])
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(prog='esp32-cloud')
    parser.add_argument('--data', default=os.environ.get('ESP32_CLOUD_DATA', '/var/lib/esp32-cloud'))
    sub = parser.add_subparsers(dest='cmd', required=True)

    p = sub.add_parser('init', help='create the database and blob directory')
    p.set_defaults(func=cmd_init)

    p = sub.add_parser('serve', help='run the HTTP service')
    p.add_argument('--host', default='127.0.0.1')
    p.add_argument('--port', type=int, default=8094)
    p.set_defaults(func=cmd_serve)

    p = sub.add_parser('account-add')
    p.add_argument('name')
    p.add_argument('--password')
    p.add_argument('--role', default='user', choices=['admin', 'user'])
    p.set_defaults(func=cmd_account_add)

    p = sub.add_parser('account-list')
    p.set_defaults(func=cmd_account_list)

    p = sub.add_parser('account-delete')
    p.add_argument('name')
    p.set_defaults(func=cmd_account_delete)

    p = sub.add_parser('device-add')
    p.add_argument('account')
    p.add_argument('--name', default='board')
    p.set_defaults(func=cmd_device_add)

    p = sub.add_parser('device-list')
    p.set_defaults(func=cmd_device_list)

    p = sub.add_parser('device-revoke')
    p.add_argument('id', type=int)
    p.set_defaults(func=cmd_device_revoke)

    p = sub.add_parser('gc')
    p.add_argument('--dry-run', action='store_true')
    p.add_argument('--tombstone-days', type=int, default=30,
                   help='删除的墓碑留多久（天）；0 表示这次全清')
    p.set_defaults(func=cmd_gc)

    p = sub.add_parser('selftest')
    p.add_argument('--host', default='127.0.0.1')
    p.add_argument('--port', type=int, default=8094)
    p.add_argument('--account', default='admin')
    p.add_argument('--password', required=True)
    p.set_defaults(func=cmd_selftest)

    args = parser.parse_args(argv)
    return args.func(args) or 0


if __name__ == '__main__':
    sys.exit(main())
