"""After the JSON escape fix: does a file with newlines survive a round trip,
and how slow are the export routes really?

The board also tends to hold leftovers from earlier runs, so this cleans the
workspace first instead of failing at the four-project cap.
"""
import http.client
import json
import sys
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'
OUT = []


def raw(method, path, body=None, cookie=None, ctype='application/json', tries=5):
    last = None
    for _ in range(tries):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=90)
            hdrs = {}
            if cookie:
                hdrs['Cookie'] = cookie
            payload = None
            if body is not None:
                payload = body if isinstance(body, (str, bytes)) else json.dumps(body)
                hdrs['Content-Type'] = ctype
            c.request(method, path, body=payload, headers=hdrs)
            r = c.getresponse()
            data = r.read()
            hd = dict((k.lower(), v) for k, v in r.getheaders())
            c.close()
            return r.status, hd, data
        except (http.client.HTTPException, OSError) as e:
            last = e
            time.sleep(2)
    raise RuntimeError('%s %s: %s' % (method, path, last))


def login(user='admin', password='iflytek2026'):
    c = http.client.HTTPConnection(HOST, 80, timeout=20)
    c.request('POST', '/api/login', json.dumps({'user': user, 'pass': password}),
              {'Content-Type': 'application/json'})
    r = c.getresponse()
    r.read()
    sc = r.getheader('Set-Cookie') or ''
    c.close()
    return sc.split(';')[0]


cookie = login()

# --- clean the workspace so the four-project cap cannot bite
st, _, data = raw('GET', '/api/workspace', cookie=cookie)
projects = [p.get('name') for p in (json.loads(data.decode('utf-8')).get('projects') or [])]
OUT.append('projects before: %s' % projects)
for name in projects:
    raw('DELETE', '/api/workspace?name=' + name, cookie=cookie)
st, _, data = raw('GET', '/api/workspace', cookie=cookie)
OUT.append('projects after: %s' % [p.get('name') for p in
                                   (json.loads(data.decode('utf-8')).get('projects') or [])])

st, _, data = raw('POST', '/api/workspace',
                  {'name': 'nlprobe', 'title': 'NL', 'root': 'index.html'}, cookie)
OUT.append('create -> %s %s' % (st, data.decode('utf-8')[:140]))

cases = [
    ('plain', 'no newline at all'),
    ('trail', 'ends with newline\n'),
    ('inner', 'line one\nline two\n'),
    ('twice', 'a\n\nb'),
    ('tab', 'col1\tcol2'),
    ('html', '<h1>regress v1</h1>\n<div>\n  <p>x</p>\n</div>\n'),
]
for path, text in cases:
    name = 'f_%s.txt' % path
    st, _, data = raw('PUT', '/api/workspace/file',
                      {'project': 'nlprobe', 'path': name, 'text': text}, cookie)
    st, _, data = raw('GET', '/api/workspace/file?name=nlprobe&path=' + name, cookie=cookie)
    got = json.loads(data.decode('utf-8')).get('text', '')
    OUT.append('%-6s sent=%-30r same=%-5s got=%r' % (path, text, text == got, got))

st, _, data = raw('GET', '/api/workspace/file?name=nlprobe&path=f_inner.txt', cookie=cookie)
OUT.append('raw json: %s' % data.decode('utf-8')[:160])

# --- timing, twice each, so a cold cache does not masquerade as a slow route
for what, path in (('status', '/api/status'), ('workspace list', '/api/workspace'),
                   ('sync status', '/api/sync'), ('sync export', '/api/sync/export'),
                   ('backup status', '/api/backup'), ('backup export', '/api/backup/export'),
                   ('kb list', '/api/kb'), ('apps', '/api/apps')):
    times = []
    size = 0
    for _ in range(2):
        t0 = time.time()
        st, hd, data = raw('GET', path, cookie=cookie)
        times.append(time.time() - t0)
        size = len(data)
    OUT.append('%-14s %s %6.2fs %6.2fs %7d B' % (what, st, times[0], times[1], size))

raw('DELETE', '/api/workspace?name=nlprobe', cookie=cookie)
open('tools/nl_probe.log', 'w', encoding='utf-8').write('\n'.join(OUT) + '\n')
print('\n'.join(OUT))
