#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Check the three things that landed this week and have no on-board evidence yet.

Why: a fix that compiles and passes host tests is not the same as a fix that
works on the board. These three were all written while the 12-hour stability run
owned the board, so none of them has ever been exercised against real hardware:

  1. skills - editing a skill's body over HTTP (POST /api/skills/body), the byte
     count the list reports, and the three refusals (empty / unknown id / too
     long). Before this week the body was compiled in and could not be touched.
  2. the C5's own warning lines arriving on the S3 (PROTO_MSG_EVT_LOG). A product
     board has no console for the co-processor, so "the C5 said why" is the whole
     point of the feature; here we make the C5 fail an association on purpose and
     then look for its line in the S3's capture ring (host "c5").
  3. nothing else: OTA tools, agent charging and keep-alive timing need either an
     LLM round or a cloud round, so they stay manual on purpose. Saying so is
     better than pretending a green list means more than it does.

Usage:
    python -X utf8 tools/board_features_check.py
    python -X utf8 tools/board_features_check.py [--board 192.168.1.63]
    C5_PASS=... python -X utf8 tools/board_features_check.py   # restore the C5

The C5 half leaves the link connected to nothing if C5_PASS is not given: that
is the state a failed association leaves anyway, and the board's autostart will
not reconnect on its own because the credentials never reached flash.
"""
import argparse
import http.cookiejar
import json
import os
import sys
import time
import urllib.error
import urllib.request

import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from board_door import door as pick_door  # noqa: E402

MARKER = b'\n<!-- board_features_check -->'
KEEP = 1200  # bytes of the original body we keep, so the POST always fits


class Board(object):
    def __init__(self, host, user, password):
        self.base = 'http://%s' % host
        self.jar = http.cookiejar.CookieJar()
        self.opener = urllib.request.build_opener(
            urllib.request.HTTPCookieProcessor(self.jar))
        self.user, self.passwd = user, password

    def call(self, method, path, payload=None, tries=3):
        body = None if payload is None else json.dumps(payload).encode('utf-8')
        last = None
        for _ in range(tries):
            req = urllib.request.Request(self.base + path, data=body, method=method)
            if body is not None:
                req.add_header('Content-Type', 'application/json')
            try:
                with self.opener.open(req, timeout=40) as resp:
                    return resp.getcode(), resp.read().decode('utf-8', 'replace')
            except urllib.error.HTTPError as exc:
                return exc.code, exc.read().decode('utf-8', 'replace')
            except Exception as exc:  # noqa: BLE001 - board may be rebooting
                last = exc
                # The radio can be re-tuned out from under us (the C5 section does
                # that on purpose). Look for the board again before retrying.
                fresh = pick_door(seconds=90, prefer=None)
                if fresh and self.base != 'http://%s' % fresh:
                    print('  (door moved to %s)' % fresh)
                    self.base = 'http://%s' % fresh
                    try:
                        self.login()
                    except Exception:  # noqa: BLE001
                        pass
                time.sleep(1.5)
        raise RuntimeError('%s %s failed: %s' % (method, path, last))

    def login(self):
        status, text = self.call('POST', '/api/login',
                                 {'user': self.user, 'pass': self.passwd})
        if status != 200:
            raise RuntimeError('login %d: %s' % (status, text[:120]))
        return status


def as_json(text):
    try:
        return json.loads(text)
    except ValueError:
        return None


class Checker(object):
    def __init__(self):
        self.bad = []
        self.n = 0

    def ok(self, name, cond, detail=''):
        self.n += 1
        if cond:
            print('  ok   %s%s' % (name, (' — ' + detail) if detail else ''))
        else:
            print('  FAIL %s%s' % (name, (' — ' + detail) if detail else ''))
            self.bad.append(name)
        return cond


def skill_body_section(board, ck):
    print('\n== 技能正文（POST /api/skills/body）')
    status, text = board.call('GET', '/api/skills')
    data = as_json(text) or {}
    skills = data.get('skills') or []
    ck.ok('the list answers with skills', status == 200 and len(skills) >= 5,
          '%d skills' % len(skills))
    if not skills:
        return

    target = next((s for s in skills if not s.get('edited')), skills[0])
    ident, was_edited = target.get('id'), bool(target.get('edited'))
    print('  using %s (%s, %s B, edited=%s)'
          % (ident, target.get('name'), target.get('bytes'), was_edited))
    if was_edited:
        board.call('POST', '/api/skills/body', {'id': ident, 'reset': True})
        target = next((s for s in skills if s.get('id') == ident), target)

    status, text = board.call('GET', '/api/skills/body?id=' + ident)
    body = as_json(text) or {}
    original = body.get('body') or ''
    built_in = int(target.get('bytes') or 0)
    ck.ok('the body comes back', status == 200 and body.get('ok') and len(original) > 40,
          '%d chars, max %s' % (len(original), body.get('max')))
    ck.ok('the built-in body reports itself as built-in', body.get('edited') is False)
    ck.ok('the list byte count matches the text',
          len(original.encode('utf-8')) == built_in,
          '%d vs %d' % (len(original.encode('utf-8')), built_in))

    # Slice on character boundaries, not byte offsets: cutting a multi-byte
    # character in half would make the byte count disagree with what we sent and
    # turn this into a flaky test of the board instead of a test of the feature.
    kept, used = '', 0
    for ch in original:
        width = len(ch.encode('utf-8'))
        if used + width > KEEP:
            break
        kept += ch
        used += width
    new_text = kept + MARKER.decode('utf-8')
    want_bytes = used + len(MARKER)
    status, text = board.call('POST', '/api/skills/body', {'id': ident, 'text': new_text})
    saved = as_json(text) or {}
    ck.ok('the edit is accepted', status == 200 and saved.get('ok') is True,
          'status %d %s' % (status, text[:100]))
    ck.ok('the reply already says edited', saved.get('edited') is True,
          'bytes %s' % saved.get('bytes'))
    ck.ok('the reply counts the bytes we sent', int(saved.get('bytes') or -1) == want_bytes,
          '%s vs %d' % (saved.get('bytes'), want_bytes))

    status, text = board.call('GET', '/api/skills')
    rows = {s.get('id'): s for s in (as_json(text) or {}).get('skills', [])}
    row = rows.get(ident, {})
    ck.ok('the list says it is edited', row.get('edited') is True)
    ck.ok('the list shows the new size', int(row.get('bytes') or -1) == want_bytes,
          '%s vs %d' % (row.get('bytes'), want_bytes))

    status, text = board.call('GET', '/api/skills/body?id=' + ident)
    reloaded = (as_json(text) or {}).get('body') or ''
    ck.ok('the edited text reads back', reloaded == new_text,
          '%d chars' % len(reloaded))

    status, text = board.call('POST', '/api/skills/body', {'id': ident, 'reset': True})
    reset = as_json(text) or {}
    ck.ok('reset is accepted', status == 200 and reset.get('ok') is True)
    ck.ok('reset puts the built-in size back', int(reset.get('bytes') or -1) == built_in,
          '%s vs %d' % (reset.get('bytes'), built_in))
    status, text = board.call('GET', '/api/skills')
    row = {s.get('id'): s for s in (as_json(text) or {}).get('skills', [])}.get(ident, {})
    ck.ok('the list no longer calls it edited', row.get('edited') is False)
    ck.ok('the byte count is back', int(row.get('bytes') or -1) == built_in)

    status, text = board.call('POST', '/api/skills/body', {'id': ident, 'text': ''})
    ck.ok('an empty body is refused', status == 400 and '恢复内置' in text,
          'status %d' % status)
    status, text = board.call('POST', '/api/skills/body', {'id': 'no-such-skill', 'text': 'x'})
    ck.ok('an unknown skill is refused', status == 400,
          'status %d %s' % (status, text[:80]))
    status, text = board.call('POST', '/api/skills/body', {'id': ident, 'text': 'a' * 1801})
    ck.ok('1801 bytes is refused and says the limit',
          status == 400 and '1800' in text, 'status %d' % status)


def c5_log_section(board, ck, ssid, password):
    print('\n== C5 的告警自己走过来（PROTO_MSG_EVT_LOG）')
    status, text = board.call('GET', '/api/status')
    link = (as_json(text) or {}).get('c5link') or {}
    ck.ok('the link is up to ask', status == 200 and bool(link.get('ready')),
          'state %s' % link.get('state'))
    if not link.get('ready'):
        print('  (链路没起来，先 python -X utf8 tools/c5_flash.py --check 再用本工具)')
        return

    _, before = board.call('GET', '/api/log')
    seen_before = len([e for e in (as_json(before) or {}).get('events', [])
                       if e.get('host') == 'c5'])

    # A password that is the right length but wrong, so the board forwards it and
    # the C5's WiFi stack is the one that complains.
    board.call('POST', '/api/c5/connect',
               {'ssid': ssid, 'pass': 'definitely-wrong-pass'})
    deadline = time.time() + 45
    lines = []
    while time.time() < deadline:
        _, text = board.call('GET', '/api/log')
        events = [e for e in (as_json(text) or {}).get('events', [])
                  if e.get('host') == 'c5']
        if len(events) > seen_before:
            lines = [e.get('info') or '' for e in events]
            break
        time.sleep(2)

    ck.ok('a C5 line reaches the S3 when the association fails',
          len(lines) > seen_before,
          '%d new line(s)' % (len(lines) - seen_before))
    for line in lines[-3:]:
        print('       %s' % line[:150])

    if password:
        print('  拿真密码把链路接回去…')
        board.call('POST', '/api/c5/connect', {'ssid': ssid, 'pass': password})
        deadline = time.time() + 40
        addr = ''
        while time.time() < deadline:
            _, text = board.call('GET', '/api/c5/wifi')
            addr = ((as_json(text) or {}).get('ip') or {}).get('ip') or ''
            if addr and addr != '0.0.0.0':
                break
            time.sleep(2)
        ck.ok('the link is back on the 5 GHz AP', bool(addr) and addr != '0.0.0.0', addr)
    else:
        # This step broke the association on purpose; leaving it broken is how the
        # suite used to lose its own door (the next two steps then had no uplink
        # and skipped). /api/c5/reconnect asks the C5 to rejoin what it has in NVS,
        # so nobody needs the passphrase here.
        print('  没给 C5_PASS：用 C5 自己存着的那一组凭据把链路接回去…')
        status, text = board.call('POST', '/api/c5/reconnect', {})
        sent = status == 200 and bool((as_json(text) or {}).get('sent'))
        deadline = time.time() + 40
        addr = ''
        while sent and time.time() < deadline:
            _, text = board.call('GET', '/api/c5/wifi')
            addr = ((as_json(text) or {}).get('ip') or {}).get('ip') or ''
            if addr and addr != '0.0.0.0':
                break
            time.sleep(2)
        ck.ok('the link heals itself from the credentials the C5 kept',
              sent and bool(addr) and addr != '0.0.0.0',
              'POST %d, then ip %s' % (status, addr or '(none)'))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', default=os.environ.get('ESP32_HOST', '192.168.1.63'))
    ap.add_argument('--user', default='admin')
    ap.add_argument('--pass', dest='passwd', default='iflytek2026')
    ap.add_argument('--ssid', default='CU_kA5u_5G')
    ap.add_argument('--only', default=None, help='skills / c5log')
    args = ap.parse_args()

    ck = Checker()
    board = Board(args.board, args.user, args.passwd)
    board.login()

    if args.only is None or args.only == 'skills':
        skill_body_section(board, ck)
    if args.only is None or args.only == 'c5log':
        c5_log_section(board, ck, args.ssid, os.environ.get('C5_PASS'))

    print('\n%s' % ('BOARD FEATURES OK (%d checks)' % ck.n if not ck.bad
                    else 'BOARD FEATURES FAILED (%d of %d): %s'
                    % (len(ck.bad), ck.n, ', '.join(ck.bad))))
    return 0 if not ck.bad else 1


if __name__ == '__main__':
    sys.exit(main())
