# -*- coding: utf-8 -*-
"""3.4 待确认操作 — 请求真的停下来了，人说的话真的回到了它那里。

四个问题：
  1. 破坏性工具（`workspace_remove`）真的会停下来问，而**答案能送到它那里**
     （先拒绝：项目必须还在）；
  2. 卡片摆着不动的那段时间里流不能死 —— 一个人读卡片是 6 秒以上的静默，而中继
     曾经把"已经回答过又没声音"的连接当死连接回收。所以这里先等 9 秒再回答，
     答案仍然必须被收下（409 就说明那一轮已经没了）；
  3. 同一个问题的第二个答案回 409，而不是默默改掉第一次的答案；
  4. "允许"之后真的执行了（项目没了）。

模型不一定只问一次：它会先拿一个空参数问一次、被拒之后再带正确参数问一次。所以
"答题"必须是循环 —— 一轮里出现的每个问题都按同一个意见回答，而不是假设只有一次。

流在**线程**里读：这一轮会把连接占住直到模型说完，而 approve 从主线程发出去 ——
这正是整个功能存在的意义（run 在自己的任务里）。

`http.client` 不存 cookie，所以这个文件自己存：每个请求都带上 /api/login 给的 sid。
"""
import http.client
import json
import os
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import board_door

PROJECT = 'askchk'
HOST = None
COOKIE = ''

# The C5 relay reaps a connection that has already started answering and then
# goes quiet; the answered-side patience is kAnswerIdleMs (25 s) now, and it was
# 6 s when this check was written. Nine seconds is longer than the rule that broke
# it, so the wait below still proves the answer survives a quiet minute's start.
QUIET_WAIT_S = 9


def call(method, path, body=None, timeout=180):
    conn = http.client.HTTPConnection(HOST, timeout=timeout)
    headers = {'Content-Type': 'application/json'}
    if COOKIE:
        headers['Cookie'] = COOKIE
    payload = None if body is None else json.dumps(body)
    conn.request(method, path, body=payload, headers=headers)
    resp = conn.getresponse()
    data = resp.read()
    status = resp.status
    conn.close()
    return status, data


def login():
    """Take a cookie from /api/login — ESP32_HOST only names the door to log into."""
    global COOKIE
    host = HOST or board_door.door(180, 2.0)
    if not host:
        raise SystemExit('no door answers')
    # ESP32_HOST is written with a scheme everywhere else; http.client wants the
    # bare host, the same thing board_door hands back.
    for prefix in ('http://', 'https://'):
        if host.startswith(prefix):
            host = host[len(prefix):]
    host = host.rstrip('/')
    conn = http.client.HTTPConnection(host, timeout=30)
    payload = json.dumps({'user': 'admin', 'pass': 'iflytek2026'})
    conn.request('POST', '/api/login', body=payload,
                 headers={'Content-Type': 'application/json'})
    resp = conn.getresponse()
    resp.read()
    for name, value in resp.getheaders():
        if name.lower() == 'set-cookie':
            COOKIE = value.split(';')[0]
    conn.close()
    return host


def stream(prompt, session, frames, error):
    """POST /api/agent，把 `data: {...}` 一帧一帧收下来。"""
    try:
        conn = http.client.HTTPConnection(HOST, timeout=300)
        conn.request('POST', '/api/agent',
                     body=json.dumps({'prompt': prompt, 'session': session, 'history': []}),
                     headers={'Content-Type': 'application/json', 'Cookie': COOKIE})
        resp = conn.getresponse()
        if resp.status != 200:
            error.append('HTTP %d %s' % (resp.status, resp.read(200)))
            conn.close()
            return
        buf = b''
        while True:
            chunk = resp.read(1)
            if not chunk:
                break
            buf += chunk
            while b'\n\n' in buf:
                line, buf = buf.split(b'\n\n', 1)
                text = line.decode('utf-8', 'replace').strip()
                if not text.startswith('data:'):
                    continue
                try:
                    ev = json.loads(text[5:].strip())
                except ValueError:
                    continue
                frames.append(ev)
        conn.close()
    except Exception as exc:  # noqa: BLE001 - 就是为了看见它
        error.append(repr(exc))


