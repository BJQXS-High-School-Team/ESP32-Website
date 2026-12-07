# -*- coding: utf-8 -*-
"""定时同步（Phase 6.8c）的行为验证。

一个开关值要成立四件事：默认关、写下去就真的跑、能关回来、重启之后还是那个数。
"跑一轮"用 `/api/cloud` 的 `last.at` 判断——它是服务端记的"上一轮开始时间"，
不会因为页面刷新而变。

用法：python tools/autosync_check.py [--board IP] [--wait 75]
"""
import argparse
import http.cookiejar
import json
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

BOARD = '192.168.1.53'
CHECKS = []


def note(ok, label, detail=''):
    CHECKS.append((bool(ok), label, detail))
    print('  %s %s %s' % ('ok  ' if ok else 'FAIL', label, detail if not ok else ''))


def call(opener, base, method, path, body=None, timeout=300):
    data = None if body is None else json.dumps(body).encode('utf-8')
    req = urllib.request.Request(base + path, data=data, method=method,
                                 headers={'Content-Type': 'application/json'})
    try:
        with opener.open(req, timeout=timeout) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def login(base, user='admin', password='iflytek2026', tries=12):
    jar = http.cookiejar.CookieJar()
    opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
    last = None
    for _ in range(tries):
        try:
            status, body = call(opener, base, 'POST', '/api/login',
                                {'user': user, 'pass': password}, timeout=30)
            if status == 200:
                return opener
            last = (status, body[:80])
        except Exception as exc:  # board still booting
            last = repr(exc)
        time.sleep(3)
    raise SystemExit('login failed: %r' % (last,))


def cloud(opener, base):
    status, body = call(opener, base, 'GET', '/api/cloud', timeout=60)
    return status, json.loads(body or b'{}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', default=BOARD)
    ap.add_argument('--wait', type=int, default=80)
    ap.add_argument('--port', default='COM8')
    args = ap.parse_args()
    base = 'http://%s' % args.board

    opener = login(base)
    print('login ok')

    status, d = cloud(opener, base)
    note(status == 200 and d.get('ok'), 'status answers', status)
    note(d.get('auto', {}).get('minutes') == 0, 'auto sync is off by default',
         d.get('auto'))
    note(d.get('auto', {}).get('nextIn') == 0, 'nothing is scheduled while it is off',
         d.get('auto'))

    status, body = call(opener, base, 'POST', '/api/cloud/auto', {'minutes': 1})
    reply = json.loads(body or b'{}')
    note(status == 200 and reply.get('ok') and reply.get('minutes') == 1,
         'it can be switched to every minute', reply)
    note(45 <= reply.get('nextIn', 0) <= 61, 'a run is scheduled a minute out', reply.get('nextIn'))

    before = cloud(opener, base)[1].get('last', {}).get('at', 0)
    print('  waiting %d s for the timer to fire (last.at was %s)' % (args.wait, before))
    time.sleep(args.wait)
    after = cloud(opener, base)[1]
    note(after.get('last', {}).get('at', 0) > before, 'the timer ran a round on its own',
         'before %s after %s' % (before, after.get('last', {}).get('at')))
    note(after.get('last', {}).get('ok') in (True, False), 'that round left a verdict',
         after.get('last'))

    status, body = call(opener, base, 'POST', '/api/cloud/auto', {'minutes': 0})
    reply = json.loads(body or b'{}')
    note(status == 200 and reply.get('minutes') == 0 and reply.get('nextIn') == 0,
         'it can be switched off again', reply)

    status, body = call(opener, base, 'POST', '/api/cloud/auto', {'minutes': 5000})
    note(status == 400 and '1440' in body.decode('utf-8', 'replace'),
         'an absurd interval is refused', (status, body[:60]))
    status, body = call(opener, base, 'POST', '/api/cloud/auto', {})
    note(status == 400, 'a missing minutes is refused', status)
    status, body = call(opener, base, 'GET', '/api/cloud/auto')
    note(status == 405, 'GET is refused with the usage line', status)

    # 重启之后还是那个数：开关写在 flash 里，不是 RAM 里。
    status, body = call(opener, base, 'POST', '/api/cloud/auto', {'minutes': 3})
    reply = json.loads(body or b'{}')
    note(status == 200 and reply.get('minutes') == 3, 'a three minute interval is accepted', reply)
    print('  resetting the board through %s' % args.port)
    subprocess.run([sys.executable, 'tools/serial_capture.py', args.port, '2',
                    'tools/tmp_boot.bin', '115200', '--reset'],
                   check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(3)
    opener = login(base)
    d = cloud(opener, base)[1]
    note(d.get('auto', {}).get('minutes') == 3, 'the interval survived a reboot',
         d.get('auto'))
    status, body = call(opener, base, 'POST', '/api/cloud/auto', {'minutes': 0})
    note(status == 200, 'left switched off', status)

    bad = [c for c in CHECKS if not c[0]]
    print()
    if bad:
        print('PROBLEMS:')
        for _, label, detail in bad:
            print('  - %s %s' % (label, detail))
        return 1
    print('AUTOSYNC OK (%d checks)' % len(CHECKS))
    return 0


if __name__ == '__main__':
    sys.exit(main())
