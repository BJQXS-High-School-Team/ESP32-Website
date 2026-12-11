"""Phase 7.1：把 15 KB 那段低水位归因到具体的操作上。

python tools/mem_probe.py [--board 192.168.1.53]

`/api/status` 的 `heap.min` 是开机以来的最小值，所以"谁把它压下去"只能靠
**先复位、再逐步施加操作**来归因：
  基线（空闲 20 秒） → 一个模型回合（TLS 握手） → 一次云同步 → 一次备份导出
每一步之后读一次 min，只有它真的下降了才说明是这一步。
"""
import argparse
import http.cookiejar
import json
import time
import urllib.error
import urllib.request

PROBE = '只回答两个字：收到'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', default='192.168.1.53')
    ap.add_argument('--user', default='admin')
    ap.add_argument('--pass', dest='password', default='iflytek2026')
    ap.add_argument('--skip-agent', action='store_true',
                    help='模型回合单独跑（tools/agent_run.py），这里只量空闲/同步/导出')
    args = ap.parse_args()

    jar = http.cookiejar.CookieJar()
    opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
    base = 'http://' + args.board

    def call(method, path, body=None, timeout=300):
        data = None if body is None else json.dumps(body).encode()
        req = urllib.request.Request(base + path, data=data, method=method)
        if data:
            req.add_header('Content-Type', 'application/json')
        try:
            with opener.open(req, timeout=timeout) as resp:
                return resp.status, resp.read()
        except urllib.error.HTTPError as exc:
            return exc.code, exc.read()

    def status():
        code, raw = call('GET', '/api/status')
        if code != 200:
            return None
        data = json.loads(raw.decode())
        heap = data.get('heap', {})
        return {'free': heap.get('free'), 'min': heap.get('min'),
                'block': heap.get('block'), 'psram': heap.get('psram'),
                'uptime': data.get('uptime')}

    def sample(seconds, label):
        low = None
        end = time.time() + seconds
        while time.time() < end:
            now = status()
            if now:
                if low is None or now['free'] < low['free']:
                    low = now
            time.sleep(1.0)
        print('  %-22s free_now=%s min=%s block=%s psram=%s' %
              (label, low['free'] if low else '?', low['min'] if low else '?',
               low['block'] if low else '?', low['psram'] if low else '?'))
        return low

    call('POST', '/api/login', {'user': args.user, 'pass': args.password})
    first = status()
    print('after boot: free=%d min=%d block=%d psram=%d uptime=%d' %
          (first['free'], first['min'], first['block'], first['psram'], first['uptime']))
    if first['uptime'] > 120:
        print('警告：这块板子已经跑了 %d 秒，heap.min 是开机以来的最小值；' % first['uptime'])
        print('      要归因请先复位（python tools/serial_capture.py COM8 1 x.bin 115200 --reset）。')

    sample(10, 'idle')

    if args.skip_agent:
        print('agent turn: skipped (run tools/agent_run.py separately, then re-read /api/status)')
    else:
        print('agent turn (TLS handshake + stream)')
        started = time.time()
        req = urllib.request.Request(base + '/api/agent',
                                     data=json.dumps({'prompt': PROBE}).encode(),
                                     headers={'Content-Type': 'application/json'},
                                     method='POST')
        try:
            with opener.open(req, timeout=300) as resp:
                for _ in resp:  # 只读到流结束，内容不重要
                    pass
        except Exception as exc:  # 流断掉也不该让归因实验白跑
            print('  stream ended: %s' % exc)
        print('  took %.1f s' % (time.time() - started))
        sample(5, 'after an agent turn')

    # 同步现在只排队：POST 秒回 202，真正的一轮跑在板子的 cloud 任务里。
    # 所以这里量的是"从排队到跑完"，而峰值内存要等它跑完再采。
    print('cloud sync (192-record table + per-object reads)')
    started = time.time()
    code, raw = call('POST', '/api/cloud/sync', {}, timeout=60)
    print('  queue: %s %s  %.1f s' % (code, raw.decode()[:110], time.time() - started))
    while time.time() - started < 600:
        time.sleep(5)
        code, raw = call('GET', '/api/cloud', timeout=30)
        try:
            doc = json.loads(raw.decode('utf-8'))
        except Exception:
            continue
        if not doc.get('running') and not doc.get('queued'):
            last = doc.get('last') or {}
            print('  done in %.1f s: pushed %s, pulled %s, conflicts %s' %
                  (time.time() - started, last.get('pushed'), last.get('pulled'),
                   last.get('conflicts')))
            break
    sample(5, 'after a cloud sync')

    print('backup export (every whitelisted object read once)')
    started = time.time()
    code, raw = call('GET', '/api/backup/export', timeout=600)
    print('  %s %d bytes  %.1f s' % (code, len(raw), time.time() - started))
    sample(5, 'after a backup export')

    last = status()
    print('final: free=%d min=%d block=%d psram=%d' %
          (last['free'], last['min'], last['block'], last['psram']))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
