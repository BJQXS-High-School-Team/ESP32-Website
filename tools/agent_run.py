"""Drive one agent run on the board and print the frames it streams.

    python tools/agent_run.py "用一句话写一个网页并发布到板上，名字叫 demo-skill"
    python tools/agent_run.py --tools "" "只回答一个字：好"

Why this exists: /api/agent answers with an SSE stream that `curl` will happily
print but which is unreadable when a tool call spans several frames, and the
board reboots its session away whenever the serial port is opened, so a
hand-run login goes stale mid-test. This logs in first, then streams, then
prints one line per frame with the payload shortened.

The password is the bench device's, not a secret: this tool only talks to a
board on the local network.
"""
import argparse
import http.client
import json
import sys
import time

HOST = '192.168.1.53'
USER = 'admin'
PASS = 'iflytek2026'


def login(conn):
    body = json.dumps({'user': USER, 'pass': PASS})
    conn.request('POST', '/api/login', body, {'Content-Type': 'application/json'})
    resp = conn.getresponse()
    raw = resp.read().decode('utf-8', 'replace')
    cookie = resp.getheader('Set-Cookie') or ''
    sid = cookie.split(';')[0]
    if not sid:
        print('login failed:', raw)
        sys.exit(1)
    return sid


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('prompt')
    ap.add_argument('--host', default=HOST)
    ap.add_argument('--tools', default='', help='comma separated tool subset, empty = all')
    ap.add_argument('--timeout', type=float, default=180.0)
    args = ap.parse_args()

    prompt = args.prompt
    # A prompt full of quotes and braces cannot survive a Windows shell: the
    # console rewrites them before the process ever sees them. '@file' reads the
    # text from a UTF-8 file instead, which is also how a real Chinese prompt
    # avoids the code page entirely.
    if prompt.startswith('@'):
        with open(prompt[1:], encoding='utf-8') as f:
            prompt = f.read()
        prompt = prompt.lstrip('\ufeff').strip()
    print('prompt %d chars' % len(prompt))

    conn = http.client.HTTPConnection(args.host, 80, timeout=args.timeout)
    sid = login(conn)
    # The board answers /api/login with Connection: close, so reusing that socket
    # for the stream is a reset waiting to happen (2026-12-09: WinError 10054 on
    # the very first getresponse()). Log in, drop the socket, open a fresh one.
    conn.close()
    conn = http.client.HTTPConnection(args.host, 80, timeout=args.timeout)
    payload = {'prompt': prompt, 'provider': 'commandcode'}
    if args.tools:
        payload['tools'] = args.tools
    conn.request('POST', '/api/agent', json.dumps(payload),
                 {'Content-Type': 'application/json', 'Cookie': sid})
    resp = conn.getresponse()
    print('status', resp.status)

    started = time.time()
    buf = b''
    while True:
        chunk = resp.read1(2048)
        if not chunk:
            break
        buf += chunk
        if time.time() - started > args.timeout:
            print('timeout after %.0fs' % args.timeout)
            break
        while b'\n\n' in buf:
            frame, buf = buf.split(b'\n\n', 1)
            text = frame.decode('utf-8', 'replace').strip()
            if not text.startswith('data:'):
                continue
            try:
                evt = json.loads(text[5:].strip())
            except ValueError:
                print(text)
                continue
            kind = evt.get('t', '?')
            data = evt.get('d', '')
            if kind in ('text', 'think'):
                sys.stdout.write(data)
                sys.stdout.flush()
            elif kind == 'end':
                print('\n[end]')
            else:
                # 工具结果按设计能到 700 B，300 字符会把结论截掉，只留下参数。
                print('\n[%s] %s' % (kind, data[:1200]))
    print('elapsed %.1fs' % (time.time() - started))
    conn.close()


if __name__ == '__main__':
    main()
