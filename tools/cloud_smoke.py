"""End-to-end smoke test of the deployed cloud backend, over public HTTPS.

Run from the Windows box: this is the same path the board takes
(https -> EdgeOne -> origin :80 -> nginx -> 127.0.0.1:8094).

Both secrets come from the command line, because neither belongs in the repo:

    python tools/cloud_smoke.py <account-password> <device-token>

Without them the run gets as far as "login 200" and then fails at "device token
works" - that is the script being honest, not the server being down.
"""
import http.client
import json
import ssl
import sys
import time

HOST = 'esp32.zuoqirun.top'
PASSWORD = sys.argv[1] if len(sys.argv) > 1 else ''
DEVICE = sys.argv[2] if len(sys.argv) > 2 else ''

fails = []


def call(method, path, body=None, token=None, headers=None):
    ctx = ssl.create_default_context()
    conn = http.client.HTTPSConnection(HOST, 443, timeout=30, context=ctx)
    hdrs = {'Accept': 'application/json'}
    if headers:
        hdrs.update(headers)
    data = None
    if body is not None:
        data = body if isinstance(body, bytes) else json.dumps(body).encode('utf-8')
        hdrs['Content-Type'] = hdrs.get('Content-Type', 'application/json')
    if token:
        hdrs['X-Device-Token'] = token
    conn.request(method, path, body=data, headers=hdrs)
    r = conn.getresponse()
    raw = r.read()
    conn.close()
    return r.status, dict(r.getheaders()), raw


def check(name, cond, detail=''):
    print(('PASS ' if cond else 'FAIL ') + name + ('  ' + detail if detail else ''))
    if not cond:
        fails.append(name)


st, hd, raw = call('GET', '/api/v1/healthz')
check('healthz 200', st == 200, raw[:80].decode('utf-8', 'replace'))

st, hd, raw = call('GET', '/api/v1/sync')
check('anonymous sync is 401', st == 401, str(st))

st, hd, raw = call('POST', '/api/v1/login', {'account': 'zuoqirun', 'password': PASSWORD})
check('login 200', st == 200, raw[:120].decode('utf-8', 'replace'))
admin = json.loads(raw)['token'] if st == 200 else ''

st, hd, raw = call('POST', '/api/v1/login', {'account': 'zuoqirun', 'password': 'wrong-pass'})
check('wrong password 401', st == 401, str(st))

st, hd, raw = call('GET', '/api/v1/whoami', token=DEVICE)
check('device token works', st == 200, raw[:100].decode('utf-8', 'replace'))

# A fresh key per run: an older run leaves a tombstone behind, and
# base=0 against a tombstone is a conflict, not a fresh start.
key = 'page.smoke%d' % (int(time.time()) % 1000000)
body = b'<h1>smoke</h1>\n'
st, hd, raw = call('PUT', '/api/v1/sync/object?key=%s&base=0&mtime=1700000000' % key,
                   body, token=DEVICE, headers={'Content-Type': 'application/octet-stream'})
ok = st == 200
ver = json.loads(raw).get('version') if ok else None
check('put object 200 v1', ok and ver == 1, raw[:120].decode('utf-8', 'replace'))

st, hd, raw = call('GET', '/api/v1/sync/object?key=' + key, token=DEVICE)
check('get object byte-exact', st == 200 and raw == body,
      '%d bytes, X-Object-Version=%s' % (len(raw), hd.get('X-Object-Version')))

st, hd, raw = call('PUT', '/api/v1/sync/object?key=%s&base=0&mtime=1700000001' % key,
                   b'<h1>other</h1>\n', token=DEVICE,
                   headers={'Content-Type': 'application/octet-stream'})
check('stale base is 409 conflict', st == 409,
      json.loads(raw).get('message', '') if raw else '')

st, hd, raw = call('PUT', '/api/v1/sync/object?key=%s&base=1&mtime=1700000002&on_conflict=archive' % key,
                   b'<h1>third</h1>\n', token=DEVICE,
                   headers={'Content-Type': 'application/octet-stream'})
check('base=1 accepted as v2', st == 200 and json.loads(raw).get('version') == 2,
      raw[:100].decode('utf-8', 'replace'))

st, hd, raw = call('GET', '/api/v1/sync', token=DEVICE)
meta = json.loads(raw) if st == 200 else {}
keys = [o['key'] for o in meta.get('objects', [])]
check('list has the object, no bodies', st == 200 and key in keys,
      '%d objects' % len(keys))

st, hd, raw = call('GET', '/api/v1/versions?key=' + key, token=DEVICE)
vers = json.loads(raw)['versions'] if st == 200 else []
check('history has 2 versions', st == 200 and len(vers) == 2,
      str([v['version'] for v in vers]))

st, hd, raw = call('GET', '/api/v1/versions/blob?key=%s&version=1' % key, token=DEVICE)
check('old version bytes come back', st == 200 and raw == body, str(st))

st, hd, raw = call('POST', '/api/v1/backups?label=smoke', b'iflytek-backup/1\nfake\n',
                   token=DEVICE, headers={'Content-Type': 'application/octet-stream'})
bid = json.loads(raw).get('id') if st == 200 else None
check('backup stored', st == 200 and bid, raw[:100].decode('utf-8', 'replace'))

st, hd, raw = call('GET', '/api/v1/backups/%d' % bid if bid else '/api/v1/backups/0',
                   token=DEVICE)
check('backup bytes are untouched', st == 200 and raw == b'iflytek-backup/1\nfake\n', str(st))

st, hd, raw = call('GET', '/api/v1/quota', token=DEVICE)
print('     quota:', raw.decode('utf-8', 'replace')[:160])

st, hd, raw = call('GET', '/api/v1/export', token=DEVICE)
check('export is a gzip tarball', st == 200 and raw[:2] == b'\x1f\x8b',
      '%d bytes' % len(raw))

st, hd, raw = call('DELETE', '/api/v1/sync/object?key=%s&base=2' % key, token=DEVICE)
check('delete writes a tombstone', st == 200 and json.loads(raw).get('deleted') is True,
      raw[:100].decode('utf-8', 'replace'))

st, hd, raw = call('GET', '/api/v1/sync/object?key=' + key, token=DEVICE)
check('tombstone reads as deleted', hd.get('X-Object-Deleted') == '1', str(st))

st, hd, raw = call('GET', '/api/v1/sync', token=admin)
check('account token also works', st == 200, str(st))

# The page relay must be exactly as it was.
st, hd, raw = call('GET', '/healthz')
check('relay /healthz still answers', st == 200, raw[:60].decode('utf-8', 'replace'))
st, hd, raw = call('GET', '/api/pages')
check('relay /api/pages still needs its key', st == 401, str(st))
st, hd, raw = call('GET', '/p/')
check('relay /p/ listing still serves', st == 200, '%d bytes' % len(raw))

for k in (key,):
    st, hd, raw = call('DELETE', '/api/v1/sync/object?key=%s&base=-1' % k, token=DEVICE)
    print('     cleanup %s -> %d' % (k, st))
for k in keys:
    if '@conflict-' in k:
        st, hd, raw = call('DELETE', '/api/v1/sync/object?key=%s&base=-1' % k, token=DEVICE)
        print('     cleanup %s -> %d' % (k, st))
if bid:
    st, hd, raw = call('DELETE', '/api/v1/backups/%d' % bid, token=DEVICE)
    print('     cleanup backup %d -> %d' % (bid, st))

print()
if fails:
    print('FAILED: %d check(s): %s' % (len(fails), ', '.join(fails)))
    sys.exit(1)
print('CLOUD SMOKE OK (all checks passed)')
