# -*- coding: utf-8 -*-
"""冲突解决的真机检查：/api/cloud/conflicts 与 /api/cloud/resolve。

造一条真冲突（同一个应用数据键两边各改一次），然后：
  1. 冲突清单列出它；
  2. pick=local 把板子这一份推上去，云端字节变成板子的那一份；
  3. 再造一条，pick=remote 把云端那一份拿下来，板子读到的值变成云端那一份；
  4. 解完之后这条不再是冲突，清单里也没了；
  5. 错误路径：不存在的键、非法的 pick、少 key。

跑法：python tools\\conflict_resolve_check.py [--board 192.168.1.53]
"""

import argparse
import http.cookiejar
import json
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

BOARD = '192.168.1.53'
CLOUD = 'https://esp32.zuoqirun.top'
TOKEN = 'f2bc95d122c3febae652d31b58fe6b6caf3b9bbfe4d0f261'
PROBLEMS = []


def note(ok, what, detail=''):
    print(('  ok   ' if ok else '  FAIL ') + what + (('  ' + str(detail)) if detail else ''))
    if not ok:
        PROBLEMS.append(what + ((' ' + str(detail)) if detail else ''))


class Board(object):
    def __init__(self, host, user, password):
        self.base = 'http://' + host
        self.jar = http.cookiejar.CookieJar()
        self.opener = urllib.request.build_opener(
            urllib.request.HTTPCookieProcessor(self.jar))
        self.call('POST', '/api/login', {'user': user, 'pass': password})

    def call(self, method, path, body=None, timeout=300):
        data = None if body is None else json.dumps(body).encode('utf-8')
        req = urllib.request.Request(self.base + path, data=data, method=method)
        if data is not None:
            req.add_header('Content-Type', 'application/json')
        try:
            with self.opener.open(req, timeout=timeout) as resp:
                return resp.status, resp.read()
        except urllib.error.HTTPError as exc:
            return exc.code, exc.read()

    def json(self, method, path, body=None, timeout=300):
        status, raw = self.call(method, path, body, timeout)
        try:
            return status, json.loads(raw.decode('utf-8'))
        except Exception:
            return status, {'raw': raw.decode('utf-8', 'replace')[:200]}

    def sync(self, timeout=300):
        """排一轮同步，然后等它跑完。

        `POST /api/cloud/sync` 现在只排队（202）——一轮要 40–70 秒，而这个请求要
        跨着它活着，中间那道 C5 转发器对"收到请求、还没写回一个字节"的连接只等
        40 秒，客户端会先拿到 RemoteDisconnected。结果在 `GET /api/cloud` 的
        `last` 里，这里把它折成老形状 `(200, {"ok":…, "pushed":…})`，下面的断言
        一个字都不用改。
        """
        status, body = self.json('POST', '/api/cloud/sync', {}, timeout=60)
        if status not in (202, 409):
            return status, body
        deadline = time.time() + timeout
        while time.time() < deadline:
            time.sleep(3)
            st, doc = self.json('GET', '/api/cloud', timeout=30)
            if st != 200 or doc.get('running') or doc.get('queued'):
                continue
            last = doc.get('last') or {}
            return 200, {'ok': bool(last.get('ok')), 'pushed': last.get('pushed', 0),
                         'pulled': last.get('pulled', 0), 'deleted': last.get('deleted', 0),
                         'conflicts': last.get('conflicts', 0), 'why': last.get('why', ''),
                         'at': last.get('at', 0)}
        return 504, {'ok': False, 'why': '同步 %d 秒还没结束' % timeout}

    def conflicts(self):
        return self.json('GET', '/api/cloud/conflicts')

    def resolve(self, key, pick):
        return self.json('POST', '/api/cloud/resolve', {'key': key, 'pick': pick})


