"""How long each read-only route actually takes on the board.

Phase 7 is about performance, and the first rule of measuring is that the number
has to come from the hardware. Every route here is a GET, run twice with the
first run marked separately: the first one after boot pays for the filesystem
being cold, and averaging it in hides exactly the cost we are chasing.

    python tools/route_timing.py [host] [user] [pass]
"""

import http.client
import sys
import time
import urllib.parse

HOST = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'
USER = sys.argv[2] if len(sys.argv) > 2 else 'admin'
PASS = sys.argv[3] if len(sys.argv) > 3 else 'iflytek2026'

ROUTES = [
    ('/api/status', 'board facts'),
    ('/api/workspace', 'project list'),
    ('/api/sync', 'sync table, no scan'),
    ('/api/sync?scan=1', 'sync table, forced scan'),
    ('/api/sync/export', 'sync bundle (scans + reads bodies)'),
    ('/api/backup', 'backup status'),
    ('/api/backup/export', 'whole backup package'),
    ('/api/apps', 'app manager'),
    ('/api/kb', 'knowledge base list'),
    ('/api/workflows', 'workflow list'),
]


def one(method, path, body=None, headers=None, cookie=None):
    conn = http.client.HTTPConnection(HOST, 80, timeout=120)
    hdrs = dict(headers or {})
    if cookie:
        hdrs['Cookie'] = cookie
    if body is not None:
        hdrs['Content-Type'] = 'application/json'
    started = time.time()
    conn.request(method, path, body=body, headers=hdrs)
    resp = conn.getresponse()
    payload = resp.read()
    spent = time.time() - started
    set_cookie = resp.getheader('Set-Cookie') or ''
    conn.close()
    return resp.status, payload, spent, set_cookie


def login():
    body = '{"user":"%s","pass":"%s"}' % (USER, PASS)
    status, payload, _, set_cookie = one('POST', '/api/login', body)
    if status != 200:
        raise SystemExit('login %d %s' % (status, payload[:200]))
    token = set_cookie.split(';')[0]
    return token


def timed(path, cookie):
    # The board keeps only 16 lwIP sockets, and every response says
    # Connection: close, so a burst of back-to-back requests can land on a
    # socket the previous one is still tearing down. That shows up as a reset,
    # not as a slow answer -- retry once after a pause instead of reporting it
    # as a failure.
    for attempt in range(2):
        try:
            return one('GET', path, cookie=cookie)
        except (http.client.HTTPException, OSError) as exc:
            if attempt == 1:
                raise
            time.sleep(1.5)
    raise AssertionError('unreachable')


def main():
    cookie = login()
    print('host %s' % HOST)
    print('%-24s %8s %8s  %s' % ('route', 'run1', 'run2', 'what it is'))
    total = 0.0
    for path, what in ROUTES:
        times = []
        for _ in range(2):
            status, payload, spent, _ = timed(path, cookie)
            times.append(spent)
            if status != 200:
                print('%-24s FAILED %d %s' % (path, status, payload[:120]))
                break
        else:
            total += times[1]
            print('%-24s %7.2fs %7.2fs  %s' % (path, times[0], times[1], what))
    print('second runs add up to %.2fs' % total)


if __name__ == '__main__':
    main()
