"""End-to-end tests: start the real handler on an ephemeral port, speak HTTP.

Testing through the socket rather than by calling handlers directly, because
half the defects in a service like this live in the HTTP layer: body sizes,
status codes, headers a client needs, and what happens when the same request
arrives twice.

Run: python3 cloud/tests/test_service.py   (no network, no server required)
"""

from concurrent.futures import ThreadPoolExecutor
import hashlib
import http.client
import json
import os
import shutil
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

import service   # noqa: E402
import db as dbmod  # noqa: E402


class CloudTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix='cloud-test-')
        cls.store = dbmod.Store(cls.tmp)
        cls.server = service.make_server('127.0.0.1', 0, cls.store)
        cls.port = cls.server.server_address[1]
        cls.thread = threading.Thread(target=cls.server.serve_forever, daemon=True)
        cls.thread.start()
        service.create_account(cls.store, 'admin', 'admin-pass-1', 'admin')
        service.create_account(cls.store, 'other', 'other-pass-1', 'user')
        cls.admin = cls.login('admin', 'admin-pass-1')
        cls.other = cls.login('other', 'other-pass-1')

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.store.close_connection()
        shutil.rmtree(cls.tmp, ignore_errors=True)

    # ------------------------------------------------------------- helpers
    @classmethod
    def login(cls, account, password, device='test'):
        status, _, data = cls.call('POST', '/api/v1/login',
                                   {'account': account, 'password': password,
                                    'device': device})
        assert status == 200, (status, data)
        return json.loads(data)['token']

    @classmethod
    def call(cls, method, path, body=None, token=None, headers=None):
        conn = http.client.HTTPConnection('127.0.0.1', cls.port, timeout=20)
        hdrs = dict(headers or {})
        if token:
            hdrs['Authorization'] = 'Bearer ' + token
        payload = body
        if body is not None and not isinstance(body, (bytes, bytearray)):
            payload = json.dumps(body, ensure_ascii=False).encode('utf-8')
            hdrs['Content-Type'] = 'application/json'
        conn.request(method, path, body=payload, headers=hdrs)
        resp = conn.getresponse()
        data = resp.read()
        info = dict(resp.getheaders())
        conn.close()
        return resp.status, info, data

    def put(self, key, body, base=None, token=None, extra=''):
        if isinstance(body, str):
            body = body.encode('utf-8')
        import urllib.parse
        # Quote the key: one of the tests deliberately sends a space, and
        # http.client refuses a control character in the request line before the
        # server ever sees it.
        q = '/api/v1/sync/object?key=%s&mtime=1700000000%s' % (
            urllib.parse.quote(key, safe=''), extra)
        if base is not None:
            q += '&base=%d' % base
        return self.call('PUT', q, body, token or self.admin)

    # --------------------------------------------------------------- tests
    def test_healthz(self):
        status, _, data = self.call('GET', '/healthz')
        self.assertEqual(status, 200)
        self.assertTrue(json.loads(data)['ok'])

    def test_login_field_names(self):
        for body in ({'user': 'admin', 'password': 'admin-pass-1'},
                     {'account': 'admin', 'pass': 'admin-pass-1'},
                     {'name': 'admin', 'password': 'admin-pass-1'}):
            status, _, data = self.call('POST', '/api/v1/login', body)
            self.assertEqual(status, 200, body)
            self.assertTrue(json.loads(data)['token'])
        status, _, data = self.call('POST', '/api/v1/login',
                                    {'password': 'admin-pass-1'})
        self.assertEqual(status, 400)
        self.assertIn('account', data.decode('utf-8'))
        status, _, data = self.call('POST', '/api/v1/login', {'name': 'admin'})
        self.assertEqual(status, 400)
        self.assertIn('password', data.decode('utf-8'))

    def test_login_rules(self):
        status, _, data = self.call('POST', '/api/v1/login',
                                    {'account': 'admin', 'password': 'wrong-pass'})
        self.assertEqual(status, 401)
        self.assertIn('账号或密码不对', data.decode('utf-8'))
        status, _, _ = self.call('POST', '/api/v1/login',
                                 {'account': 'nobody', 'password': 'whatever'})
        self.assertEqual(status, 401)
        status, _, data = self.call('GET', '/api/v1/quota')
        self.assertEqual(status, 401)
        self.assertTrue(json.loads(data)['need_login'])
        status, _, data = self.call('GET', '/api/v1/quota', token=self.admin)
        self.assertEqual(status, 200)
        self.assertEqual(json.loads(data)['objectsMax'], 2000)

    def test_device_tokens_are_separate_and_revocable(self):
        status, _, data = self.call('POST', '/api/v1/devices',
                                    {'account': 'other', 'password': 'other-pass-1',
                                     'name': 'second-board'})
        self.assertEqual(status, 200)
        token = json.loads(data)['token']
        device_id = json.loads(data)['deviceId']
        status, _, _ = self.call('GET', '/api/v1/whoami', token=token)
        self.assertEqual(status, 200)
        status, _, _ = self.call('POST', '/api/v1/devices/%d/revoke' % device_id,
                                 {}, token=self.other)
        self.assertEqual(status, 200)
        status, _, data = self.call('GET', '/api/v1/whoami', token=token)
        self.assertEqual(status, 403)
        self.assertIn('吊销', data.decode('utf-8'))
        # the account's first token still works: revoking one device must not
        # log the others out
        self.assertEqual(self.call('GET', '/api/v1/whoami', token=self.other)[0], 200)

    def test_put_get_round_trip(self):
        status, _, data = self.put('page.round', 'hello there')
        self.assertEqual(status, 200)
        info = json.loads(data)
        self.assertEqual(info['version'], 1)
        self.assertEqual(info['bytes'], 11)
        status, headers, data = self.call('GET', '/api/v1/sync/object?key=page.round',
                                          token=self.admin)
        self.assertEqual(status, 200)
        self.assertEqual(data, b'hello there')
        self.assertEqual(headers['X-Object-Version'], '1')
        self.assertEqual(headers['X-Object-Hash'], info['hash'])

    def test_listing_has_metadata_not_bodies(self):
        self.put('page.listed', 'x' * 100)
        status, _, data = self.call('GET', '/api/v1/sync', token=self.admin)
        self.assertEqual(status, 200)
        payload = json.loads(data)
        entry = [o for o in payload['objects'] if o['key'] == 'page.listed'][0]
        self.assertEqual(entry['bytes'], 100)
        self.assertNotIn('body', entry)
        self.assertNotIn('body', payload)

    def test_listing_says_when_it_is_truncated(self):
        """A board that receives a silently cut listing would think the missing
        objects do not exist and push its own copies over them. The page size is
        a server detail; the truncation is not."""
        service.create_account(self.store, 'bulk', 'bulk-pass-1', 'user')
        token = self.login('bulk', 'bulk-pass-1', device='bulk')
        for i in range(service.LIST_LIMIT + 3):
            status, _, data = self.put('page.bulk%03d' % i, b'x', token=token)
            self.assertEqual(status, 200, data)
        status, _, data = self.call('GET', '/api/v1/sync', token=token)
        self.assertEqual(status, 200)
        payload = json.loads(data)
        self.assertEqual(len(payload['objects']), service.LIST_LIMIT)
        self.assertTrue(payload['truncated'])
        self.assertEqual(payload['limit'], service.LIST_LIMIT)

        # 另一侧：正好一页时不能误报。
        service.create_account(self.store, 'edge', 'edge-pass-1', 'user')
        edge = self.login('edge', 'edge-pass-1', device='edge')
        for i in range(service.LIST_LIMIT):
            status, _, data = self.put('page.edge%03d' % i, b'x', token=edge)
            self.assertEqual(status, 200, data)
        status, _, data = self.call('GET', '/api/v1/sync', token=edge)
        payload = json.loads(data)
        self.assertEqual(len(payload['objects']), service.LIST_LIMIT)
        self.assertFalse(payload['truncated'])

    def test_identical_write_does_not_burn_a_version(self):
        self.put('page.same', 'unchanged')
        first = json.loads(self.put('page.same', 'unchanged')[2])
        self.assertTrue(first.get('unchanged'))
        self.assertEqual(first['version'], 1)

    def test_stale_base_is_refused_and_can_be_archived(self):
        started = json.loads(self.put('page.conflict', 'v1')[2])
        self.put('page.conflict', 'v2', base=started['version'])
        status, _, data = self.put('page.conflict', 'v3', base=started['version'])
        self.assertEqual(status, 409)
        payload = json.loads(data)
        self.assertTrue(payload['conflict'])
        self.assertEqual(payload['remote']['hash'] and True, True)
        status, _, data = self.put('page.conflict', 'v3', base=started['version'],
                                   extra='&on_conflict=archive')
        self.assertEqual(status, 200)
        archived = json.loads(data)
        self.assertTrue(archived['key'].startswith('page.conflict@conflict-'))
        # the live key keeps the newer content
        _, _, data = self.call('GET', '/api/v1/sync/object?key=page.conflict',
                               token=self.admin)
        self.assertEqual(data, b'v2')

    def test_full_length_conflicting_key_keeps_original_and_every_archive(self):
        key = 'page.' + 'n' * (dbmod.KEY_MAX - len('page.'))
        self.assertEqual(self.put(key, 'current', base=0)[0], 200)
        with patch.object(dbmod, 'now', return_value=1700000000):
            archived = [json.loads(self.put(key, body, base=0, extra='&on_conflict=archive')[2])
                        for body in ('first', 'second', 'second')]
        first, second, repeat = [item['archived'] for item in archived]
        self.assertNotEqual(first, second)
        self.assertNotEqual(first, key)
        self.assertEqual(second, repeat)
        self.assertTrue(archived[2]['unchanged'])
        for name, expected in ((key, b'current'), (first, b'first'), (second, b'second')):
            self.assertLessEqual(len(name), dbmod.KEY_MAX)
            self.assertEqual(self.call('GET', '/api/v1/sync/object?key=' + name,
                                       token=self.admin)[2], expected)

    def test_same_base_concurrent_writes_have_one_winner(self):
        key = 'page.parallel'
        self.assertEqual(self.put(key, 'v1', base=0)[0], 200)
        writers = 6
        start = threading.Barrier(writers)

        def send(value):
            start.wait(timeout=10)
            return self.put(key, 'v2 from %d' % value, base=1)[0]

        with ThreadPoolExecutor(max_workers=writers) as pool:
            self.assertEqual(sorted(pool.map(send, range(writers))), [200] + [409] * (writers - 1))
        _, _, data = self.call('GET', '/api/v1/versions?key=' + key, token=self.admin)
        self.assertEqual([v['version'] for v in json.loads(data)['versions']], [2, 1])

    def test_delete_is_a_tombstone(self):
        info = json.loads(self.put('page.gone', 'bye')[2])
        status, _, data = self.call('DELETE', '/api/v1/sync/object?key=page.gone',
                                    token=self.admin)
        self.assertEqual(status, 200)
        payload = json.loads(data)
        self.assertTrue(payload['deleted'])
        self.assertEqual(payload['version'], info['version'] + 1)
        # A tombstone reads back as 200 with zero bytes and a header, because
        # "deleted" and "never existed" lead to opposite decisions on the board.
        status, headers, data = self.call(
            'GET', '/api/v1/sync/object?key=page.gone', token=self.admin)
        self.assertEqual(status, 200)
        self.assertEqual(data, b'')
        self.assertEqual(headers.get('X-Object-Deleted'), '1')
        status, _, _ = self.call('GET', '/api/v1/sync/object?key=page.never',
                                 token=self.admin)
        self.assertEqual(status, 404)
        _, _, data = self.call('GET', '/api/v1/sync', token=self.admin)
        entry = [o for o in json.loads(data)['objects'] if o['key'] == 'page.gone'][0]
        self.assertTrue(entry['deleted'])
        self.assertEqual(entry['bytes'], 0)

    def test_tombstones_can_be_pruned(self):
        self.put('page.prune', 'here then gone')
        self.call('DELETE', '/api/v1/sync/object?key=page.prune', token=self.admin)
        # Nothing is old enough yet.
        self.assertEqual(self.store.prune_tombstones(86400, dry_run=True), 0)
        # Pretend a month passed: then the row is a graveyard entry, not news.
        ghosts = self.store.prune_tombstones(0, dry_run=True)
        self.assertGreaterEqual(ghosts, 1)
        self.assertEqual(self.store.prune_tombstones(0), ghosts)
        _, _, data = self.call('GET', '/api/v1/sync', token=self.admin)
        keys = [o['key'] for o in json.loads(data)['objects']]
        self.assertNotIn('page.prune', keys)

    def test_versions_and_history_blob(self):
        info = json.loads(self.put('page.history', 'one')[2])
        self.put('page.history', 'two')
        _, _, data = self.call('GET', '/api/v1/versions?key=page.history',
                               token=self.admin)
        versions = json.loads(data)['versions']
        self.assertEqual([v['version'] for v in versions], [2, 1])
        _, _, data = self.call('GET', '/api/v1/versions/blob?key=page.history&version=1',
                               token=self.admin)
        self.assertEqual(data, b'one')
        self.assertEqual(info['version'], 1)

    def test_history_is_bounded(self):
        for i in range(service.VERSIONS_KEEP + 4):
            self.put('page.many', 'v%d' % i)
        _, _, data = self.call('GET', '/api/v1/versions?key=page.many',
                               token=self.admin)
        versions = json.loads(data)['versions']
        self.assertEqual(len(versions), service.VERSIONS_KEEP)
        newest = max(v['version'] for v in versions)
        self.assertEqual(newest, service.VERSIONS_KEEP + 4)
        # The oldest kept version is exactly the newest minus the window, so a
        # bounded history drops the beginning, not the end.
        oldest = min(v['version'] for v in versions)
        self.assertEqual(oldest, service.VERSIONS_KEEP + 4 - service.VERSIONS_KEEP + 1)

    def test_tenant_isolation(self):
        self.put('page.mine', 'secret', token=self.admin)
        status, _, _ = self.call('GET', '/api/v1/sync/object?key=page.mine',
                                 token=self.other)
        self.assertEqual(status, 404)
        _, _, data = self.call('GET', '/api/v1/sync', token=self.other)
        keys = [o['key'] for o in json.loads(data)['objects']]
        self.assertNotIn('page.mine', keys)

    def test_key_rules(self):
        for bad in ('../evil', '/abs', 'star*', 'back\\slash', 'has space', ''):
            status, _, data = self.put(bad, 'x')
            self.assertEqual(status, 400, bad)
        status, _, data = self.put('kbc0abc0100', 'chunk')
        self.assertEqual(status, 200)

    def test_quota_refuses_before_writing(self):
        c = self.store.conn()
        c.execute('UPDATE accounts SET bytes_max = 300 WHERE name = ?', ('other',))
        c.commit()
        big = 'y' * 400
        status, _, data = self.put('page.big', big, token=self.other)
        self.assertEqual(status, 413)
        # The per-object ceiling fires before the account ceiling, so the
        # message names the size, not the quota.
        self.assertIn('300 字节', data.decode('utf-8'))
        c.execute('UPDATE accounts SET bytes_max = 67108864 WHERE name = ?', ('other',))
        c.commit()

    def test_quota_counts_only_live_objects_and_net_bytes(self):
        account = 'tight-quota'
        service.create_account(self.store, account, 'tight-pass-1')
        c = self.store.conn()
        c.execute('UPDATE accounts SET bytes_max=5, objects_max=1 WHERE name=?', (account,))
        c.commit()
        token = self.login(account, 'tight-pass-1')
        original = 'page.tight-original'
        other = 'page.tight-other'
        self.assertEqual(self.put(original, 'aaaaa', token=token)[0], 200)
        self.assertTrue(json.loads(self.put(original, 'aaaaa', token=token)[2])['unchanged'])
        self.assertEqual(self.put(original, 'bbbbb', token=token)[0], 200)
        self.assertEqual(self.call('DELETE', '/api/v1/sync/object?key=' + original, token=token)[0], 200)
        self.assertEqual(self.put(other, 'x', token=token)[0], 200)
        self.assertEqual(self.put(original, 'c', token=token)[0], 413)

    def test_backups(self):
        status, _, data = self.call('POST', '/api/v1/backups?label=night&entries=47',
                                    b'iflytek-backup/1\nfake', self.admin)
        self.assertEqual(status, 200)
        info = json.loads(data)
        self.assertEqual(info['bytes'], len(b'iflytek-backup/1\nfake'))
        _, _, data = self.call('GET', '/api/v1/backups', token=self.admin)
        listed = json.loads(data)['backups']
        self.assertTrue(any(b['label'] == 'night' for b in listed))
        _, headers, data = self.call('GET', '/api/v1/backups/%d' % info['id'],
                                     token=self.admin)
        self.assertEqual(data, b'iflytek-backup/1\nfake')
        self.assertEqual(headers['X-Backup-Sha256'], info['sha256'])
        status, _, _ = self.call('DELETE', '/api/v1/backups/%d' % info['id'],
                                 token=self.admin)
        self.assertEqual(status, 200)
        status, _, _ = self.call('GET', '/api/v1/backups/%d' % info['id'],
                                 token=self.admin)
        self.assertEqual(status, 404)

    def test_backup_retention_keeps_newest(self):
        for i in range(service.BACKUPS_KEEP + 3):
            self.call('POST', '/api/v1/backups?label=r%d' % i, b'pkg-%d' % i, self.admin)
        _, _, data = self.call('GET', '/api/v1/backups', token=self.admin)
        self.assertLessEqual(len(json.loads(data)['backups']), service.BACKUPS_KEEP)

    def test_export_is_a_readable_tarball(self):
        import tarfile
        import io
        self.put('page.exported', 'in the box')
        status, headers, data = self.call('GET', '/api/v1/export', token=self.admin)
        self.assertEqual(status, 200)
        self.assertEqual(headers['Content-Type'], 'application/gzip')
        with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as tf:
            names = tf.getnames()
            self.assertIn('manifest.json', names)
            manifest = json.loads(tf.extractfile('manifest.json').read().decode('utf-8'))
            keys = [o['key'] for o in manifest['objects']]
            self.assertIn('page.exported', keys)
            body = tf.extractfile('objects/page.exported').read()
            self.assertEqual(body, b'in the box')

    def test_usage_records_counts(self):
        _, _, data = self.call('GET', '/api/v1/usage', token=self.admin)
        kinds = {u['kind'] for u in json.loads(data)['usage']}
        self.assertIn('sync.upload', kinds)
        self.assertIn('sync.download', kinds)

    def test_oversize_object_refused(self):
        status, _, data = self.put('page.huge', 'z' * (service.MAX_OBJECT_BYTES + 1))
        self.assertEqual(status, 413)

    def test_empty_body_refused(self):
        status, _, _ = self.put('page.empty', b'')
        self.assertEqual(status, 400)

    def test_unknown_route_and_method(self):
        status, _, data = self.call('GET', '/api/v1/nope')
        self.assertEqual(status, 404)
        status, _, data = self.call('POST', '/api/v1/sync')
        self.assertEqual(status, 405)

    def test_bad_key_header_is_401_not_500(self):
        status, _, data = self.call('GET', '/api/v1/sync', token='not-a-token')
        self.assertEqual(status, 401)

    def test_gc_keeps_referenced_blobs(self):
        self.put('page.kept', 'keep me')
        removed = self.store.gc_blobs()
        self.assertGreaterEqual(removed, 0)
        _, _, data = self.call('GET', '/api/v1/sync/object?key=page.kept',
                               token=self.admin)
        self.assertEqual(data, b'keep me')

    def test_gc_reclaims_legacy_positive_ref_after_backup_delete(self):
        body = b'unique backup body for garbage collection'
        sha = hashlib.sha256(body).hexdigest()
        _, _, data = self.call('POST', '/api/v1/backups?label=gc-only', body, self.admin)
        backup_id = json.loads(data)['id']
        self.assertEqual(self.call('DELETE', '/api/v1/backups/%d' % backup_id,
                                   token=self.admin)[0], 200)
        c = self.store.conn()
        c.execute('UPDATE blobs SET refs=10 WHERE sha256=?', (sha,))
        c.commit()
        self.assertTrue(os.path.isfile(self.store.blob_path(sha)))
        self.assertGreaterEqual(self.store.gc_blobs(dry_run=True), 1)
        self.assertGreaterEqual(self.store.gc_blobs(), 1)
        self.assertFalse(os.path.exists(self.store.blob_path(sha)))
        self.assertIsNone(c.execute('SELECT id FROM blobs WHERE sha256=?', (sha,)).fetchone())

    def test_account_delete_removes_everything(self):
        service.create_account(self.store, 'doomed', 'doomed-pass-1', 'user')
        token = self.login('doomed', 'doomed-pass-1')
        self.put('page.doomed', 'gone soon', token=token)
        status, _, data = self.call('DELETE', '/api/v1/accounts',
                                    {'account': 'doomed',
                                     'password': 'doomed-pass-1'})
        self.assertEqual(status, 200)
        c = self.store.conn()
        rows = c.execute('SELECT COUNT(*) AS n FROM objects o JOIN accounts a '
                         'ON a.id = o.account_id WHERE a.name = ?',
                         ('doomed',)).fetchone()
        self.assertEqual(rows['n'], 0)


if __name__ == '__main__':
    unittest.main(verbosity=2)