def cloud_call(method, path, body=None, timeout=90):
    data = None
    if body is not None:
        data = body if isinstance(body, bytes) else json.dumps(body).encode('utf-8')
    req = urllib.request.Request(CLOUD + path, data=data, method=method)
    req.add_header('X-Device-Token', TOKEN)
    if data is not None:
        req.add_header('Content-Type', 'application/octet-stream')
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, resp.read()
    except urllib.error.HTTPError as exc:
        return exc.code, exc.read()


def cloud_objects():
    status, raw = cloud_call('GET', '/api/v1/sync')
    if status != 200:
        return []
    return json.loads(raw.decode('utf-8')).get('objects', [])


def cloud_meta(key):
    for item in cloud_objects():
        if item.get('key') == key:
            return item
    return None


def cloud_get(key):
    return cloud_call('GET', '/api/v1/sync/object?key=' + urllib.parse.quote(key, safe=''))


def cloud_put(key, data, base):
    return cloud_call('PUT', '/api/v1/sync/object?key=%s&base=%d&mtime=%d' %
                      (urllib.parse.quote(key, safe=''), base, int(time.time())), data)


def wait_for_key(project, tries=6):
    """应用数据对象名是 wad<project>-<8hex>，推上去之后才会出现在清单里。"""
    prefix = 'wad%s-' % project
    for _ in range(tries):
        for item in cloud_objects():
            if item.get('key', '').startswith(prefix) and not item.get('deleted'):
                return item['key']
        time.sleep(2)
    return None


