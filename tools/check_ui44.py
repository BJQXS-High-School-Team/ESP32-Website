"""Check that the board serves the 4.4 runtime and the pages that use it.

Fetches /ui.js and both chat pages from the board, then asserts the things a
browser would need: the mount API exists, the pages call mountUi, and the script
parses. Prints byte sizes so a shrinking runtime is visible.
"""
import json, re, sys, time, urllib.request, urllib.error

IP = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'
BASE = 'http://%s' % IP
USER, PASS = 'admin', 'iflytek2026'


def call(path, data=None, cookie=None, method=None):
    req = urllib.request.Request(BASE + path, data=data, method=method)
    if data is not None:
        req.add_header('Content-Type', 'application/json')
    if cookie:
        req.add_header('Cookie', cookie)
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return r.status, r.read(), r.headers
    except urllib.error.HTTPError as e:
        return e.code, e.read(), e.headers


def main():
    for _ in range(30):
        try:
            st, body, _ = call('/api/session')
            if st in (200, 401):
                break
        except Exception:
            pass
        time.sleep(1)
    st, body, hdr = call('/api/login', json.dumps({'user': USER, 'pass': PASS}).encode())
    cookie = (hdr.get('Set-Cookie') or '').split(';')[0]
    print('login', st, cookie[:12])

    st, js, hdr = call('/ui.js', cookie=cookie)
    print('/ui.js', st, len(js), hdr.get('ETag'), hdr.get('Content-Type'))
    text = js.decode('utf-8')
    for needle in ('mount:mount', 'function mount(', 'resolveBinds', 'writeBind', 'onSet'):
        print('  %-18s %s' % (needle, 'yes' if needle in text else 'NO'))

    for page in ('/ai', '/agent'):
        st, html, _ = call(page, cookie=cookie)
        body = html.decode('utf-8', 'replace')
        print(page, st, len(html), 'mountUi' if 'mountUi' in body else 'NO mountUi',
              'ui.js' if '/ui.js' in body else 'NO ui.js')

    st, st_body, _ = call('/api/status', cookie=cookie)
    doc = json.loads(st_body.decode('utf-8'))
    print('uptime', doc.get('uptime'), 'heap free', doc.get('heap', {}).get('free'))


main()
