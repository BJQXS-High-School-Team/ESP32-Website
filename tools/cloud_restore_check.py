"""Check the two new cloud-restore routes on the board.

Run: python tools/tmp_restore_check.py
"""

import http.cookiejar
import json
import re
import sys
import time
import urllib.error
import urllib.request

BASE = 'http://192.168.1.53'
USER, PASS = 'admin', 'iflytek2026'

jar = http.cookiejar.CookieJar()
op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))


def call(path, method='GET', body=None, timeout=240, retries=6):
    data = None
    headers = {}
    if body is not None:
        data = json.dumps(body).encode()
        headers['Content-Type'] = 'application/json'
    for attempt in range(retries):
        try:
            req = urllib.request.Request(BASE + path, data=data, headers=headers, method=method)
            with op.open(req, timeout=timeout) as r:
                return r.status, r.read().decode('utf-8', 'replace')
        except urllib.error.HTTPError as exc:
            return exc.code, exc.read().decode('utf-8', 'replace')
        except Exception as exc:
            if attempt == retries - 1:
                return 0, str(exc)
            time.sleep(2)


fails = []


def check(ok, what, detail=''):
    print(('PASS ' if ok else 'FAIL ') + what + ((' :: ' + detail) if detail and not ok else ''))
    if not ok:
        fails.append(what)


def login():
    for _ in range(20):
        status, body = call('/api/login', 'POST', {'user': USER, 'pass': PASS})
        if status == 200:
            return True
        time.sleep(2)
    return False


check(login(), 'login')

status, body = call('/api/cloud/backups')
check(status == 200, 'GET /api/cloud/backups 200', '%s %s' % (status, body[:200]))
try:
    listed = json.loads(body)
except Exception:
    listed = {}
backups = listed.get('backups') or []
check(listed.get('ok') is True and len(backups) > 0, 'cloud lists at least one backup', body[:200])
print('  backups:', [(b.get('id'), b.get('bytes')) for b in backups][:5])

newest = max((b.get('id') or 0) for b in backups) if backups else 0
check(newest > 0, 'newest backup has an id', str(newest))

status, body = call('/api/cloud/restore?id=%d&dry=1' % newest, 'POST', {})
check(status == 200, 'dry restore 200', '%s %s' % (status, body[:200]))
try:
    dry = json.loads(body)
except Exception:
    dry = {}
check(dry.get('ok') is True, 'dry restore ok', body[:200])
check(dry.get('dryRun') is True, 'dry flag echoed', body[:200])
check(dry.get('bytes', 0) > 0, 'dry restore fetched the package', body[:200])
check(dry.get('refused', -1) == 0, 'nothing refused', body[:200])
check(dry.get('skipped', 0) > 0, 'dry run found already-current objects', body[:200])
print('  dry:', {k: dry.get(k) for k in ('bytes', 'added', 'overwritten', 'skipped', 'refused')})

status, body = call('/api/cloud/restore?id=999999&dry=1', 'POST', {})
check(status == 502, 'unknown id is a failure', '%s %s' % (status, body[:160]))
check('没有这一份' in body, 'unknown id says why', body[:160])

status, body = call('/api/cloud/restore?id=0', 'POST', {})
check(status == 502 and 'id' in body, 'missing id is explained', '%s %s' % (status, body[:160]))

# A real restore of the newest package: apply() only writes, it never erases, so this
# is safe to run on the live board.
status, body = call('/api/cloud/restore?id=%d' % newest, 'POST', {})
check(status == 200, 'real restore 200', '%s %s' % (status, body[:200]))
try:
    real = json.loads(body)
except Exception:
    real = {}
check(real.get('ok') is True, 'real restore ok', body[:200])
check(real.get('refused', -1) == 0, 'real restore refused nothing', body[:200])

# `sess.` is in the backup whitelist, but a restore of the board's own latest package
# writes the same bytes back, so it does not log anyone out. What did log this script
# out earlier was a background sampler logging in every 60 s on the same account
# (the board keeps one session per account) - not the restore.
status, body = call('/api/backup')
check(status == 200 and '"ready":true' in body, 'backup store still ready after restore',
      '%s %s' % (status, body[:120]))
check(login(), 'log in again still works')

print('RESTORE %s' % ('OK (all checks passed)' if not fails else 'FAILED (%d): %s' % (len(fails), fails)))
sys.exit(0 if not fails else 1)
