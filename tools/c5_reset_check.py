# -*- coding: utf-8 -*-
"""Phase 1.7：GPIO42 硬件复位之后，链路多久自己回到 READY。

验收标准写的是"5 s 内回到 READY，连续 20 次复位无卡死"。这个脚本量的正是这两件事：

  1. 发一次 `GET /api/c5/probe?mode=reset`（只拉一次复位线，不自己建链），从发出请求
     那一刻开始计时，每 100 ms 读一次 `/api/status`，直到 `c5link.ready` 为真。
  2. 连续 20 次，记下每次的毫秒数；期间 S3 的 `uptime` 必须单调增长（板子不许重启）。

为什么计时从"发出请求"算起而不是从"复位线松开"算起：界面 / 运维看到的也是前者，
而它把固件决定重试的那一点延迟也算进去了——那正是自愈能力的一部分。
"""
import json
import sys
import time
import http.cookiejar
import urllib.error
import urllib.request

HOST = '192.168.1.53'
USER = 'admin'
PASS = 'iflytek2026'
ROUNDS = 20
BUDGET_MS = 5000


def main():
    cj = http.cookiejar.CookieJar()
    op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj))

    def call(path, timeout=40):
        try:
            r = op.open('http://%s%s' % (HOST, path), timeout=timeout)
            return r.status, r.read().decode('utf-8', 'replace')
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode('utf-8', 'replace')

    req = urllib.request.Request(
        'http://%s/api/login' % HOST,
        data=json.dumps({'user': USER, 'pass': PASS}).encode('utf-8'),
        headers={'Content-Type': 'application/json'})
    st = op.open(req, timeout=40).status
    print('login', st)

    rounds = []
    uptimes = []
    failed = []

    for i in range(ROUNDS):
        st, body = call('/api/status')
        if st != 200:
            failed.append('round %d: status %s' % (i, st))
            break
        uptimes.append(int(json.loads(body)['uptime']))

        t0 = time.time()
        st, body = call('/api/c5/probe?mode=reset')
        if st != 200:
            failed.append('round %d: probe -> %s %s' % (i, st, body[:80]))
            break

        took = None
        while time.time() - t0 < 30:
            time.sleep(0.1)
            st, body = call('/api/status')
            if st != 200:
                continue
            if json.loads(body)['c5link'].get('ready'):
                took = int((time.time() - t0) * 1000)
                break
        if took is None:
            failed.append('round %d: 30 s 内没回到 READY' % i)
            break
        rounds.append(took)
        print('round %2d  %5d ms  %s' % (i + 1, took, 'OK' if took <= BUDGET_MS else 'SLOW'))

    st, body = call('/api/status')
    final = json.loads(body) if st == 200 else {}
    uptimes.append(int(final.get('uptime') or 0))
    c5 = final.get('c5link') or {}

    print('')
    print('rounds      : %d' % len(rounds))
    if rounds:
        print('min / max   : %d / %d ms' % (min(rounds), max(rounds)))
        print('average     : %d ms' % (sum(rounds) // len(rounds)))
    print('uptime 序列 : %s' % ','.join(str(u) for u in uptimes))
    print('链路        : state=%s ready=%s resets=%s drop=%s crc=%s' %
          (c5.get('state'), c5.get('ready'), c5.get('resets'),
           c5.get('tx_dropped'), c5.get('crc_errors')))

    monotonic = all(b >= a for a, b in zip(uptimes, uptimes[1:]))
    ok = (len(rounds) == ROUNDS and not failed and monotonic
          and max(rounds) <= BUDGET_MS)
    if not monotonic:
        failed.append('uptime 不单调：S3 中途重启了')
    if rounds and max(rounds) > BUDGET_MS:
        failed.append('最慢一次 %d ms 超过 %d ms 预算' % (max(rounds), BUDGET_MS))

    print('')
    if ok:
        print('C5 RESET OK (%d rounds, slowest %d ms)' % (len(rounds), max(rounds)))
        return 0
    print('C5 RESET FAILED')
    for f in failed:
        print('  - %s' % f)
    return 1


sys.exit(main())
