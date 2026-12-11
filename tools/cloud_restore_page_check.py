"""Check the "restore from the cloud" card on a real board.

The page is one thing, the endpoints behind it are another; this proves both and
that they agree. It also runs the exact request the buttons make (a dry run),
because a card whose buttons hit the wrong path or the wrong parameter name is
worse than no card: it looks like a feature.

Usage: python tools/cloud_restore_page_check.py [board-ip]
"""
import os
import http.client
import json
import re
import sys
import time

_RAW = sys.argv[1] if len(sys.argv) > 1 else os.environ.get('ESP32_HOST', '192.168.1.63')
# http.client wants a bare host; the environment carries a URL more often than not.
HOST = _RAW.replace('http://', '').replace('https://', '').rstrip('/')
ADMIN = ('admin', 'iflytek2026')
BOB = ('bob', 'bob123456')
OUT = []
FAILED = []


def say(line):
    OUT.append(line)
    print(line)


def check(ok, what, detail=''):
    if ok:
        say('  ok   %s' % what)
    else:
        say('  FAIL %s%s' % (what, (' :: ' + detail) if detail else ''))
        FAILED.append(what)


def call(method, path, body=None, cookie=None, tries=4):
    last = None
    for _ in range(tries):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=30)
            hdrs = {}
            if cookie:
                hdrs['Cookie'] = cookie
            raw = None
            if body is not None:
                raw = body if isinstance(body, str) else json.dumps(body)
                hdrs['Content-Type'] = 'application/json'
            c.request(method, path, body=raw, headers=hdrs)
            r = c.getresponse()
            data = r.read()
            out = (r.status, dict(r.getheaders()), data)
            c.close()
            return out
        except (http.client.HTTPException, OSError) as e:
            last = e
            time.sleep(1)
    raise RuntimeError('%s %s: %s' % (method, path, last))


def login(user, password):
    for _ in range(4):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=20)
            c.request('POST', '/api/login', json.dumps({'user': user, 'pass': password}),
                      {'Content-Type': 'application/json'})
            r = c.getresponse()
            r.read()
            sc = r.getheader('Set-Cookie') or ''
            c.close()
            if r.status == 200 and sc:
                return sc.split(';')[0]
        except (http.client.HTTPException, OSError):
            pass
        time.sleep(1)
    raise RuntimeError('login failed for %s' % user)


def js_obj(raw):
    try:
        return json.loads(raw.decode('utf-8', 'replace'))
    except ValueError:
        return None


admin = login(*ADMIN)
say('admin login ok')

st, hdrs, data = call('GET', '/backup', cookie=admin)
page = data.decode('utf-8', 'replace')
check(st == 200, '/backup answers 200', 'got %s' % st)
check(len(data) > 8000, 'page is a real page (%d B)' % len(data))

for needle in ('id="clList"', 'id="clRows"', 'id="clMsg"', '/api/cloud/backups',
               '/api/cloud/restore'):
    check(needle in page, 'page contains %s' % needle)

# Every element the script reaches for has to exist, or the card dies with a
# TypeError the moment it loads -- and only on the device, never in review.
used = set(re.findall(r"getElementById\(['\"]([A-Za-z0-9_]+)['\"]\)", page))
declared = set(re.findall(r'id="([A-Za-z0-9_]+)"', page))
missing = sorted(used - declared)
check(not missing, 'every getElementById has its element', ','.join(missing))

st, _, data = call('GET', '/api/cloud/backups', cookie=admin)
listing = js_obj(data)
check(st == 200 and isinstance(listing, dict) and listing.get('ok') is True,
      '/api/cloud/backups answers ok', (data[:120].decode('utf-8', 'replace')))
backups = (listing or {}).get('backups') or []
check(isinstance(backups, list) and len(backups) > 0, 'cloud has at least one backup')
for b in backups[:3]:
    check(isinstance(b.get('id'), int) and isinstance(b.get('bytes'), int),
          'listing entry %s has id and bytes' % b.get('id'))

if backups:
    newest = backups[0]['id']
    st, _, data = call('POST', '/api/cloud/restore?id=%d&dry=1' % newest, body={}, cookie=admin)
    dry = js_obj(data) or {}
    check(st == 200 and dry.get('ok') is True, 'dry run of #%d answers ok' % newest,
          data[:140].decode('utf-8', 'replace'))
    check(dry.get('dryRun') is True, 'dry run really reports itself as a dry run')
    for key in ('added', 'overwritten', 'skipped', 'refused', 'bytes'):
        check(isinstance(dry.get(key), int), 'dry run reports %s' % key)
    check(dry.get('bytes', 0) > 0, 'dry run names the package size (%s B)' % dry.get('bytes'))

    # A package that is not there must say so, not pretend to have restored.
    st, _, data = call('POST', '/api/cloud/restore?id=999999', body={}, cookie=admin)
    bad = js_obj(data) or {}
    why = bad.get('why') or bad.get('message') or ''
    check(st == 502 and bad.get('ok') is False and why, 'unknown id is refused with a reason',
          data[:140].decode('utf-8', 'replace'))

st, _, data = call('POST', '/api/cloud/restore', body={}, cookie=admin)
noid = js_obj(data) or {}
why = noid.get('why') or noid.get('message') or ''
check(st == 502 and why, 'missing id is refused with a reason',
      data[:140].decode('utf-8', 'replace'))

bob = login(*BOB)
st, _, data = call('GET', '/backup', cookie=bob)
check(st in (401, 403, 302, 303), 'bob cannot open /backup', 'got %s' % st)
st, _, data = call('GET', '/api/cloud/backups', cookie=bob)
check(st in (401, 403, 302, 303), 'bob cannot list cloud backups', 'got %s' % st)

open('tools/cloud_restore_page_check.log', 'w', encoding='utf-8').write('\n'.join(OUT) + '\n')
print()
if FAILED:
    print('CLOUD RESTORE PAGE FAILED (%d check(s))' % len(FAILED))
    sys.exit(1)
print('CLOUD RESTORE PAGE OK (%d checks)' % len(OUT))
