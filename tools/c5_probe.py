# -*- coding: utf-8 -*-
"""Ask the probe the same question three ways and print the answers.

    python tools/c5_probe.py [ip]

Logs in as admin, then calls GET /api/c5/probe?mode=high|low|float|pulse. One
request per mode, one connection per request (the portal closes after each answer).
"""
import http.client
import json
import sys
import time
import urllib.parse

HOST = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.53"
USER = "admin"
PASS = "iflytek2026"


def call(method, path, body=None, cookie=None, retries=3):
    for attempt in range(retries):
        try:
            conn = http.client.HTTPConnection(HOST, 80, timeout=40)
            headers = {}
            if body is not None:
                headers["Content-Type"] = "application/json"
            if cookie:
                headers["Cookie"] = cookie
            conn.request(method, path, body=body, headers=headers)
            resp = conn.getresponse()
            data = resp.read()
            set_cookie = resp.getheader("Set-Cookie") or ""
            conn.close()
            return resp.status, data, set_cookie.split(";")[0] if set_cookie else ""
        except (http.client.HTTPException, OSError) as exc:
            if attempt == retries - 1:
                return 0, str(exc).encode(), ""
            time.sleep(2)
    return 0, b"", ""


def main():
    payload = json.dumps({"user": USER, "pass": PASS})
    status, data, cookie = call("POST", "/api/login", payload)
    print("login", status, cookie[:24])
    if status != 200 or not cookie:
        print(data[:200])
        return 1

    for mode in ("high", "low", "float", "pulse"):
        status, data, _ = call("GET", "/api/c5/probe?mode=" + urllib.parse.quote(mode),
                               cookie=cookie)
        text = data.decode("utf-8", "replace")
        print(mode, status, text[:300])
    return 0


if __name__ == "__main__":
    sys.exit(main())
