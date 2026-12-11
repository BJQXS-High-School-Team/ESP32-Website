"""Phase 6.8 的行为验证：推、拉、冲突、墓碑、备份——只根据"能观察到的东西"下结论。

python tools/cloudsync_check.py [--board 192.168.1.53] [--cloud https://esp32.zuoqirun.top]

只判断 HTTP 200 骗过我一次：第一次同步真的推了 29 个对象，但响应丢了、重试
拿到的是收敛后的第二次结果（pushed:0）。

三条来自踩坑的规矩，写在这里免得下次重犯：

1. 工作区正文是**内容寻址**的（对象名 `wsb<哈希前 8 位>`），所以"云端改了一个
   正文对象"不会改变本地文件内容——项目清单指向的哈希没变。正确的观察是
   "板子手里那一条的记录（哈希/大小/版本）变成了云端那一份"。
2. 不要去解析 `/api/sync/export` 的正文段来读某一条的字节：正文是原始文本，
   任何一条都可能包含分隔符，而记录是按哈希排的。用记录里的 `lh` 与我自己算的
   折叠哈希比对，精确且不依赖排版。
3. 应用数据的读写都要带 `token`（`GET` 也一样），否则拿到的是 403 而不是值。
"""
import argparse
import hashlib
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


def fold_sha256(data):
    """与 src/SyncStore.cpp hashOf() 同一个折叠：sha256 的 32 个字节走一遍 FNV-1a。"""
    digest = hashlib.sha256(data).digest()
    h = 2166136261
    for byte in digest:
        h ^= byte
        h = (h * 16777619) & 0xFFFFFFFF
    return h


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

    def record(self, key):
        """同步表里这一条：`R|键|本地哈希|远端哈希|共同祖先|本地时间|远端时间|字节|墓碑|版本`。"""
        status, raw = self.call('GET', '/api/sync/export')
        if status != 200:
            return None
        header = raw.split(b'#BODIES\n')[0].decode('utf-8', 'replace')
        for line in header.split('\n'):
            if line.startswith('R|') and line.split('|')[1] == key:
                fields = line.split('|')
                return {'key': key, 'local': int(fields[2]), 'remote': int(fields[3]),
                        'base': int(fields[4]), 'bytes': int(fields[7]),
                        'deleted': fields[8] != '00', 'version': int(fields[9])}
        return None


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


