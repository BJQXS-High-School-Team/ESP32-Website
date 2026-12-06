"""Power-loss experiment: reset the board in the middle of a write, then check
what survived.

The claim this tests is in src/BackupStore.cpp's header and in
protocol/storage_core.c's put: every write goes to "<name>.tmp" and is renamed
into place, so a board that loses power mid-write must come back holding
either the old value or the new one -- never a torn one -- and any stray temp
file must be swept at mount instead of being listed, backed up or synced.

Writes are 30 KB onto the internal LittleFS, which takes long enough (hundreds
of milliseconds) that a reset lands inside it.
"""

import argparse
import http.cookiejar
import json
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

import serial

BASE = 'http://192.168.1.53'
PROJECT = 'pl'
PATH = 'big.html'
BODY_BYTES = 30000


def new_session():
    jar = http.cookiejar.CookieJar()
    return urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))


def call(opener, method, path, body=None, timeout=30):
    data = None
    headers = {'Accept': 'application/json'}
    if body is not None:
        data = json.dumps(body).encode('utf-8')
        headers['Content-Type'] = 'application/json'
    request = urllib.request.Request(BASE + path, data=data, headers=headers, method=method)
    try:
        with opener.open(request, timeout=timeout) as response:
            raw = response.read()
            return response.status, raw
    except urllib.error.HTTPError as error:
        return error.code, error.read()
    except Exception as error:  # noqa: BLE001 - a reset mid-request is the point
        return 0, str(error).encode('utf-8', 'replace')


def login(opener, user, password):
    status, raw = call(opener, 'POST', '/api/login', {'user': user, 'pass': password})
    return status == 200, raw


def payload(iteration):
    head = '<h1>iteration %d</h1>\n' % iteration
    filler = ('row %04d - the quick brown fox jumps over the lazy dog\n' % iteration)
    text = head + ''.join(filler for _ in range(BODY_BYTES // len(filler)))
    return text


def reset_board(port, hold_ms):
    with serial.Serial(port, 115200, timeout=1) as link:
        link.dtr = False
        link.rts = True
        time.sleep(hold_ms / 1000.0)
        link.rts = False
        time.sleep(0.2)


def wait_up(opener, timeout_s):
    started = time.time()
    while time.time() - started < timeout_s:
        status, _ = call(opener, 'GET', '/api/status', timeout=5)
        if status in (200, 401):
            return True
        time.sleep(0.4)
    return False


def read_file(opener):
    query = urllib.parse.urlencode({'project': PROJECT, 'path': PATH})
    status, raw = call(opener, 'GET', '/api/workspace/file?' + query)
    if status != 200:
        return None, raw[:200]
    try:
        return json.loads(raw.decode('utf-8')).get('text'), raw[:120]
    except Exception:  # noqa: BLE001
        return None, raw[:120]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--com', default='COM8')
    parser.add_argument('--user', default='admin')
    parser.add_argument('--pass', dest='password', default='iflytek2026')
    parser.add_argument('--rounds', type=int, default=8)
    parser.add_argument('--delays', default='',
                        help='comma separated seconds, overrides the built-in spread')
    args = parser.parse_args()

    opener = new_session()
    ok, raw = login(opener, args.user, args.password)
    if not ok:
        print('login failed: %s' % raw[:200])
        return 1

    status, _ = call(opener, 'POST', '/api/workspace', {'name': PROJECT, 'title': 'power loss'})
    print('create project: %d (400 means it was already there)' % status)

    # Baseline: how long does an uninterrupted 30 KB write take? The reset
    # delays are chosen to land inside that window.
    current = payload(0)
    put_body = {'project': PROJECT, 'path': PATH, 'text': current}
    started = time.time()
    status, raw = call(opener, 'PUT', '/api/workspace/file', put_body, timeout=30)
    baseline = time.time() - started
    print('baseline write: %d in %.2f s (%s)' % (status, baseline, raw[:80].decode('utf-8', 'replace')))

    # Spread across the baseline write instead of all landing before the
    # rename: an experiment that can only produce one answer is not measuring
    # anything.
    if args.delays:
        delays = [float(part) for part in args.delays.split(",") if part.strip()]
    else:
        delays = [0.02, 0.08, 0.18, 0.30, 0.45, 0.60, 0.80, 1.00]
    delays = delays[: args.rounds]
    outcomes = []
    for index, delay in enumerate(delays, start=1):
        before = current
        after = payload(index)

        def writer():
            try:
                opener2 = new_session()
                login(opener2, args.user, args.password)
                call(opener2, 'PUT', '/api/workspace/file',
                     {'project': PROJECT, 'path': PATH, 'text': after}, timeout=40)
            except Exception:  # noqa: BLE001
                pass

        thread = threading.Thread(target=writer, daemon=True)
        thread.start()
        time.sleep(delay)
        reset_board(args.com, 120)
        thread.join(timeout=10)

        opener = new_session()
        if not wait_up(opener, 45):
            print('round %d: board did not come back within 45 s' % index)
            outcomes.append('dead')
            continue
        if not login(opener, args.user, args.password)[0]:
            print('round %d: could not log in after reboot' % index)
            outcomes.append('no-login')
            continue

        text, preview = None, b""
        for attempt in range(12):
            text, preview = read_file(opener)
            if text is not None or b"need_login" not in preview:
                break
            time.sleep(2)
            login(opener, args.user, args.password)
        if text == before:
            verdict = 'old'
        elif text == after:
            verdict = 'new'
        elif text is None:
            verdict = 'unreadable %s' % preview
        else:
            verdict = 'TORN (%d bytes, expected %d or %d)' % (len(text), len(before), len(after))
        outcomes.append(verdict)
        print('round %d: reset after %.2f s -> %s' % (index, delay, verdict))

        status, raw = call(opener, 'GET', '/api/log?stream=http&n=80')
        if status == 200 and b'swept' in raw:
            for line in raw.decode('utf-8', 'replace').splitlines():
                if 'swept' in line:
                    print('   log: %s' % line.strip()[:160])
                    break
        current = text if text else before

    bad = [item for item in outcomes if item not in ('old', 'new')]
    print('POWERLOSS %s rounds=%d outcomes=%s' % ('OK' if not bad else 'FAILED',
                                                  len(outcomes), outcomes))
    return 0 if not bad else 1


if __name__ == '__main__':
    sys.exit(main())
