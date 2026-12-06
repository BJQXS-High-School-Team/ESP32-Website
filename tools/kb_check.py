"""知识库的板子验收：写入、列表、检索（带引用）、删除。

用法：python tools/kb_check.py [ip]
"""
import http.client
import urllib.parse
import json
import sys

HOST = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'
ADMIN = 'admin'
PASS = 'iflytek2026'

CONN = None


def connect():
    global CONN
    if CONN is None:
        CONN = http.client.HTTPConnection(HOST, 80, timeout=30)
    return CONN


def request(method, path, body=None, cookie=None):
    for attempt in range(3):
        try:
            c = connect()
            headers = {'Content-Type': 'application/json'}
            if cookie:
                headers['Cookie'] = cookie
            payload = json.dumps(body, ensure_ascii=False).encode('utf-8') if body is not None else None
            c.request(method, path, body=payload, headers=headers)
            r = c.getresponse()
            data = r.read()
            return r.status, data, r.getheader('Set-Cookie')
        except (http.client.HTTPException, OSError):
            globals()['CONN'] = None
            if attempt == 2:
                raise
    return 0, b'', None


def login():
    status, data, cookie = request('POST', '/api/login', {'user': ADMIN, 'pass': PASS})
    sid = cookie.split(';')[0] if cookie else ''
    print('login', status, data[:80].decode('utf-8', 'replace'), '| cookie', sid[:20])
    return sid


def show(label, status, data, limit=400):
    text = data.decode('utf-8', 'replace')
    print('%-22s %s %s' % (label, status, text[:limit]))


def main():
    sid = login()
    doc1 = {
        'id': 'manual001',
        'title': '设备手册（内存部分）',
        'type': 'md',
        'text': (
            '第三章节：内存。板子只有 320 KB 的内部 SRAM，其中大约 90 KB 留给堆。'
            '如果可用堆低于 40 KB，先看抓包日志里有没有泄漏的 TCP 连接。'
            '内存不足最常见的三个原因是：没有关闭的 keep-alive 连接、太大的页面正文、'
            '以及 Agent 每一轮都把上一步的工具结果整段重发。'
            'PSRAM 有 8 MB，用来放页面、日志和会话正文，但那不等于堆。\n'
        ),
    }
    status, data, _ = request('PUT', '/api/kb', doc1, sid)
    show('put manual001', status, data)

    doc2 = {
        'title': '周报：C5 联调',
        'type': 'text',
        'text': (
            '这周主要在调 C5 的 SDIO 链路。S3 侧的 sdmmc_card_init 一直返回 3，'
            '而 C5 侧报 slave up 4-bit。结论是 12 根线还没接。'
            '另外发现 band mode AUTO 在 esp_wifi_start 之前设置会报 ESP_ERR_WIFI_NOT_STARTED。\n'
        ),
    }
    status, data, _ = request('PUT', '/api/kb', doc2, sid)
    show('put weekly', status, data)
    weekly_id = json.loads(data.decode('utf-8'))['id'] if status == 200 else ''

    status, data, _ = request('GET', '/api/kb', None, sid)
    show('list', status, data, 600)

    for query in ('内存不足 堆', 'SDIO 12 根线', '一个根本不存在的词'):
        status, data, _ = request('GET', '/api/kb?q=' + urllib.parse.quote(query, safe=''), None, sid)
        text = data.decode('utf-8', 'replace')
        print('search %-18s %s %s' % (query, status, text[:520]))

    status, data, _ = request('DELETE', '/api/kb?id=' + weekly_id, None, sid)
    show('delete weekly', status, data)
    status, data, _ = request('GET', '/api/kb?q=' + urllib.parse.quote('SDIO', safe=''), None, sid)
    show('search after delete', status, data, 200)
    status, data, _ = request('DELETE', '/api/kb?id=manual001', None, sid)
    show('delete manual001', status, data)


if __name__ == '__main__':
    main()
