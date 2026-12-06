"""Read the numbers that decide the SQLite question, from the board itself."""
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
                raw = json.dumps(body)
                hdrs['Content-Type'] = 'application/json'
            c.request(method, path, body=raw, headers=hdrs)
            r = c.getresponse()
            data = r.read()
            out = (r.status, data)
            c.close()
            return out
        except (http.client.HTTPException, OSError) as e:
            last = e
            time.sleep(1)
    raise RuntimeError('%s %s: %s' % (method, path, last))


def login():
    for _ in range(4):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=20)
            c.request('POST', '/api/login', json.dumps({'user': 'admin', 'pass': 'iflytek2026'}),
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


cookie = login()
st, data = call('GET', '/api/status', cookie=cookie)
j = json.loads(data.decode('utf-8'))
OUT.append('/api/status -> %d' % st)
for key in ('heap', 'psram', 'fs', 'storage', 'flash'):
    if key in j:
        OUT.append('  %s = %s' % (key, json.dumps(j[key], ensure_ascii=False)))

st, data = call('GET', '/api/sync', cookie=cookie)
OUT.append('/api/sync -> %d %s' % (st, data.decode('utf-8')[:160]))

st, data = call('GET', '/api/kb', cookie=cookie)
OUT.append('/api/kb -> %d %s' % (st, data.decode('utf-8')[:200]))

open('tools/storage_audit.log', 'w', encoding='utf-8').write('\n'.join(OUT) + '\n')
print('\n'.join(OUT))