def main():
    global CLOUD
    ap = argparse.ArgumentParser()
    ap.add_argument('--board', default=BOARD)
    ap.add_argument('--cloud', default=CLOUD)
    ap.add_argument('--user', default='admin')
    ap.add_argument('--pass', dest='password', default='iflytek2026')
    args = ap.parse_args()
    CLOUD = args.cloud

    board = Board(args.board, args.user, args.password)
    print('login ok')

    project = 'cr%d' % (int(time.time()) % 100000)
    status, body = board.json('POST', '/api/workspace',
                              {'name': project, 'title': 'conflict resolve probe'})
    note(status == 200, 'workspace created', body.get('message') or status)

    # 应用令牌只注入到被服务的页面里。
    board.json('PUT', '/api/workspace/file',
               {'project': project, 'path': 'tok.html', 'text': '<p>__APP_TOKEN__</p>'})
    status, page = board.call('GET', '/a/%s/tok.html?draft=1' % project)
    found = re.findall(r'<p>([0-9a-f]{16})</p>', page.decode('utf-8', 'replace'))
    token = found[0] if found else None
    note(token is not None, 'app token learned', token or page[:60])
    if token is None:
        board.json('DELETE', '/api/workspace?name=%s' % urllib.parse.quote(project))
        return 1
    app = 'app=%s&token=%s' % (project, token)

    def local_put(value):
        return board.json('PUT', '/api/appdata?%s&key=conflict' % app, {'value': value})

    def local_get():
        _, reply = board.json('GET', '/api/appdata?%s&key=conflict' % app)
        return reply.get('value')

    # 板子存的是**对象**，不是裸值：应用数据对象的正文是 "v1\n<键>\n<值>"（一行版本、
    # 一行键、剩下的都是值）。云端那一侧要改也得按同一个形状改，否则比出来的差异是
    # "包装 vs 裸值"，那是脚本自己造出来的假失败。前缀从云端基线里学一次。
    wrap_prefix = [b'v1\nconflict\n']

    def wrap(value):
        return wrap_prefix[0] + value.encode('utf-8')

    # --- 铺一条基线：本地写了，同步上去，拿到云端的键与版本 ----------------------
    status, reply = local_put('base-value')
    note(status == 200, 'app data written locally', reply.get('message') or status)
    status, stats = board.sync()
    note(status == 200 and stats.get('ok'), 'first sync', stats.get('why') or stats)
    key = wait_for_key(project)
    note(key is not None, 'the app data object reached the cloud', key)
    if key is None:
        board.json('DELETE', '/api/workspace?name=%s' % urllib.parse.quote(project))
        return 1
    _, baseline = cloud_get(key)
    if baseline.endswith(b'base-value') and baseline.count(b'\n') >= 2:
        wrap_prefix[0] = baseline[:-len(b'base-value')]
    note(True, 'object wrapper learned', wrap_prefix[0])

    # --- 冲突 1：两边各改一次 → pick=local --------------------------------------
    before = cloud_meta(key)
    local_put('local-two')
    status, raw = cloud_put(key, wrap('cloud-two'), before.get('version'))
    note(status == 200, 'cloud-side edit accepted', raw.decode('utf-8', 'replace')[:80])
    status, stats = board.sync()
    note(status == 200 and stats.get('conflicts', 0) >= 1, 'a conflict was reported',
         stats.get('conflicts'))

    status, listing = board.conflicts()
    note(status == 200 and listing.get('ok'), '/api/cloud/conflicts answers', status)
    keys = [it.get('key') for it in listing.get('items', [])]
    note(listing.get('waiting', 0) >= 1, 'it says something is waiting', listing.get('waiting'))
    note(key in keys, 'the conflicting key is the one listed', keys)
    entry = next((it for it in listing.get('items', []) if it.get('key') == key), {})
    note(entry.get('bytes') == len(wrap('local-two')), 'it reports the object size', entry.get('bytes'))

    status, reply = board.resolve(key, 'local')
    note(status == 200 and reply.get('ok'), 'resolve pick=local', reply.get('why') or reply)
    status, raw = cloud_get(key)
    note(raw == wrap('local-two'), 'the cloud now holds the local bytes', raw[:24])
    status, listing = board.conflicts()
    note(key not in [it.get('key') for it in listing.get('items', [])],
         'that key is no longer listed as a conflict', listing.get('waiting'))

    # --- 冲突 2：再来一次 → pick=remote ---------------------------------------
    before = cloud_meta(key)
    local_put('local-three')
    status, raw = cloud_put(key, wrap('cloud-three'), before.get('version'))
    note(status == 200, 'second cloud-side edit accepted', raw.decode('utf-8', 'replace')[:80])
    status, stats = board.sync()
    note(status == 200 and stats.get('conflicts', 0) >= 1, 'the conflict came back',
         stats.get('conflicts'))
    status, listing = board.conflicts()
    note(key in [it.get('key') for it in listing.get('items', [])],
         'it is listed again', listing.get('waiting'))

    status, reply = board.resolve(key, 'remote')
    note(status == 200 and reply.get('ok'), 'resolve pick=remote', reply.get('why') or reply)
    note(local_get() == 'cloud-three', 'the board now holds the cloud bytes', local_get())
    status, listing = board.conflicts()
    note(key not in [it.get('key') for it in listing.get('items', [])],
         'and it is settled', listing.get('waiting'))

    # --- 错误路径 ---------------------------------------------------------------
    status, reply = board.resolve('wadnobody-00000000', 'local')
    note(status == 502 and not reply.get('ok'), 'an unknown key is refused', status)
    note('没有这一条' in (reply.get('why') or '') or '不是冲突' in (reply.get('why') or ''),
         'and it says why', reply.get('why'))

    status, reply = board.resolve(key, 'sideways')
    note(status == 400, 'an unknown pick is refused', status)

    status, reply = board.json('POST', '/api/cloud/resolve', {'pick': 'local'})
    note(status == 400, 'a missing key is refused', status)

    status, reply = board.json('GET', '/api/cloud/resolve')
    note(status == 405, 'GET on resolve is refused', status)

    board.json('DELETE', '/api/workspace?name=%s' % urllib.parse.quote(project))

    if PROBLEMS:
        print('PROBLEMS:')
        for item in PROBLEMS:
            print('  - ' + item)
        return 1
    print('CONFLICT RESOLVE OK (listed, both directions, settled, refusals behave)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
