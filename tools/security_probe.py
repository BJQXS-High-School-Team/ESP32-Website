import http.cookiejar
import json
import time
import urllib.request

BASE = 'http://192.168.1.53'


def timed_login():
    jar = http.cookiejar.CookieJar()
    opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
    body = json.dumps({'user': 'admin', 'pass': 'iflytek2026'}).encode()
    started = time.time()
    ok = json.loads(opener.open(urllib.request.Request(
        BASE + '/api/login', data=body, headers={'Content-Type': 'application/json'}),
        timeout=30).read().decode())
    spent = time.time() - started
    page = opener.open(BASE + '/', timeout=30)
    headers = dict(page.headers)
    return ok, spent, headers


for attempt in range(3):
    ok, spent, headers = timed_login()
    print('login %d: %s in %.0f ms | nosniff=%s | frame=%s'
          % (attempt + 1, ok.get('ok'), spent * 1000,
             headers.get('X-Content-Type-Options'), headers.get('X-Frame-Options')))

jar = http.cookiejar.CookieJar()
opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
opener.open(urllib.request.Request(
    BASE + '/api/login',
    data=json.dumps({'user': 'admin', 'pass': 'iflytek2026'}).encode(),
    headers={'Content-Type': 'application/json'}), timeout=30).read()
raw = opener.open(BASE + '/api/log?stream=http&n=200', timeout=30).read().decode()
events = json.loads(raw)['events']
for event in events:
    info = event.get('info', '')
    if 'upgrade' in info or 'signed in' in info:
        print('LOG', info)
