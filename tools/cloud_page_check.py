# -*- coding: utf-8 -*-
"""`/cloud` 页上的定时同步卡片：页面里真的有那几件东西，JS 也是它自己写的那些。

不模拟浏览器（那是 tools/backup_page_test.js 的路子），这里只确认：
页面里出现了控件、JS 引用的 id 都能在页面里找到、`/api/cloud` 会给出 auto 字段。
"""
import http.cookiejar
import json
import re
import sys
import urllib.error
import urllib.request

BASE = 'http://192.168.1.53'
CHECKS = []


def note(ok, label, detail=''):
    CHECKS.append((bool(ok), label, detail))
    print('  %s %s %s' % ('ok  ' if ok else 'FAIL', label, '' if ok else detail))


def call(opener, method, path, body=None, timeout=90):
    data = None if body is None else json.dumps(body).encode('utf-8')
    req = urllib.request.Request(BASE + path, data=data, method=method,
                                 headers={'Content-Type': 'application/json'})
    try:
        with opener.open(req, timeout=timeout) as r:
            return r.status, r.read().decode('utf-8', 'replace')
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode('utf-8', 'replace')


def main():
    jar = http.cookiejar.CookieJar()
    opener = urllib.request.build_opener(urllib.request.HTTPCookieProcessor(jar))
    status, _ = call(opener, 'POST', '/api/login', {'user': 'admin', 'pass': 'iflytek2026'})
    note(status == 200, 'login', status)

    status, page = call(opener, 'GET', '/cloud')
    note(status == 200, 'the page answers', status)
    for ident in ('atMinutes', 'atSave', 'atOff', 'atMsg', 'atCount'):
        note('id=%s' % ident in page, 'the page has #%s' % ident)
    note('每 ' in page and '分钟' in page, 'the label says what the number means')
    note('/api/cloud/auto' in page, 'the card posts to /api/cloud/auto')
    note("fetch('/api/cloud')" in page, 'the card reads its state back from /api/cloud')

    # JS 里用到的 id 必须真的在页面里，否则点上去什么也不会发生。
    ids = set(re.findall(r"getElementById\('([A-Za-z0-9_]+)'\)", page))
    missing = sorted(i for i in ids if ('id=%s' % i) not in page)
    note(not missing, 'every id the script touches exists', missing)

    status, body = call(opener, 'GET', '/api/cloud')
    d = json.loads(body or '{}')
    note(status == 200 and d.get('ok'), 'the status route answers', status)
    note('auto' in d and 'minutes' in d.get('auto', {}) and 'nextIn' in d.get('auto', {}),
         '/api/cloud reports auto.minutes and auto.nextIn', d.get('auto'))

    status, body = call(opener, 'POST', '/api/cloud/auto', {'minutes': 7})
    reply = json.loads(body or '{}')
    note(status == 200 and reply.get('minutes') == 7, 'seven minutes is accepted', reply)
    status, body = call(opener, 'POST', '/api/cloud/auto', {'minutes': 0})
    note(status == 200 and json.loads(body or '{}').get('minutes') == 0, 'and turned off again')

    bad = [c for c in CHECKS if not c[0]]
    print()
    if bad:
        print('PROBLEMS:')
        for _, label, detail in bad:
            print('  - %s %s' % (label, detail))
        return 1
    print('CLOUD PAGE OK (%d checks)' % len(CHECKS))
    return 0


if __name__ == '__main__':
    sys.exit(main())
