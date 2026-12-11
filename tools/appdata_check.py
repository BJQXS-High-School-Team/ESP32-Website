"""Save a counter from inside a sandboxed app and read it back, then try to cheat.

The probe app is published and its page contains `__APP_TOKEN__`. This script:
  1. puts the page into the counter app and publishes it,
  2. fetches /a/counter/counter.html anonymously and pulls the injected token out,
  3. writes a value through /api/appdata (the CORS endpoint, no session cookie),
  4. reads it back, and lists the per-app usage,
  5. tries the same with a wrong token and with another app's name,
  6. checks the key/length rules and the CORS preflight,
  7. loads the published page in headless Chrome and reads what it managed to do —
     a sandboxed page that can read AND write its own value is the whole point.

Every request reuses ONE connection. The board has 16 lwIP sockets and parks a
closed one in TIME_WAIT for about a minute, so a script that opens thirty
connections fails with ConnectionResetError and looks like a device fault.
"""
import http.client, json, os, re, subprocess, sys, tempfile, time

# 板子的门在这轮换过地址：优先 ESP32_HOST，其次第一个参数，最后才是默认值。
_DEFAULT = os.environ.get('ESP32_HOST', '192.168.1.63')
IP = (sys.argv[1] if len(sys.argv) > 1 else _DEFAULT).replace('http://', '').replace('/', '')
CHROME = r'C:\Program Files\Google\Chrome\Application\chrome.exe'

# The page reads its own counter, adds one, and writes it back. `before` is what
# the previous run left behind, so the number climbing across runs is the proof
# that the write actually landed on the board rather than in the tab.
PAGE = """<!doctype html><meta charset=utf-8><title>counter</title>
<h1>counter</h1><p id=n>?</p>
<script>
var TOKEN = "__APP_TOKEN__";
var API = '/api/appdata';
function show(t){document.getElementById('n').textContent=t;}
fetch(API + '?app=counter&key=hits&token=' + TOKEN)
  .then(function (r) { return r.json(); })
  .then(function (d) {
    var before = (d.ok && parseInt(d.value, 10)) || 0;
    return fetch(API, {method: 'PUT', headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({app: 'counter', key: 'hits', token: TOKEN,
                            value: String(before + 1)})})
      .then(function (r) { return r.json(); })
      .then(function (w) { show('before=' + before + ' after=' + ((w && w.ok) ? before + 1 : 'err ' + w.message)); });
  })
  .catch(function (e) { show('fail ' + e.name); });
</script>
"""

CONN = None
COOKIE = ''


def connect():
    global CONN
    for attempt in range(4):
        try:
            if CONN is not None:
                CONN.close()
            CONN = http.client.HTTPConnection(IP, 80, timeout=40)
            CONN.connect()
            return
        except OSError:
            time.sleep(3)
    raise SystemExit('board unreachable')


def call(method, path, body=None, cookie=None, headers=None):
    """cookie=None keeps the session; cookie='' sends none."""
    global CONN
    for attempt in range(3):
        try:
            h = dict(headers or {})
            jar = COOKIE if cookie is None else cookie
            if jar:
                h['Cookie'] = jar
            payload = None
            if body is not None:
                h['Content-Type'] = 'application/json'
                payload = json.dumps(body)
            if CONN is None:
                connect()
            CONN.request(method, path, body=payload, headers=h)
            r = CONN.getresponse()
            data = r.read().decode('utf-8', 'replace')
            return r.status, data, r.getheader('Access-Control-Allow-Origin')
        except (http.client.HTTPException, OSError):
            CONN = None
            if attempt == 2:
                raise
            time.sleep(3)
    raise SystemExit('unreachable')


# The login has to read Set-Cookie before the connection closes, so it gets its
# own connection; everything after it shares CONN.
c = http.client.HTTPConnection(IP, 80, timeout=40)
c.request('POST', '/api/login', json.dumps({'user': 'admin', 'pass': 'iflytek2026'}),
          {'Content-Type': 'application/json'})
r = c.getresponse()
r.read()
COOKIE = (r.getheader('Set-Cookie') or '').split(';')[0]
c.close()

# 1. put the page into the counter app and publish it
print('create', call('POST', '/api/workspace', {'name': 'counter', 'title': '计数器'})[1][:60])
print('write', call('PUT', '/api/workspace/file',
                    {'project': 'counter', 'path': 'counter.html', 'text': PAGE})[1][:60])
st, body, _ = call('POST', '/api/workspace/snapshot', {'name': 'counter', 'label': 'v1'})
vid = json.loads(body).get('id')
print('snapshot', vid)
print('publish', call('POST', '/api/workspace/publish', {'name': 'counter', 'version': vid})[1][:40])

# 2. read the token the board injected
st, page, _ = call('GET', '/a/counter/counter.html', cookie='')
m = re.search(r'var TOKEN = "([0-9a-f]{16})";', page)
print('token in page:', bool(m))
token = m.group(1) if m else ''

# 3. no-session write, exactly like the sandboxed app would do
st, body, cors = call('PUT', '/api/appdata',
                      {'app': 'counter', 'key': 'hits', 'token': token, 'value': '7'},
                      cookie='', headers={'Origin': 'null'})
