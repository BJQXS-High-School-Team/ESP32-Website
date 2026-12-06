"""Publish a probe app that tries to read the portal, then report what happened.

An app that can read /api/status is an app that shares the board's origin. The
CSP sandbox should turn that fetch into a cross-origin request with Origin: null,
which the board will not answer with CORS headers, so the browser refuses to hand
the response to the page.
"""
import http.client, json, sys

IP = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'

HTML = """<!doctype html><meta charset=utf-8><title>probe</title>
<h1>probe</h1><p id=out>pending</p>
<script>
var out = document.getElementById('out');
var seen = [];
try { seen.push('cookie=' + JSON.stringify(document.cookie)); }
catch (e) { seen.push('cookie threw ' + e.name); }
try { seen.push('ls=' + (window.localStorage ? 'yes' : 'no')); }
catch (e) { seen.push('ls threw ' + e.name); }
fetch('/api/status').then(function (r) {
  return r.text().then(function (t) { out.textContent = 'LEAK ' + r.status + ' ' + t.slice(0, 60); });
}).catch(function (e) {
  out.textContent = 'BLOCKED ' + e.name + ' | ' + seen.join(' ; ');
});
</script>
"""


def login():
    c = http.client.HTTPConnection(IP, 80, timeout=40)
    c.request('POST', '/api/login', json.dumps({'user': 'admin', 'pass': 'iflytek2026'}),
              {'Content-Type': 'application/json'})
    r = c.getresponse()
    r.read()
    ck = (r.getheader('Set-Cookie') or '').split(';')[0]
    c.close()
    return ck


CK = login()


def call(method, path, body=None):
    c = http.client.HTTPConnection(IP, 80, timeout=40)
    h = {'Cookie': CK}
    payload = None
    if body is not None:
        h['Content-Type'] = 'application/json'
        payload = json.dumps(body)
    c.request(method, path, body=payload, headers=h)
    r = c.getresponse()
    data = r.read().decode('utf-8', 'replace')
    c.close()
    return r.status, data, r.getheader('Content-Security-Policy'), r.getheader('Content-Type')


print('create', call('POST', '/api/workspace', {'name': 'probe', 'title': '沙箱探针'})[1][:80])
print('write', call('PUT', '/api/workspace/file', {'project': 'probe', 'path': 'index.html', 'text': HTML})[1][:80])
st, body, _, _ = call('POST', '/api/workspace/snapshot', {'name': 'probe', 'label': 'v1'})
vid = json.loads(body).get('id')
print('snapshot', vid)
print('publish', call('POST', '/api/workspace/publish', {'name': 'probe', 'version': vid})[1][:80])

c = http.client.HTTPConnection(IP, 80, timeout=30)
c.request('GET', '/a/probe/')
r = c.getresponse()
r.read()
print('anon /a/probe/ ->', r.status, r.getheader('Content-Type'))
print('  CSP:', r.getheader('Content-Security-Policy'))
c.close()

c = http.client.HTTPConnection(IP, 80, timeout=30)
c.request('GET', '/p/nothing-here')
r2 = c.getresponse()
r2.read()
c.close()
