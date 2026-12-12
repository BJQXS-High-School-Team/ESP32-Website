# -*- coding: utf-8 -*-
"""3.6 验收：预算见底时，Agent 在开口之前就停下并说清数字。

用一个临时账号跑，所以不会动到 admin 的额度：建号 → 把它的费用上限设成
¥0.004（一步的价钱约 ¥0.011）→ 让它跑一轮 → 只该拿到一条 `err`，连 `step`
都不该有（开口就要花钱）→ 删号。

    python -X utf8 tools/budget_check.py [--board 192.168.1.63]
"""
import argparse
import http.cookiejar
import json
import os
import sys
import urllib.error
import urllib.request

USER = os.environ.get('BOARD_USER', 'admin')
PASS = os.environ.get('BOARD_PASS', 'iflytek2026')
PROBE = 'bdgt'
PROBE_PASS = 'budgetprobe1'


def opener(host, user, password):
    jar = http.cookiejar.CookieJar()
    op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
    req = urllib.request.Request('http://%s/api/login' % host,
                                 data=json.dumps({'user': user, 'pass': password}).encode(),
                                 headers={'Content-Type': 'application/json'})
    with op.open(req, timeout=60) as r:
        r.read()
    return op


def call(op, host, method, path, raw=None):
    data = raw.encode() if raw is not None else None
    headers = {'Content-Type': 'application/json'} if data else {}
    req = urllib.request.Request('http://%s%s' % (host, path), data=data, headers=headers, method=method)
    try:
        with op.open(req, timeout=120) as r:
            return r.status, r.read().decode('utf-8', 'replace')
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read().decode('utf-8', 'replace')


def frames_of(op, host, prompt, seconds=120):
    req = urllib.request.Request('http://%s/api/agent' % host,
                                 data=json.dumps({'prompt': prompt}).encode(),
                                 headers={'Content-Type': 'application/json'})
    out = []
    try:
        with op.open(req, timeout=seconds) as r:
            for raw in r:
                line = raw.decode('utf-8', 'replace').strip()
                if not line.startswith('data:'):
                    continue
                try:
                    out.append(json.loads(line[5:].strip(), strict=False))
                except Exception:
                    out.append({'t': 'raw', 'd': line[:120]})
    except Exception as exc:
        out.append({'t': 'transport', 'd': '%s: %s' % (type(exc).__name__, exc)})
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', default=os.environ.get('ESP32_HOST', '192.168.1.63'))
    args = ap.parse_args()
    host = args.board.replace('http://', '')

    admin = opener(host, USER, PASS)
    call(admin, host, 'DELETE', '/api/users?name=' + PROBE)      # 上一轮可能留下
    st, body = call(admin, host, 'POST', '/api/users',
                    json.dumps({'user': PROBE, 'pass': PROBE_PASS, 'admin': False}))
    if st != 200:
        print('cannot create the probe account:', st, body[:200])
        return 1
    st, body = call(admin, host, 'PUT', '/api/users?name=' + PROBE, '{"tokens":"40000","cost":"0.004"}')
    print('budget ->', st, body[:120])
    if st != 200:
        call(admin, host, 'DELETE', '/api/users?name=' + PROBE)
        return 1

    try:
        probe = opener(host, PROBE, PROBE_PASS)
        frames = frames_of(probe, host, '只回一个字：好')
    finally:
        call(admin, host, 'DELETE', '/api/users?name=' + PROBE)

    kinds = [f.get('t') for f in frames]
    errs = [f.get('d', '') for f in frames if f.get('t') == 'err']
    print('frames:', kinds)
    print('err   :', (errs[0] if errs else '(none)')[:200])
    bad = []
    if 'step' in kinds:
        bad.append('the run started a step it could not pay for')
    if not any('预算只剩' in e and '不够再跑一步' in e for e in errs):
        bad.append('no plain-language explanation of the budget stop')
    if any(k == 'transport' for k in kinds):
        bad.append('the stream broke instead of ending cleanly')
    print('BUDGET GATE OK' if not bad else 'BUDGET GATE FAILED: ' + '; '.join(bad))
    return 0 if not bad else 1


sys.exit(main())