print('anon put ->', st, body, '| ACAO:', cors)

st, body, cors = call('GET', '/api/appdata?app=counter&key=hits&token=' + token, cookie='')
print('anon get ->', st, body, '| ACAO:', cors)

# a leftover from the run where a truncated body stored an empty string
print('delete stray ->', call('DELETE', '/api/appdata?app=counter&key=big&token=' + token, cookie='')[1][:40])

st, body, _ = call('GET', '/api/appdata?app=counter&token=' + token, cookie='')
print('list ->', st, body[:160])

# 4. cheating attempts
st, body, _ = call('GET', '/api/appdata?app=counter&key=hits&token=0000000000000000', cookie='')
print('wrong token ->', st, body[:80])
st, body, _ = call('GET', '/api/appdata?app=counter&key=hits', cookie='')
print('no token ->', st, body[:80])
st, body, _ = call('GET', '/api/appdata?app=probe&key=hits&token=' + token, cookie='')
print('counter token on probe ->', st, body[:80])

# 5. quota and key rules through the same door
st, body, _ = call('PUT', '/api/appdata',
                   {'app': 'counter', 'key': 'Bad Key', 'token': token, 'value': '1'},
                   cookie='')
print('bad key ->', st, body[:90])
big = 'x' * (8 * 1024 + 1)
st, body, _ = call('PUT', '/api/appdata',
                   {'app': 'counter', 'key': 'big2', 'token': token, 'value': big}, cookie='')
print('oversize ->', st, body[:90])

st, body, cors = call('OPTIONS', '/api/appdata', cookie='',
                      headers={'Origin': 'null', 'Access-Control-Request-Method': 'PUT'})
print('preflight ->', st, '| ACAO:', cors)

# 6. the real browser, sandboxed, with the token the board injected
profile = tempfile.mkdtemp(prefix='uir_')
url = 'http://%s/a/counter/counter.html' % IP
out = subprocess.run([CHROME, '--headless=new', '--disable-gpu', '--no-sandbox',
                      '--user-data-dir=' + profile, '--virtual-time-budget=6000',
                      '--dump-dom', url],
                     capture_output=True, text=True, encoding='utf-8', errors='replace',
                     timeout=120)
dom = out.stdout or ''
got = re.search(r'id="n"[^>]*>([^<]*)<', dom)
print('browser:', (got.group(1) if got else ('no #n in %d bytes' % len(dom))).strip())

time.sleep(1)
st, body, _ = call('GET', '/api/appdata?app=counter&key=hits&token=' + token, cookie='')
print('after browser ->', st, body[:80])

# 7. 版本号与 PATCH（5.5）：数据会丢的那一类缺陷
def ok(label, cond, extra=''):
    print('%s%-32s %s' % ('OK  ' if cond else 'FAIL', label, extra))
    return cond


bad = []
rev0 = json.loads(call('GET', '/api/appdata?app=counter&key=hits&token=' + token, cookie='')[1]).get('rev')
st, body, _ = call('PUT', '/api/appdata?app=counter&key=hits&rev=' + str(rev0) + '&token=' + token,
                   {'key': 'hits', 'value': '8'}, cookie='')
bad.append(not ok('conditional put (right rev)', st == 200, body[:80]))
st, body, _ = call('PUT', '/api/appdata?app=counter&key=hits&rev=1&token=' + token,
                   {'key': 'hits', 'value': '9'}, cookie='')
bad.append(not ok('conditional put (stale rev)', st == 409, body[:80]))
doc = json.loads(call('GET', '/api/appdata?app=counter&key=hits&token=' + token, cookie='')[1])
bad.append(not ok('stale write did not land', doc.get('value') == '8', doc.get('value')))
st, body, _ = call('PATCH', '/api/appdata?app=counter&token=' + token,
                   {'p1': 'a', 'p2': 'b'}, cookie='')
bad.append(not ok('patch two keys', st == 200 and '"set":2' in body, body[:80]))
st, body, _ = call('PATCH', '/api/appdata?app=counter&del=p1,p2&token=' + token, {}, cookie='')
bad.append(not ok('patch deletes', st == 200 and '"del":2' in body, body[:80]))
st, body, _ = call('PATCH', '/api/appdata?app=counter&token=' + token, {'ok1': '1', 'Bad': '2'},
                   cookie='')
listing = call('GET', '/api/appdata?app=counter&token=' + token, cookie='')[1]
bad.append(not ok('patch is all-or-nothing', st == 400 and '"ok1"' not in listing, body[:80]))
st, body, _ = call('PATCH', '/api/appdata?app=counter&token=' + token, {'big': 'z' * 25000},
                   cookie='')
bad.append(not ok('oversize patch says 413', st == 413 and '"limit"' in body, body[:80]))
st, body, _ = call('PATCH', '/api/appdata?app=counter&token=' + token, '{"a":', cookie='')
bad.append(not ok('broken patch says json', st == 400 and '"json"' in body, body[:80]))
print('APP DATA REV', 'OK' if not any(bad) else 'FAILED (%d)' % sum(bad))