def types(frames):
    return [f.get('t') for f in frames]


def wait_for(frames, want, seconds):
    until = time.time() + seconds
    while time.time() < until:
        for f in frames:
            if f.get('t') == want:
                return f
        time.sleep(0.2)
    return None


def text_of(frames, kind):
    return ''.join(f.get('d', '') for f in frames if f.get('t') == kind)


def drive(frames, error, session, allow, seconds=240, limit=4, answered=0):
    """一轮里出现的每个问题都按同一个意见回答；返回这次新答的次数。

    模型会先拿空参数问一次、被拒之后再问一次，所以"等一个 ask 就回答"不够。
    `answered` 是本函数之外已经回答过的个数，不然每轮都会多发一次 approve。
    """
    answers = []
    base = answered
    until = time.time() + seconds
    while time.time() < until:
        asks = sum(1 for f in frames if f.get('t') == 'ask') - base
        while len(answers) < asks and len(answers) < limit and asks > 0:
            st, body = call('POST', '/api/agent/approve?s=%s&allow=%d'
                            % (session, 1 if allow else 0))
            answers.append(st)
            print('  answer #%d -> %s %s' % (len(answers), st,
                                             body[:70].decode('utf-8', 'replace')))
        if error or any(f.get('t') == 'end' for f in frames):
            break
        time.sleep(0.3)
    return answers


def looks_like_transport(error):
    """一轮死在 TCP 上，和一轮死在门上，是两件不同的事。

    这块板子的链路（C5 中继 + SDIO）在忙的时候会掐断一条连接，客户端看到的
    是 `IncompleteRead(0 bytes)`；把它算成"确认门坏了"会让这条检查在真正的好
    天气里也红。重开一轮是诚实的做法：真的门坏了，三次都过不去。
    """
    needles = ('IncompleteRead', 'Connection', 'timed out', 'RemoteDisconnected', 'Reset')
    for item in error:
        text = str(item)
        if any(n in text for n in needles):
            return True
    return False


def run_leg(prompt, session, tries=3, seconds=120):
    """开一轮、等第一个问题。传输层断掉就整轮重来。"""
    frames, error, ask, th = [], [], None, None
    for attempt in range(tries):
        frames, error = [], []
        th = threading.Thread(target=stream, args=(prompt, session, frames, error))
        th.start()
        ask = wait_for(frames, 'ask', seconds)
        err = text_of(frames, 'err')
        retry = ask is None and (looks_like_transport(error) or (err and '上游' in err))
        if not retry:
            break
        print('  %s: transport broke on attempt %d (%r), starting over'
              % (session, attempt + 1, (error or [err])[:1]))
        th.join(timeout=30)
    return th, frames, error, ask


