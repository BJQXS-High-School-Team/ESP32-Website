# -*- coding: utf-8 -*-
"""把 `tools/stability.csv` 读成一段能写进文档的话。

长跑采样本身只是每秒一行数字，真正要说清楚的是四件事：
1. 跑了多久（uptime 从多少到多少，中间有没有重启）；
2. 内部内存会不会慢慢往下走（free 的斜率，按"每次请求"摊，比按时间摊更有意义）；
3. 有没有掉到过危险水位（min_free 是开机以来的最低点）；
4. 链路和会话有没有反复断（sessions、rssi、http 的走向）。

用法：python tools/stability_report.py [--csv tools/stability.csv]
"""
import argparse
import csv
import io
import sys


def load(path):
    rows = []
    with io.open(path, encoding='utf-8') as f:
        for rec in csv.DictReader(f):
            try:
                rows.append({
                    'at': rec['at'],
                    'uptime': int(rec['uptime_s']),
                    'free': int(rec['free']),
                    'min': int(rec['min']),
                    'block': int(rec['max_block']),
                    'psram': int(rec['psram']),
                    'rssi': int(rec['rssi']),
                    'ip': rec['ip'],
                    'sessions': int(rec['sessions']),
                    'http': int(rec['http']),
                })
            except (KeyError, ValueError):
                continue
    return rows


def kbytes(n):
    return '%.1f KB' % (n / 1024.0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--csv', default='tools/stability.csv')
    args = ap.parse_args()
    rows = load(args.csv)
    if not rows:
        print('no rows in %s' % args.csv)
        return 1

    first, last = rows[0], rows[-1]
    span = last['uptime'] - first['uptime']
    reboots = sum(1 for a, b in zip(rows, rows[1:]) if b['uptime'] < a['uptime'])
    print('%d rows, %s -> %s' % (len(rows), first['at'], last['at']))
    print('uptime %d -> %d s (%.1f h), %d reboot(s)' % (
        first['uptime'], last['uptime'], span / 3600.0, reboots))

    frees = [r['free'] for r in rows]
    print('free: first %s, last %s, min %s, max %s' % (
        kbytes(frees[0]), kbytes(frees[-1]), kbytes(min(frees)), kbytes(max(frees))))
    mins = [r['min'] for r in rows]
    print('min_free ever: %s (last row) -> %s (worst seen)' % (kbytes(mins[0]), kbytes(min(mins))))
    blocks = [r['block'] for r in rows]
    print('largest block: min %s, last %s' % (kbytes(min(blocks)), kbytes(blocks[-1])))

    requests = last['http'] - first['http']
    drift = frees[-1] - frees[0]
    print('http requests served: %d' % requests)
    if requests > 0:
        print('free drift: %s over %d requests (%+.1f B per request)' % (
            kbytes(drift), requests, drift / float(requests)))
    if span > 0:
        print('free drift: %+.1f B per hour' % (drift / (span / 3600.0)))

    sessions = [r['sessions'] for r in rows]
    print('sessions: max %d, nonzero in %d row(s)' % (max(sessions), sum(1 for s in sessions if s)))
    rssis = [r['rssi'] for r in rows]
    print('rssi: %d .. %d dBm' % (min(rssis), max(rssis)))
    ips = sorted({r['ip'] for r in rows})
    print('ip(s): %s' % ', '.join(ips))

    worst = min(rows, key=lambda r: r['min'])
    print('worst min_free at %s (uptime %d s)' % (worst['at'], worst['uptime']))
    if reboots:
        for a, b in zip(rows, rows[1:]):
            if b['uptime'] < a['uptime']:
                print('  reboot between %s (uptime %d) and %s (uptime %d)' % (
                    a['at'], a['uptime'], b['at'], b['uptime']))
    return 0


if __name__ == '__main__':
    sys.exit(main())
