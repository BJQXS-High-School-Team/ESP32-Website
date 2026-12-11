"""Float the S3's reset line, flash the freshly built C5 app over its USB-serial port, then hand
the reset line back and reboot the C5 from the S3.

Why the last step exists: esptool leaves the C5 in its ROM download mode often
enough to be the normal case, and a C5 sitting there is silent — the link reports
`state: idle`, the serial port prints nothing, and it stays that way until someone
notices. The S3 owns GPIO42, so the recovery belongs here, at the end of the flash
rather than in the next poor human's afternoon:

  float   - S3 lets go of GPIO42 so esptool can drive the C5's reset
  flash   - esptool writes over the C5's own USB-serial chip; the port comes
          from ESP32_C5_PORT, else whatever COM number Windows gave the
          CH340 right now (it was COM9 for months, then COM7)
  release - S3 takes the line back
  reset   - S3 pulses it: the C5 leaves download mode and boots the new image
  wait    - poll /api/status until c5link.ready, because "flashed" is not "alive"

esptool also fails the first time now and then ("No serial data received"), so the
write is attempted twice before the script gives up.

Run:
  python -X utf8 tools/c5_flash.py            # flash, then reboot and wait for ready
  python -X utf8 tools/c5_flash.py --check    # only the reset half, on the C5 already there
"""

import http.cookiejar
import json
import os
import re
import subprocess
import sys
import time
import urllib.request

# The board answers on three different addresses depending on how the uplink is
# set up: 192.168.1.53 while the S3 holds a station lease of its own, the C5's
# lease once NAPT forwards tcp/80 back to the S3, and 192.168.4.1 from the board's
# own access point. Override with --host or ESP32_HOST instead of editing this.
BASE = os.environ.get('ESP32_HOST') or 'http://192.168.1.63'
if '://' not in BASE: BASE = 'http://' + BASE
BUILD = r'D:\Github\ESP32-Website\firmware\c5\build'
USER = ('admin', 'iflytek2026')

jar = http.cookiejar.CookieJar()
op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))


def follow_door():
    """Point BASE at whichever address answers now.

    The C5's station is the door under `UPLINK_VIA_C5` 1, and `--check` resets the
    C5: the address we started on stops answering mid-run. Returns True when the
    base moved.
    """
    import sys

    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from board_door import door as pick_door

    global BASE
    fresh = pick_door(seconds=90, prefer=None)
    if fresh is None:
        return False
    if BASE == 'http://%s' % fresh:
        return False
    print('(door moved to %s)' % fresh)
    BASE = 'http://%s' % fresh
    jar.clear()
    login()
    return True


def call(path, body=None, timeout=40, retry=True):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(BASE + path, data=data,
                                 headers={'Content-Type': 'application/json'})
    try:
        with op.open(req, timeout=timeout) as r:
            return r.read().decode()
    except Exception:
        if not retry:
            raise
        if follow_door():
            req2 = urllib.request.Request(BASE + path, data=data,
                                          headers={'Content-Type': 'application/json'})
            with op.open(req2, timeout=timeout) as r:
                return r.read().decode()
        raise


def login():
    for attempt in range(12):
        try:
            call('/api/login', {'user': USER[0], 'pass': USER[1]})
            return True
        except Exception as exc:  # noqa: BLE001 - the board may still be booting
            print('login retry %d: %s' % (attempt + 1, exc))
            time.sleep(3)
    return False


def link_state():
    """(ready, state) as /api/status tells it, or (False, '?') if the read fails."""
    try:
        status = json.loads(call('/api/status'))
        link = status.get('c5link') or {}
        return bool(link.get('ready')), str(link.get('state'))
    except Exception as exc:  # noqa: BLE001
        return False, 'unreadable: %s' % exc


def probe(mode, extra=''):
    """Calls one probe mode and says so when the reply is not even JSON.

    The reply is a debug payload, so it is parsed here rather than trusted: a
    malformed one (a repeated key, an unopened brace) is worth seeing at the
    moment it is produced, not in whatever script reads it next.
    """
    try:
        body = call('/api/c5/probe?mode=%s%s' % (mode, extra))
    except Exception as exc:  # noqa: BLE001
        return 'failed: %s' % exc
    try:
        json.loads(body)
    except ValueError:
        return body[:160] + '   <-- NOT JSON'
    return body[:160]