def find_key_with(text):
    """云上没有可预测的键名，所以按内容找。"""
    want = text.encode('utf-8')
    for item in cloud_objects():
        if item.get('deleted'):
            continue
        status, raw = cloud_get(item['key'])
        if status == 200 and raw == want:
            return item['key']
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

    status, info = board.json('GET', '/api/cloud')
    note(status == 200 and info.get('configured'), '/api/cloud says a token is configured', status)
    try:
        code = urllib.request.urlopen('http://' + args.board + '/api/cloud', timeout=30).status
    except urllib.error.HTTPError as exc:
        code = exc.code
    note(code == 401, 'anonymous /api/cloud is refused', code)

    project = 'cs%d' % (int(time.time()) % 100000)
    status, body = board.json('POST', '/api/workspace',
                              {'name': project, 'title': 'cloud sync probe'})
    note(status == 200, 'workspace created', body.get('message') or status)
    rel = 'note.txt'
    text1 = 'v1 from the board %s\n' % project
    text2 = 'v2 from the board %s\n' % project

    # --- 1. 本地新建 → 推上去 ----------------------------------------------------
    status, body = board.json('PUT', '/api/workspace/file',
                              {'project': project, 'path': rel, 'text': text1})
    note(status == 200, 'file written', body.get('message') or status)
    status, stats = board.sync()
    note(status == 200 and stats.get('ok'), 'sync after a new file', stats.get('why') or stats)
    note(stats.get('pushed', 0) >= 1, 'something was pushed', stats.get('pushed'))
    key1 = find_key_with(text1)
    note(key1 is not None, 'the cloud holds that exact text', key1)
    if key1 is None:
        return 1

    # --- 2. 本地改 → 云端多一个正文对象，旧的那个不动 ----------------------------
    status, _ = board.json('PUT', '/api/workspace/file',
                           {'project': project, 'path': rel, 'text': text2})
    note(status == 200, 'file changed')
    status, stats = board.sync()
    note(status == 200 and stats.get('pushed', 0) >= 1, 'the change went up', stats.get('pushed'))
    key2 = find_key_with(text2)
    note(key2 is not None and key2 != key1,
         'the new body is a second object, the old one is untouched', '%s -> %s' % (key1, key2))
    old = cloud_meta(key1)
    # 旧正文在本地被工作区回收了（正文对象按内容寻址，改文件就不再指向它），
    # 于是同步把它当"本地删了"报上去，云端留墓碑——这正是设计要的：
    # 删除是一等公民，否则下一次同步会"好心"把删掉的数据恢复回来。
    note(old is not None and bool(old.get('deleted')),
         'the old body became a tombstone on the cloud (it was dropped locally)', old)

    # --- 3. 云端改一条弃用的正文对象 → 墓碑要让位给更新的远端修改 --------------
    # 这一条同时验证墓碑规则：本地已删（墓碑）、云端给了更新的版本，结果必须是
    # PULL（把远端那一份拿回来），而不是 DELETE_REMOTE（删掉别人的新改动）。
    text3 = 'v3 written in the cloud %s\n' % project
    before = cloud_meta(key1)
    status, raw = cloud_put(key1, text3.encode('utf-8'), before.get('version'))
    note(status == 200, 'cloud-side edit accepted', raw.decode('utf-8', 'replace')[:90])
    status, stats = board.sync()
    note(status == 200 and stats.get('pulled', 0) >= 1, 'the board pulled it', stats.get('pulled'))
    rec = board.record(key1) or {}
    note(rec.get('local') == fold_sha256(text3.encode('utf-8')),
         'the board holds exactly those bytes now',
         '%s vs %s' % (rec.get('local'), fold_sha256(text3.encode('utf-8'))))
    note(rec.get('bytes') == len(text3.encode('utf-8')), 'and knows their length', rec.get('bytes'))

    # --- 4. 应用数据：两边都改同一个键 → 冲突，谁都不覆盖 ------------------------
    # 令牌只注入到**被服务**的页面里（/api/workspace/file 回的是文件原样）。
    board.json('PUT', '/api/workspace/file',
               {'project': project, 'path': 'tok.html', 'text': '<p>__APP_TOKEN__</p>'})
    status, page = board.call('GET', '/a/%s/tok.html?draft=1' % project)
    found = re.findall(r'<p>([0-9a-f]{16})</p>', page.decode('utf-8', 'replace'))
    token = found[0] if found else None
    note(token is not None, 'the served page carries the app token', token or page[:60])
    if token is None:
        note(False, 'could not learn the app token (needed for the conflict test)')
    else:
        app = 'app=%s&token=%s' % (project, token)
        status, reply = board.json('PUT', '/api/appdata?%s&key=conflict' % app, {'value': 'local-one'})
        note(status == 200, 'app data written locally', reply.get('message') or status)
        board.sync()
        data_key = None
        for item in cloud_objects():
            if item.get('key', '').startswith('wad%s-' % project):
                data_key = item['key']
        note(data_key is not None, 'the app data object reached the cloud', data_key)
        if data_key:
            before = cloud_meta(data_key)
            status, reply = board.json('PUT', '/api/appdata?%s&key=conflict' % app,
                                       {'value': 'local-two'})
            note(status == 200, 'local change before the conflict', reply.get('message') or status)
            status, raw = cloud_put(data_key, b'cloud-two', before.get('version'))
            note(status == 200, 'cloud change before the conflict',
                 raw.decode('utf-8', 'replace')[:80])
            status, stats = board.sync()
            note(status == 200 and stats.get('conflicts', 0) >= 1,
                 'a conflict was reported', stats.get('conflicts'))
            status, raw = cloud_get(data_key)
            note(raw == b'cloud-two', 'the cloud copy was not overwritten', raw[:20])
            status, reply = board.json('GET', '/api/appdata?%s&key=conflict' % app)
            note(reply.get('value') == 'local-two', 'the local copy was not overwritten either',
                 reply.get('value'))

    # --- 5. 本地删文件 → 云端出现墓碑 --------------------------------------------
    text4 = 'v4 to be deleted %s\n' % project
    board.json('PUT', '/api/workspace/file', {'project': project, 'path': rel, 'text': text4})
    board.sync()
    key4 = find_key_with(text4)
    note(key4 is not None, 'the to-be-deleted text reached the cloud', key4)
    status, reply = board.json('DELETE', '/api/workspace/file?name=%s&path=%s' %
                               (urllib.parse.quote(project), urllib.parse.quote(rel)))
    note(status == 200, 'file deleted locally', reply.get('message') or status)
    status, stats = board.sync()
    note(status == 200, 'sync after the delete', stats.get('why') or stats)
    if key4:
        meta = cloud_meta(key4)
        note(meta is not None and bool(meta.get('deleted')),
             'the cloud object is a tombstone now', meta)
        status, raw = cloud_get(key4)
        note(status == 200 and len(raw) == 0, 'a tombstone GET is 200 with no bytes',
             '%d %d' % (status, len(raw)))

    # --- 6. 备份推到云端 --------------------------------------------------------
    status, backup = board.json('POST', '/api/cloud/backup', {})
    note(status == 200 and backup.get('ok'), 'backup pushed', backup.get('why') or backup)
    note(backup.get('backupId', 0) > 0, 'the cloud returned a backup id', backup.get('backupId'))
    if backup.get('backupId'):
        status, raw = cloud_call('GET', '/api/v1/backups/%d' % backup['backupId'])
        note(status == 200 and raw.startswith(b'iflytek-backup/1'),
             'the stored backup is the board package, byte for byte', raw[:18])

    board.json('DELETE', '/api/workspace?name=%s' % urllib.parse.quote(project))

    if PROBLEMS:
        print('PROBLEMS:')
        for item in PROBLEMS:
            print('  - ' + item)
        return 1
    print('CLOUDSYNC OK (push, pull, conflict, tombstone, backup all behaved)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