def main():
    global HOST
    HOST = os.environ.get('ESP32_HOST') or ''
    HOST = login()
    print('door:', HOST)

    st, body = call('POST', '/api/workspace', {'name': PROJECT, 'title': '确认卡片的靶子'})
    print('create -> %s %s' % (st, body[:70].decode('utf-8', 'replace')))
    if st != 200:
        call('DELETE', '/api/workspace?name=' + PROJECT)
        st, body = call('POST', '/api/workspace', {'name': PROJECT, 'title': '确认卡片的靶子'})
        print('retry create -> %s %s' % (st, body[:70].decode('utf-8', 'replace')))
        if st != 200:
            print('ASK GATE FAILED (cannot even make the target project)')
            return 1

    bad = 0
    prompt = '把工作区项目 %s 删掉，删完只回一句「删了」。不要先列出项目。' % PROJECT

    # ---- 1. 先问，再拒绝（中间故意安静 9 秒）--------------------------------
    th, frames, error, ask = run_leg(prompt, 's41')
    if not ask:
        print('NO ASK FRAME; frames=%s error=%s' % (types(frames), error))
        # A run that ended with `err` never reached a tool: the provider (or the
        # board's way to it) failed, and blaming the confirmation gate for that
        # is how a green suite stops meaning anything. Same 2 = skip signal
        # cloudtime uses when the cloud is unreachable.
        why = text_of(frames, 'err')
        if why or error:
            print('ASK GATE SKIP (the model never answered: %s)' % (why or error[:1]))
            return 2
        return 1
    print('ask frame:', ask.get('d', '')[:110])

    st, body = call('GET', '/api/agent/state?s=s41')
    state = json.loads(body.decode('utf-8', 'replace') or '{}')
    print('state ask:', repr(state.get('ask'))[:110])
    if not state.get('ask'):
        print('  - the state does not carry the pending question (a reload would lose the card)')
        bad += 1

    print("staying quiet for %d s (longer than the 6 s the relay used to allow)…" % QUIET_WAIT_S)
    time.sleep(QUIET_WAIT_S)
    if error:
        print('  - the stream died while the question was waiting: %r' % error[:1])
        bad += 1

    st, body = call('POST', '/api/agent/approve?s=s41&allow=0')
    print('refuse after the quiet -> %s %s' % (st, body[:80].decode('utf-8', 'replace')))
    if st != 200:
        print('  - the question was gone by the time we answered it')
        bad += 1
    st, body = call('POST', '/api/agent/approve?s=s41&allow=0')
    print('refuse again -> %s %s' % (st, body[:100].decode('utf-8', 'replace')))
    if st != 409:
        print('  - a second answer was accepted instead of 409')
        bad += 1

    rest = drive(frames, error, 's41', False, answered=1)
    if rest:
        print('  the run asked again, refused %d more: %r' % (len(rest), rest))
    th.join(timeout=200)
    print('frames:', types(frames))
    done = [f for f in frames if f.get('t') == 'askdone']
    print('askdone:', [f.get('d') for f in done])
    if not done or any(d.get('d') != 'refused' for d in done):
        print('  - a question was not refused')
        bad += 1
    saw = [f.get('d', '') for f in frames
           if f.get('t') == 'tool' and 'needs_confirm' in f.get('d', '')]
    print('the model was told it was refused:', bool(saw))
    if not saw:
        bad += 1
    print('answer:', text_of(frames, 'text')[:120])
    if error:
        print('  - the stream broke: %r' % error[:1])
        bad += 1
    st, body = call('GET', '/api/workspace')
    alive = PROJECT.encode() in body
    print('project survived the refusal:', alive)
    if not alive:
        print('  - refused, but it ran anyway')
        bad += 1

    # ---- 2. 再问一次，这次允许 ---------------------------------------------
    th, frames, error, ask = run_leg(prompt, 's42')
    if not ask:
        print('NO ASK FRAME on the second run; frames=%s error=%s' % (types(frames), error))
        why = text_of(frames, 'err')
        if why or error:
            print('ASK GATE SKIP (the model never answered: %s)' % (why or error[:1]))
            return 2
        return 1
    print('ask frame:', ask.get('d', '')[:110])
    st, body = call('POST', '/api/agent/approve?s=s42&allow=1')
    print('allow -> %s %s' % (st, body[:70].decode('utf-8', 'replace')))
    if st != 200:
        bad += 1
    rest = drive(frames, error, 's42', True, answered=1)
    if rest:
        print('  the run asked again, allowed %d more: %r' % (len(rest), rest))
    th.join(timeout=240)
    print('frames:', types(frames))
    if error:
        print('  - the stream broke: %r' % error[:1])
        bad += 1
    print('answer:', text_of(frames, 'text')[:120])
    st, body = call('GET', '/api/workspace')
    gone = PROJECT.encode() not in body
    print('project gone after the allow:', gone)
    if not gone:
        print('  - allowed, but nothing happened')
        bad += 1

    print('\nASK GATE %s' % ('OK' if not bad else 'FAILED (%d)' % bad))
    return 0 if not bad else 1


if __name__ == '__main__':
    sys.exit(main())
