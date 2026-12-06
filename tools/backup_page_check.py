"""Check the /backup page and its admin gate on a real board.

Two things this proves that a fake DOM cannot: the page is actually served with
the nav link in it, and a normal account cannot open it.
"""
import http.client
import json
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'
OUT = []


def call(method, path, body=None, cookie=None, tries=4):
    last = None
    for _ in range(tries):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=20)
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
    raise RuntimeError('login failed')


def say(*parts):
    OUT.append(' '.join(str(p) for p in parts))


admin = login('admin', 'iflytek2026')
say('admin login ok')

st, hdrs, data = call('GET', '/backup', cookie=admin)
text = data.decode('utf-8', 'replace')
say('/backup ->', st, hdrs.get('Content-Type'), len(data), 'B')
for needle in ('备份', 'id="export"', 'id="apply"', '/api/backup/export',
               '/api/backup/upload', '/api/backup/apply'):
    say('   contains', needle, needle in text)

st, _, data = call('GET', '/', cookie=admin)
say('nav has backup link:', '\u5907\u4efd' in data.decode('utf-8', 'replace'))

st, hdrs, data = call('GET', '/api/backup', cookie=admin)
say('/api/backup ->', st, data.decode('utf-8', 'replace')[:220])

bob = login('bob', 'bob123456')
for path in ('/backup', '/api/backup', '/api/backup/export'):
    st, _, data = call('GET', path, cookie=bob)
    say('bob', path, '->', st, data.decode('utf-8', 'replace')[:90])

st, _, data = call('GET', '/api/backup')
say('anon /api/backup ->', st, data.decode('utf-8', 'replace')[:90])

open('tools/backup_page_check.log', 'w', encoding='utf-8').write('\n'.join(OUT) + '\n')
print('\n'.join(OUT))
