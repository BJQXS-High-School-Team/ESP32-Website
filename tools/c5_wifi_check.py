# -*- coding: utf-8 -*-
"""C5 的 WiFi 面：先读状态，再扫一次，再读结果。

Phase 1.5 要证明的是"S3 的 2.4 GHz 与 C5 的 5 GHz 各自独立干活"。在那之前，板子
得先能回答"C5 现在连到哪、附近有哪些 5 GHz"——这正是这四条路由存在的理由。
"""
import json
import os
import sys
import time
import http.cookiejar
import urllib.error
import urllib.request

HOST = '192.168.1.53'
USER = 'admin'
PASS = 'iflytek2026'

checks = []


def check(name, ok, detail=''):
    checks.append((name, ok, detail))
    print('%-46s %s %s' % (name, 'PASS' if ok else 'FAIL', detail))


def main():
    cj = http.cookiejar.CookieJar()
    op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(cj))

    def call(path, body=None, timeout=40):
        data = None if body is None else json.dumps(body).encode('utf-8')
        req = urllib.request.Request('http://%s%s' % (HOST, path), data=data,
                                     headers={'Content-Type': 'application/json'})
        try:
            r = op.open(req, timeout=timeout)
            return r.status, r.read().decode('utf-8', 'replace')
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode('utf-8', 'replace')

    st, _ = call('/api/login', {'user': USER, 'pass': PASS})
    check('login', st == 200, str(st))

    # 之前插 C5 的 WiFi 路由时，锚点把 /api/c5/probe 的收尾三行一起吃掉了，
    # 那条路由于是掉到 /api/ 的兜底 404 上，而当时没有任何检查碰它。这一条就为了
    # 让它再也不能悄悄消失：链路 ready 时它该回 409（"先别探"），绝不是 404。
    st, body = call('/api/c5/probe?mode=high')
    check('/api/c5/probe 还在', st in (200, 409), '%s %s' % (st, body[:60]))

    st, body = call('/api/c5/wifi')
    check('GET /api/c5/wifi', st == 200, str(st))
    wifi = json.loads(body) if st == 200 else {}
    check('  链路 ready', bool(wifi.get('ready')), str(wifi.get('state')))
    check('  带宽有数字', int(wifi.get('khz') or 0) > 0,
          '%s kHz x%s' % (wifi.get('khz'), wifi.get('width')))
    sta = wifi.get('sta') or {}
    check('  sta 快照是 seen', bool(sta.get('seen')), json.dumps(sta, ensure_ascii=False))
    # 第一次读可能还没有 IP：路由看到 ip 没到会顺手补问一次，所以要再读一遍。
    ip = wifi.get('ip') or {}
    for _ in range(3):
        if ip.get('seen'):
            break
        time.sleep(1.0)
        st, body = call('/api/c5/wifi')
        if st == 200:
            ip = json.loads(body).get('ip') or {}
    check('  ip 快照是 seen', bool(ip.get('seen')), json.dumps(ip, ensure_ascii=False))

    st, body = call('/api/c5/scan', {})
    check('POST /api/c5/scan', st == 200, '%s %s' % (st, body[:60]))
    # 扫描结果要等 C5 一条条把 AP 推上来；链路中途掉了会回非 200，那不是"没有 AP"，
    # 所以这里不 break，只记下最后一次状态，继续等。
    expected = json.loads(body).get('seq') if st == 200 else None
    state, items = 'pending', []
    for _ in range(24):
        time.sleep(1.0)
        st, body = call('/api/c5/scan')
        if st != 200:
            continue
        res = json.loads(body)
        if expected is not None and res.get('seq') != expected:
            state = 'superseded'
            break
        state = res.get('state')
        if state in ('done', 'timeout', 'failed'):
            items = res.get('items') or []
            break
    check('扫描收到完成应答', state == 'done', 'state=%s items=%d' % (state, len(items)))
    check('扫描拿回结果', bool(items), '%d 个 AP' % len(items))
    bands = {}
    for it in items:
        bands[it.get('band')] = bands.get(it.get('band'), 0) + 1
    check('  结果里有频段字段', all('band' in it for it in items), json.dumps(bands, ensure_ascii=False))
    five = [it for it in items if it.get('band') == '5']
    check('  扫到 5 GHz（C5 的独门本事）', len(five) > 0,
          ', '.join('%s %ddBm ch%s' % (it.get('ssid'), it.get('rssi'), it.get('channel')) for it in five[:4]))

    # 真的连一个 5 GHz AP：凭据只从环境变量来，仓库里不留密码。
    #   PowerShell: $env:C5_SSID='CU_kA5u_5G'; $env:C5_PASS='...'; python tools\c5_wifi_check.py
    ssid = os.environ.get('C5_SSID', '')
    password = os.environ.get('C5_PASS', '')
    got = None
    if ssid:
        st, body = call('/api/c5/connect', {'ssid': ssid, 'pass': password})
        check('POST /api/c5/connect', st == 200, '%s %s' % (st, body[:60]))
        for _ in range(20):
            time.sleep(1.0)
            st, body = call('/api/c5/wifi')
            if st != 200:
                continue
            w = json.loads(body)
            sta, ipx = w.get('sta') or {}, w.get('ip') or {}
            # 先等"连上"（phase 2），再等 DHCP 给地址。只等 IP 会读到上一张网留下的
            # 值：connect 之后 C5 还在 phase 1，而快照里那个地址是真的，只是不是这次的。
            if int(sta.get('phase') or 0) == 2 and (ipx.get('ip') or '0.0.0.0') != '0.0.0.0':
                got = (sta, ipx)
                break
        check('  连上并拿到 IP', got is not None, json.dumps(got[1] if got else {}, ensure_ascii=False))
        if got:
            sta, ipx = got
            check('  频段是 5 GHz', sta.get('band') == '5',
                  'band=%s ch=%s rssi=%s ssid=%s' % (sta.get('band'), sta.get('channel'),
                                                     sta.get('rssi'), sta.get('ssid')))
            check('  SSID 是我们指定的那个', sta.get('ssid') == ssid, str(sta.get('ssid')))
            check('  IP 不是零且网关可读', (ipx.get('gateway') or '0.0.0.0') != '0.0.0.0',
                  '%s/%s gw %s' % (ipx.get('ip'), ipx.get('netmask'), ipx.get('gateway')))
    else:
        print('(跳过 5 GHz 连接：设了 C5_SSID / C5_PASS 才跑这一节)')

    st, body = call('/api/c5/disconnect', {})
    check('POST /api/c5/disconnect', st == 200, '%s %s' % (st, body[:60]))

    fails = [c for c in checks if not c[1]]
    print('\n%d checks, %d failed' % (len(checks), len(fails)))
    if fails:
        print('C5 WIFI FAILED')
        for f in fails:
            print('  - %s :: %s' % (f[0], f[2]))
        return 1
    print('C5 WIFI OK')
    return 0


sys.exit(main())
