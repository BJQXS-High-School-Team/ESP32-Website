# -*- coding: utf-8 -*-
"""把云端的对象收拢到"这块板子真的在跟踪的那些键"。

为什么需要它：板子的同步表最多 96 行（`SYNC_MAX_RECORDS`），而云端一个账号能存 2000 个
对象。测试、探针、删掉的项目都会在云端留下板子不再跟踪的键，一旦云端条数超过板子能读的
上限，同步会直接拒绝并说"云端清单超过 96 条"——那句话是真的，但它不告诉你怎么收拾。

这个脚本做的事：拿板子的记录清单当"保留集"，云端多出来的键用 DELETE 标成墓碑（不是硬删，
墓碑下次 `gc` 掉），默认只报告，加 `--apply` 才真删。

用法：
  python tools/cloud_prune.py            # 只看
  python tools/cloud_prune.py --apply    # 真删
"""
import argparse
import http.cookiejar
import json
import sys
import urllib.error
import urllib.request

BOARD = 'http://192.168.1.53'
CLOUD = 'https://esp32.zuoqirun.top'
TOKEN_FILE = 'include/Secrets.h'


def read_token(path=TOKEN_FILE):
    import io
    text = io.open(path, encoding='utf-8').read()
    marker = 'SECRET_CLOUD_DEVICE_TOKEN'
    at = text.find(marker)
    if at < 0:
        raise SystemExit('no %s in %s' % (marker, path))
    quote = text.find('"', at)
    end = text.find('"', quote + 1)
    return text[quote + 1:end]


def board_session():
    jar = http.cookiejar.CookieJar()
    opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
    data = json.dumps({'user': 'admin', 'pass': 'iflytek2026'}).encode()
    req = urllib.request.Request(BOARD + '/api/login', data=data,
                                 headers={'Content-Type': 'application/json'})
    with opener.open(req, timeout=30) as r:
        if r.status != 200:
            raise SystemExit('board login failed')
    return opener


def board_keys(opener):
    with opener.open(BOARD + '/api/sync/export', timeout=180) as r:
        blob = r.read().decode('utf-8', 'replace')
    keys = []
    for line in blob.split('\n'):
        if line.startswith('R|'):
            keys.append(line.split('|')[1])
    return keys


def cloud(rows_token, method, path, body=None):
    data = None if body is None else body
    req = urllib.request.Request(CLOUD + path, data=data, method=method,
                                 headers={'X-Device-Token': rows_token,
                                          'Content-Type': 'application/octet-stream'})
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--apply', action='store_true')
    args = ap.parse_args()

    token = read_token()
    opener = board_session()
    keep = set(board_keys(opener))
    print('board tracks %d keys' % len(keep))

    status, body = cloud(token, 'GET', '/api/v1/sync')
    if status != 200:
        raise SystemExit('cloud list failed: %s %s' % (status, body[:120]))
    listing = json.loads(body)
    remote = [o for o in listing.get('objects', [])]
    print('cloud says count=%s, listed=%d, quota=%s' % (listing.get('count'), len(remote),
                                                        listing.get('quota')))

    extra = [o['key'] for o in remote if o['key'] not in keep]
    print('cloud-only keys: %d' % len(extra))
    for key in sorted(extra)[:20]:
        print('  %s' % key)
    if len(extra) > 20:
        print('  … and %d more' % (len(extra) - 20))

    if not args.apply:
        print('\ndry run: pass --apply to tombstone them')
        return 0
    gone = 0
    for key in extra:
        quoted = urllib.request.quote(key, safe='')
        status, body = cloud(token, 'DELETE', '/api/v1/sync/object?key=' + quoted)
        if status in (200, 204):
            gone += 1
        else:
            print('  failed %s: %s %s' % (key, status, body[:80]))
    print('tombstoned %d key(s)' % gone)
    status, body = cloud(token, 'GET', '/api/v1/sync')
    print('cloud now: %s' % json.loads(body).get('count'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
