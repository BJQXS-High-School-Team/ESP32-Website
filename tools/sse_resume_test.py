"""Phase 3.3 bench test: SSE resume after a dropped connection.

    python tools/sse_resume_test.py [board-ip]

Proves against the real board:
  1. live delivery - an event published while a stream is open arrives;
  2. resume - a reconnect with Last-Event-ID replays exactly what was missed,
     with no duplicate and no gap;
  3. resume from the newest id - nothing is replayed;
  4. restart - a Last-Event-ID older than the ring produces `event: restart`
     first, instead of silently pretending nothing was missed.

It needs a board with an admin account (edit ADMIN/PASS below) and publishes
chat messages, so it adds rows to the chat log on whatever board it is pointed
at.

Posts go over ONE reused keep-alive connection, and a reset is retried: the
board has 16 lwIP sockets and closes a kept-alive connection itself after
200 ms idle, which parks that socket in TIME_WAIT for a minute. A browser
reuses its handful of sockets and never meets this; a test that dials fresh for
every step runs the board out and gets an RST.
"""

import http.client
import json
import socket
import sys
import threading
import time

HOST = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'
ADMIN = 'admin'
PASS = 'iflytek2026'
COOKIE = ''
POST_CONN = None


def login():
    global COOKIE
    conn = http.client.HTTPConnection(HOST, 80, timeout=10)
    conn.request('POST', '/api/login',
                 body=json.dumps({'user': ADMIN, 'pass': PASS}),
                 headers={'Content-Type': 'application/json'})
    resp = conn.getresponse()
    body = resp.read()
    for key, value in resp.getheaders():
        if key.lower() == 'set-cookie':
            COOKIE = value.split(';')[0]
    conn.close()
    return json.loads(body)


def post_conn():
    global POST_CONN
    if POST_CONN is None:
        POST_CONN = http.client.HTTPConnection(HOST, 80, timeout=10)
    return POST_CONN


def close_post_conn():
    global POST_CONN
    if POST_CONN is not None:
        POST_CONN.close()
        POST_CONN = None


def post_chat(text):
    # /api/chat takes a form body; one connection serves up to 16 requests.
    conn = post_conn()
    try:
        conn.request('POST', '/api/chat', body='name=tester&text=' + text,
                     headers={'Cookie': COOKIE,
                              'Content-Type': 'application/x-www-form-urlencoded'})
        resp = conn.getresponse()
        return json.loads(resp.read())
    except (http.client.HTTPException, OSError):
        close_post_conn()
        conn = post_conn()
        conn.request('POST', '/api/chat', body='name=tester&text=' + text,
                     headers={'Cookie': COOKIE,
                              'Content-Type': 'application/x-www-form-urlencoded'})
        resp = conn.getresponse()
        return json.loads(resp.read())


def stream(last_id=None, seconds=2.5):
    # The board has 16 lwIP sockets and closes a kept-alive connection itself
    # after 200 ms idle, which parks that socket in TIME_WAIT for a minute. A
    # test that opens a fresh connection per step therefore runs the board out
    # of sockets; a browser reuses its few sockets and never hits this. Retry
    # rather than pretend the stream is broken.
    for attempt in range(4):
        try:
            return stream_once(last_id, seconds)
        except (ConnectionResetError, ConnectionAbortedError) as exc:
            if attempt == 3:
                raise
            print('     (retry %d after %s)' % (attempt + 1, exc.__class__.__name__))
            time.sleep(4)


def stream_once(last_id=None, seconds=2.5):
    close_post_conn()
    conn = http.client.HTTPConnection(HOST, 80, timeout=seconds)
    hdrs = {'Cookie': COOKIE, 'Accept': 'text/event-stream'}
    if last_id is not None:
        hdrs['Last-Event-ID'] = str(last_id)
    conn.request('GET', '/api/events', headers=hdrs)
    resp = conn.getresponse()
    frames = []
    cur = {}
    try:
        while True:
            line = resp.readline()
            if not line:
                break
            text = line.decode('utf-8', 'replace').rstrip('\r\n')
            if text == '':
                if cur:
                    frames.append(cur)
                    cur = {}
                continue
            if text.startswith(':'):
                continue
            if ':' in text:
                key, _, value = text.partition(':')
                cur[key.strip()] = value.strip()
    except (socket.timeout, TimeoutError, OSError):
        pass
    conn.close()
    if cur:
        frames.append(cur)
    return frames


def stream_while(publish_plan, seconds=3.0):
    box = {}

    def run():
        box['frames'] = stream(None, seconds)

    t = threading.Thread(target=run)
    t.start()
    time.sleep(1.2)
    publish_plan()
    t.join()
    return box.get('frames', [])


def chat_ids(frames):
    return [int(f['id']) for f in frames if f.get('event') == 'chat']


fails = []


def check(cond, what, extra=''):
    if cond:
        print('ok   %s %s' % (what, extra))
    else:
        print('FAIL %s %s' % (what, extra))
        fails.append(what)


print('login', login())

# --- 1. live delivery ----------------------------------------------------
frames = stream_while(lambda: post_chat('live-1'), 3.0)
ids = chat_ids(frames)
print('live frames:', frames)
check(len(ids) == 1, 'event published while connected arrives', ids)
base = ids[0] if ids else 0

# --- 2. resume after a gap ----------------------------------------------
post_chat('away-1')
post_chat('away-2')
frames = stream(base, 3.0)
ids = chat_ids(frames)
print('resumed frames:', frames)
check(ids == [base + 1, base + 2], 'resume replays exactly what was missed', ids)

# --- 3. resume from the newest id must not replay anything --------------
post_chat('newer-1')
frames = stream(base + 2, 3.0)
ids = chat_ids(frames)
check(ids == [base + 3], 'resume from the newest id gives only the new one', ids)

# --- 4. restart marker once the ring has moved past the given id --------
for i in range(30):
    post_chat('flood-%d' % i)
frames = stream(base, 3.0)
events = [f.get('event') for f in frames]
print('overflow frames:', len(frames), events[:3])
check('restart' in events, 'restart marker on a stale Last-Event-ID', events[:3])
check(events[:1] == ['restart'], 'restart comes first', events[:2])

print()
print('SSE RESUME OK' if not fails else 'SSE RESUME FAILURES: %s' % fails)
sys.exit(0 if not fails else 1)
