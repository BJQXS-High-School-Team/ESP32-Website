"""Check the C5's inbound forwarder: http://<c5 lease>/ must reach the S3 portal.

The C5 runs a user-space proxy on :80 (firmware/c5/main/port_forward.c) that dials
10.7.0.2:80 over the SDIO link, so a browser on the same Wi-Fi can open the board
by the coprocessor's DHCP address. This script proves that path end to end:
log in, make sure the C5 has a lease, then fetch the same URL twice - once from
the coprocessor's address and once from the S3's own STA address - and compare.

Usage:
    python -X utf8 tools/c5_inbound_check.py            # uses ESP32_HOST
    python -X utf8 tools/c5_inbound_check.py --ssid NAME --pass SECRET

With UPLINK_VIA_C5=1 the S3 has no station of its own, so ESP32_HOST has to be
the coprocessor's lease; the two legs then collapse into one and the script says
so instead of comparing an address with itself.
"""
import argparse
import http.cookiejar
import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request

BASE = os.environ.get('ESP32_HOST') or 'http://192.168.1.53'
PATH = '/'
jar = http.cookiejar.CookieJar()
opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))


def call(path, body=None, timeout=25):
    req = urllib.request.Request(BASE + path, data=body,
                                 headers={'Content-Type': 'application/json'})
    try:
        with opener.open(req, timeout=timeout) as r:
            return json.loads(r.read().decode() or '{}')
    except urllib.error.HTTPError as exc:
        return {'ok': False, 'status': exc.code}
    except Exception as exc:
        return {'ok': False, 'error': str(exc)}


def fetch(url, timeout=15):
    """Unauthenticated fetch: (status, bytes) or (0, error text)."""
    try:
        # A fresh opener on purpose: no cookie jar, so both sides see the same
        # anonymous request and the only variable left is the path taken.
        with urllib.request.urlopen(url, timeout=timeout) as r:
            return r.status, len(r.read())
    except urllib.error.HTTPError as exc:
        return exc.code, len(exc.read() or b'')
    except Exception as exc:
        return 0, str(exc)


def lease():
    info = call('/api/c5/wifi')
    ip = (info.get('ip') or {}).get('ip')
    if (info.get('sta') or {}).get('connected') and ip not in (None, '', '0.0.0.0'):
        return ip
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ssid', default='')
    ap.add_argument('--pass', dest='password', default='')
    args = ap.parse_args()

    login = call('/api/login', b'{"user":"admin","pass":"iflytek2026"}')
    if not login.get('ok'):
        print('LOGIN FAILED', login)
        return 1

    ip = lease()
    if ip is None and args.ssid:
        print('connect', call('/api/c5/connect', json.dumps(
            {'ssid': args.ssid, 'pass': args.password}).encode()))
        import time
        for _ in range(45):
            ip = lease()
            if ip:
                break
            time.sleep(1)
    if ip is None:
        print('NO LEASE - the coprocessor is not on Wi-Fi (POST /api/c5/connect)')
        return 1

    proxied = fetch('http://%s%s' % (ip, PATH))
    print('c5 lease      %s' % ip)
    if urllib.parse.urlparse(BASE).hostname == ip:
        # UPLINK_VIA_C5=1: the S3 has no station of its own, so this lease is the
        # only address the board has. There is no second path to compare with -
        # a page coming back over the coprocessor is the whole check.
        print('direct        (same address: the uplink lives on the C5)')
        print('via c5        %s' % (proxied,))
        if proxied[0] != 200 or proxied[1] < 1024:
            print('FAILED: %s' % (proxied,))
            return 1
        print('C5 INBOUND OK (%d bytes through the coprocessor, single path)' % proxied[1])
        return 0
    direct = fetch(BASE + PATH)
    print('direct        %s' % (direct,))
    print('via c5        %s' % (proxied,))
    if proxied[0] == 0:
        print('FAILED: %s' % proxied[1])
        return 1
    if proxied[0] != direct[0]:
        print('FAILED: status %d through the C5, %d directly' % (proxied[0], direct[0]))
        return 1
    if proxied[1] != direct[1]:
        print('FAILED: %d bytes through the C5, %d directly' % (proxied[1], direct[1]))
        return 1
    print('C5 INBOUND OK (%d bytes through the coprocessor)' % proxied[1])
    return 0


if __name__ == '__main__':
    sys.exit(main())
