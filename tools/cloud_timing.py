#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""云端请求的板侧耗时：烧板前后各跑一次，比同一件事差多少。

为什么单独一个工具：`src/Cloud.cpp` 在 2026-12 从"每条请求新开一条 TLS"改成
"复用一条会话"（`CLOUD_KEEPALIVE_S`），但云端每条响应本身就要 1.3–2.7 s（链路与
反向代理，不在仓库里），所以"同步变快了"这种话必须带数字说。

这个工具只做一件事：连着打 N 次 `GET /api/cloud/backups`，逐条报毫秒数与总数。
老固件（每条请求一次握手）与带会话复用的固件，同一台板子、同一个网络，差别一眼看出。

用法：
    python -X utf8 tools/cloud_timing.py                 # 5 次
    python -X utf8 tools/cloud_timing.py --count 8
    python -X utf8 tools/cloud_timing.py --path /api/cloud/conflicts

注意：SNTP 没校准（刚上电 1–2 分钟）时 TLS 握手会失败，报"连不上云端"是时钟问题，
不是网络；等一会儿再跑。
"""
import argparse
import http.client
import json
import sys
import time

USER = ("admin", "iflytek2026")


def call(board, method, path, body=None, cookie=None, timeout=90):
    conn = http.client.HTTPConnection(board, 80, timeout=timeout)
    headers = {"Connection": "close"}
    payload = None
    if body is not None:
        payload = json.dumps(body, ensure_ascii=False).encode("utf-8")
        headers["Content-Type"] = "application/json; charset=utf-8"
    if cookie:
        headers["Cookie"] = "sid=" + cookie
    started = time.time()
    conn.request(method, path, payload, headers)
    res = conn.getresponse()
    raw = res.read().decode("utf-8", "replace")
    elapsed = (time.time() - started) * 1000.0
    head = dict((k.lower(), v) for k, v in res.getheaders())
    conn.close()
    return res.status, head, raw, elapsed


def login(board, user, password):
    status, head, raw, _ = call(board, "POST", "/api/login", {"user": user, "pass": password})
    cookie = None
    for part in (head.get("set-cookie") or "").split(";"):
        part = part.strip()
        if part.startswith("sid="):
            cookie = part[4:]
    return status, cookie, raw


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", default="192.168.1.53")
    ap.add_argument("--path", default="/api/cloud/backups")
    ap.add_argument("--count", type=int, default=5)
    args = ap.parse_args()

    status, cookie, raw = login(args.board, *USER)
    if status != 200 or not cookie:
        print("login -> %r %s" % (status, raw[:120]))
        return 1

    times = []
    bad = 0
    for i in range(args.count):
        status, _, body, ms = call(args.board, "GET", args.path, None, cookie)
        ok = status == 200
        if not ok:
            bad += 1
        print("%d: %5.0f ms  %d  %s" % (i + 1, ms, status, body[:90].replace("\n", " ")))
        times.append(ms)

    if not times:
        return 1
    total = sum(times)
    print()
    print("%s x%d: total %.1f s, min %.0f ms, max %.0f ms, mean %.0f ms" % (
        args.path, len(times), total / 1000.0, min(times), max(times), total / len(times)))
    if bad:
        print("%d of %d not 200" % (bad, len(times)))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
