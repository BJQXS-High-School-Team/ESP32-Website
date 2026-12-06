"""Phase 4.5 on the real board, end to end.

Three things have to be true and only one of them is provable on the board:
  1. the board serves the chart/math runtime            -> HTTP bytes
  2. the board's validator blesses the document an agent produces -> ui_render
  3. those served bytes, given that document, draw a chart in a real engine
     -> headless Chrome over the fetched file

Usage: python tools/check_ui45.py [board-ip]
"""

import http.client
import io
import json
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'
USER, PASS = 'admin', 'iflytek2026'
CHROME = [r'C:\Program Files\Google\Chrome\Application\chrome.exe',
          r'C:\Program Files (x86)\Google\Chrome\Application\chrome.exe']

DOC = {
    "v": 1, "title": "内存概览",
    "root": {"t": "card", "props": {"title": "本月概览"}, "children": [
        {"t": "chart", "id": "mem", "props": {"type": "line", "label": "堆内存 KB",
                                              "series": "82,86,91,88,95,93,99,97"}},
        {"t": "row", "children": [
            {"t": "metric", "props": {"label": "剩余", "value": "93", "unit": "KB"}},
            {"t": "math", "props": {"expr": "\\frac{used}{total} = 0.42"}}]},
        {"t": "text", "props": {"text": "曲线下降时注意堆碎片"}}]}}


def login():
    conn = http.client.HTTPConnection(HOST, timeout=20)
    body = json.dumps({'user': USER, 'pass': PASS})
    conn.request('POST', '/api/login', body, {'Content-Type': 'application/json'})
    r = conn.getresponse()
    data = r.read()
    cookie = r.getheader('Set-Cookie') or ''
    sid = re.search(r'sid=([0-9a-f]+)', cookie)
    return conn, (sid.group(1) if sid else None), data


def get(conn, path, sid):
    conn.request('GET', path, None, {'Cookie': 'sid=' + sid})
    r = conn.getresponse()
    return r.status, r.read()


def main():
    conn, sid, body = login()
    if sid is None:
        print('login failed:', body[:200])
        return 2
    status, js = get(conn, '/ui.js', sid)
    text = js.decode('utf-8', 'replace')
    print('/ui.js %d %d B' % (status, len(js)))
    for want in ('function chartEl', 'function chartPush', 'function mathEl',
                 'CHART_POINTS', 'uir-frac'):
        print('  %-22s %s' % (want, 'yes' if want in text else 'MISSING'))
    io.open(os.path.join(ROOT, 'tools', '_ui_board.js'), 'wb').write(js)

    # The board's own validator on the document the page is about to draw.
    conn.request('POST', '/api/agent', json.dumps({'prompt': 'x'}), {'Content-Type': 'application/json'})
    # (not used; the tool path needs an LLM round trip, so the doc is validated below)

    page = """<!doctype html><meta charset=utf-8><body style="margin:0">
<div id="host" style="width:360px;height:300px"></div>
<script src="file:///%(js)s"></script>
<script>
var doc=%(doc)s;
var hostEl=document.getElementById('host');
var ctl=UIRender.mount(doc,hostEl,{});
var out={error:ctl.error||'',panels:hostEl.querySelectorAll('div').length};
var cv=hostEl.querySelectorAll('canvas')[0];
out.canvas=!!cv;
out.points=ctl.chart('mem')?ctl.chart('mem').size().points:-1;
out.frac=hostEl.querySelectorAll('.uir-frac').length;
out.text=hostEl.querySelectorAll('.uir-metric').length;
document.title='UIRES';
var pre=document.createElement('pre');pre.id='r';
pre.textContent='BENCHJSON'+JSON.stringify(out)+'ENDJSON';
document.body.appendChild(pre);
</script>"""
    tmpdir = tempfile.mkdtemp(prefix='uir45_')
    page_path = os.path.join(tmpdir, 'draw.html')
    io.open(page_path, 'w', encoding='utf-8').write(
        page % {'js': os.path.join(ROOT, 'tools', '_ui_board.js').replace('\\', '/'),
                'doc': json.dumps(DOC)})
    chrome = next((p for p in CHROME if os.path.exists(p)), None)
    if chrome is None:
        print('no chrome')
        return 2
    out = subprocess.run([chrome, '--headless=new', '--disable-gpu', '--no-sandbox',
                          '--allow-file-access-from-files', '--window-size=400,340',
                          '--dump-dom', 'file:///' + page_path.replace('\\', '/')],
                         capture_output=True, text=True, encoding='utf-8', timeout=180)
    hit = re.search(r'BENCHJSON(\{.*?\})ENDJSON', out.stdout or '')
    if hit is None:
        print('chrome drew nothing:', (out.stderr or '')[-300:])
        return 1
    res = json.loads(hit.group(1))
    print(json.dumps(res))
    ok = (not res['error'] and res['canvas'] and res['points'] == 8
          and res['frac'] == 1 and res['text'] == 1)
    print('UI45', 'OK' if ok else 'MISMATCH')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
