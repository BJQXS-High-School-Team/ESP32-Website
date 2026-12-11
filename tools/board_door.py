# -*- coding: utf-8 -*-
"""Which door is the board behind right now?

With `UPLINK_VIA_C5` 1 the board is reached through the C5's station, so anything
that resets the C5 takes that address away for ten to sixty seconds and the S3's
fallback STA answers on a different one. Two checks kept talking to the address
they started on and reported timeouts as board failures:

    features  GET /api/log -> WinError 10060
    c5reset   reset -> timed out, climb -> WinError 10060

`door()` probes both addresses and returns the one that answers, so a check can
bounce the radio and then carry on where the board actually is.
"""
import json
import os
import time
import urllib.error
import urllib.request

HOSTS = [h for h in (
    os.environ.get('ESP32_HOST', ''),
    os.environ.get('ESP32_HOST_FALLBACK', '192.168.1.53'),
    '192.168.1.63',
    '192.168.1.53',
) if h]


def bare(host):
    """`http://192.168.1.63` -> `192.168.1.63` (http.client and socket want this)."""
    return host.replace('http://', '').replace('https://', '').rstrip('/')


def candidates():
    out = []
    for host in HOSTS:
        h = bare(host)
        if h and h not in out:
            out.append(h)
    return out


def answering(host, timeout=5):
    """True when something HTTP answers on that address (401 counts: the board is up)."""
    try:
        urllib.request.urlopen('http://%s/api/healthz' % bare(host), timeout=timeout)
        return True
    except urllib.error.HTTPError:
        return True
    except Exception:  # noqa: BLE001
        return False


def door(seconds=90, pause=2.0, prefer=None):
    """The first address that answers, waiting up to `seconds` for one to appear."""
    deadline = time.time() + seconds
    while True:
        order = candidates()
        if prefer and bare(prefer) in order:
            order.remove(bare(prefer))
            order.insert(0, bare(prefer))
        for host in order:
            if answering(host):
                return host
        if time.time() >= deadline:
            return None
        time.sleep(pause)


def opener(user='admin', password='iflytek2026', seconds=90):
    """(opener, host) logged in on whichever door is up."""
    host = door(seconds)
    if host is None:
        raise RuntimeError('no door answers: %s' % ', '.join(candidates()))
    op = urllib.request.build_opener(urllib.request.HTTPCookieProcessor())
    body = json.dumps({'user': user, 'pass': password}).encode()
    op.open(urllib.request.Request('http://%s/api/login' % host, data=body,
                                   headers={'Content-Type': 'application/json'}), timeout=20).read()
    return op, host
