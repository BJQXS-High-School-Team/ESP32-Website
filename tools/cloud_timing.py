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
    python -X utf8 tools/cloud_timing.py --budget-ms 2800  # 均值超了就以 1 退出

`--budget-ms` 是给"烧完板子那串验收"用的：老镜像的均值是 3,303 ms（见下面 BEFORE_MS），
带会话复用的镜像应当低于那个数，把这条写成闸门比靠眼睛比数字可靠。

注意：SNTP 没校准（刚上电 1–2 分钟）时 TLS 握手会失败，报"连不上云端"是时钟问题，
不是网络；等一会儿再跑。
"""
import os
import argparse
import http.client
import json
import sys
import time

USER = ("admin", "iflytek2026")

# The mean measured on the 2026-12-08 mirror, which opened one TLS session per
# request (see ROADMAP 7.2). Printed beside today's number so the output says
# what it is being compared against, instead of asking the reader to remember.
BEFORE_MS = 3303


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
    ap.add_argument("--board", default=os.environ.get("ESP32_HOST", "192.168.1.63"))
    ap.add_argument("--path", default="/api/cloud/backups")
    ap.add_argument("--count", type=int, default=5)
    ap.add_argument("--budget-ms", type=int, default=0,
                    help="fail when the mean is above this (0 = just report)")
    args = ap.parse_args()

    # http.client wants a bare host: `--board http://192.168.1.63` used to fail
    # with a DNS error that read like the board was down.
    board = args.board.replace("http://", "").replace("https://", "").rstrip("/")
    status, cookie, raw = login(board, *USER)
    if status != 200 or not cookie:
        print("login -> %r %s" % (status, raw[:120]))
        return 1

    times = []
    bodies = []
    bad = 0
    for i in range(args.count):
        status, _, body, ms = call(board, "GET", args.path, None, cookie)
        bodies.append(body or "")
        ok = status == 200
        if not ok:
            bad += 1
        print("%d: %5.0f ms  %d  %s" % (i + 1, ms, status, body[:90].replace("\n", " ")))
        times.append(ms)

    if not times:
        return 1
    total = sum(times)
    mean = total / len(times)
    print()
    print("%s x%d: total %.1f s, min %.0f ms, max %.0f ms, mean %.0f ms" % (
        args.path, len(times), total / 1000.0, min(times), max(times), mean))
    print("before (one handshake per request): %d ms -> now %d ms (%.0f%%)"
          % (BEFORE_MS, mean, 100.0 * mean / BEFORE_MS))
    if len(times) >= 2:
        print("first %d ms, rest mean %.0f ms" % (
            times[0], sum(times[1:]) / (len(times) - 1)))
    if bad:
        print("%d of %d not 200" % (bad, len(times)))
        # 5 次全 502 "连不上 <宿主>"、每次 15 s：板子到云端那一跳断了，和"会话没复用"
        # 没有关系。这一条不能记成计时回归 —— 2026-12-12 就是这样，五分钟后同一个请求
        # 全部 200。用 2 退出，调用方会把它记成 skip 而不是 FAIL。
        unreachable = bad == len(times) and all("连不上" in b for b in bodies)
        if unreachable:
            print("the board cannot reach the cloud right now (%s): nothing to measure"
                  % bodies[0][:80].replace("\n", " "))
            return 2
        return 1
    if args.budget_ms and mean > args.budget_ms:
        # 预算是在安静网络下量的（3,303 -> 2,073 ms）。天气不好时暖请求也能到
        # 3,000 ms，那说明不了"没复用" —— 判据换成比值：暖请求必须明显便宜于
        # 冷请求，预算只在冷请求本身也便宜时才当硬线。
        warm = sum(times[1:]) / (len(times) - 1) if len(times) >= 2 else times[0]
        reused = warm <= 0.6 * times[0]
        if reused:
            print("mean %.0f ms is above the %d ms budget, but the first request cost %d ms "
                  "and the rest averaged %.0f ms (%.0f%%): the session is being reused, "
                  "the network is just slower today"
                  % (mean, args.budget_ms, times[0], warm, 100.0 * warm / times[0]))
            return 0
        print("mean %.0f ms is above the %d ms budget and the warm requests did not get "
              "cheaper (first %d ms, rest %.0f ms): the session is not being reused"
              % (mean, args.budget_ms, times[0], warm))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
