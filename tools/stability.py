"""Sample /api/status into a CSV so a long stability run leaves evidence.

The board reports heap.min as the minimum since boot, so the useful numbers
are free (now), min (worst since boot), psram and the block count. A run that
lasts hours is only worth reporting if every row is stamped with the real
time and the uptime the board itself reports -- if the board rebooted, the
uptime goes backwards and the CSV shows it.

    python tools/stability.py --minutes 30 --interval 30 --out tools/stability.csv
"""
import argparse
import csv
import http.cookiejar
import io
import json
import os
import time
import urllib.request


def board_call(opener, url, body=None, timeout=25):
    req = urllib.request.Request(url, data=body, headers={'Content-Type': 'application/json'})
    with opener.open(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode('utf-8'))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', default='192.168.1.53')
    # bob, not admin, and that is on purpose: the board keeps one session per account,
    # so a monitor that logs in every minute as admin kicks the operator out of their
    # own browser tab every minute. /api/status answers a plain user just fine.
    ap.add_argument('--user', default='bob')
    ap.add_argument('--pass', dest='password', default='bob123456')
    ap.add_argument('--minutes', type=float, default=30.0)
    ap.add_argument('--interval', type=float, default=30.0)
    ap.add_argument('--out', default='tools/stability.csv')
    args = ap.parse_args()

    base = 'http://%s' % args.board
    jar = http.cookiejar.CookieJar()
    opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))

    deadline = time.time() + args.minutes * 60.0
    rows = 0
    fails = 0
    rebooted = 0
    last_uptime = None

    new_file = not os.path.exists(args.out)
    with io.open(args.out, 'a', encoding='utf-8', newline='') as handle:
        writer = csv.writer(handle)
        if new_file:
            writer.writerow(['at', 'uptime_s', 'free', 'min', 'max_block', 'psram', 'rssi', 'ip', 'sessions', 'http'])
        while time.time() < deadline:
            started = time.time()
            try:
                board_call(opener, base + '/api/login',
                           json.dumps({'user': args.user, 'pass': args.password}).encode())
                status = board_call(opener, base + '/api/status')
            except Exception as exc:  # noqa: BLE001 - a stability run must survive a bad second
                fails += 1
                print('%s  no answer (%s)' % (time.strftime('%H:%M:%S'), exc), flush=True)
                time.sleep(max(1.0, args.interval - (time.time() - started)))
                continue

            heap = status.get('heap', {})
            sta = status.get('sta', {})
            captures = status.get('captures', {})
            sessions = status.get('pass', {})
            uptime = status.get('uptime', 0)
            if last_uptime is not None and uptime < last_uptime:
                rebooted += 1
                print('%s  uptime went backwards: %s -> %s (board rebooted)'
                      % (time.strftime('%H:%M:%S'), last_uptime, uptime), flush=True)
            last_uptime = uptime

            writer.writerow([
                time.strftime('%Y-%m-%d %H:%M:%S'),
                uptime,
                heap.get('free'),
                heap.get('min'),
                heap.get('block'),
                heap.get('psram'),
                sta.get('rssi'),
                sta.get('ip', ''),
                sessions.get('sessions'),
                captures.get('http'),
            ])
            handle.flush()
            rows += 1
            if rows % 10 == 0:
                print('%s  %d samples, free %s, min %s, fails %d'
                      % (time.strftime('%H:%M:%S'), rows, heap.get('free'), heap.get('min'), fails),
                      flush=True)
            time.sleep(max(1.0, args.interval - (time.time() - started)))

    print('STABILITY DONE rows=%d fails=%d reboots=%d out=%s' % (rows, fails, rebooted, args.out),
          flush=True)


if __name__ == '__main__':
    main()