def wake_c5(label):
    """Hand the reset line back, pulse it, and wait for the link to say ready."""
    print('%s release ->' % label, probe('release'))
    time.sleep(0.5)
    print('%s reset   ->' % label, probe('reset', '&hold=400&wait=800'))
    deadline = time.time() + 45
    while time.time() < deadline:
        ready, state = link_state()
        if ready:
            print('%s link ready (state %s)' % (label, state))
            return True
        print('%s waiting: %s' % (label, state))
        time.sleep(3)
    # One more ladder before giving up: the reset sometimes lands while the C5 is
    # still enumerating its own flash, and a climb is cheap.
    print('%s climb   ->' % label, probe('climb', '&wait=4000'))
    for _ in range(10):
        ready, state = link_state()
        if ready:
            print('%s link ready after climb (state %s)' % (label, state))
            return True
        time.sleep(2)
    print('%s link STILL not ready (state %s)' % (label, link_state()[1]))
    return False


def c5_port():
    """The C5's USB-serial port.

    It was COM9 for months and then Windows handed the same CH340 a different
    number (2026-12-10: it came back as COM7), so a hard-coded port turns a
    working board into "could not open port". ESP32_C5_PORT overrides, and the
    fallback asks Windows which COM port the CH340 is on right now.
    """
    forced = os.environ.get('ESP32_C5_PORT')
    if forced:
        return forced
    try:
        out = subprocess.run(
            ['powershell', '-NoProfile', '-Command',
             "Get-CimInstance Win32_PnPEntity | "
             "Where-Object { $_.Name -match 'CH340' } | "
             "Select-Object -ExpandProperty Name"],
            capture_output=True, text=True, timeout=20).stdout
        found = re.findall(r'\(COM\d+\)', out)
        if found:
            return found[0].strip('()')
    except Exception:  # noqa: BLE001 - a missing port is reported by esptool itself
        pass
    return 'COM9'


def esptool_cmd():
    env_py = os.path.expandvars(
        r'%USERPROFILE%\.espressif\python_env\idf5.5_py3.13_env\Scripts\python.exe')
    return [env_py, '-m', 'esptool', '--chip', 'esp32c5', '-p', c5_port(), '-b', '460800',
            '--before', 'default_reset', '--after', 'hard_reset', '--connect-attempts', '8',
            'write_flash', '--flash_mode', 'dio', '--flash_freq', '80m', '--flash_size', '4MB',
            '0x2000', BUILD + r'\bootloader\bootloader.bin',
            '0x8000', BUILD + r'\partition_table\partition-table.bin',
            '0x10000', BUILD + r'\esp32c5_coproc.bin']


def flash():
    for attempt in (1, 2):
        print('esptool write_flash (attempt %d)' % attempt)
        res = subprocess.run(esptool_cmd(), cwd=BUILD)
        print('  exit =', res.returncode)
        if res.returncode == 0:
            return True
        # A failed connect leaves the port in whatever state esptool left it, and
        # the C5 may not have been touched at all: float again before retrying.
        print('  retrying after', probe('float', '&wait=200'))
        time.sleep(1.5)
    return False


def main():
    check_only = '--check' in sys.argv[1:]
    if not login():
        print('LOGIN FAILED - is the board up?')
        return 1
    print('link now:', link_state())

    if not check_only:
        print('float ->', probe('float', '&wait=200'))
        time.sleep(0.5)
        if not flash():
            print('FLASH FAILED - the C5 still has its old image')
            wake_c5('after-failure:')  # do not leave it in download mode either
            return 1

    ok = wake_c5('after-flash:' if not check_only else 'check:')
    print('C5 READY' if ok else 'C5 NOT READY')
    return 0 if ok else 1


if __name__ == '__main__':
    raise SystemExit(main())
