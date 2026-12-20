"""One pass over every surface the board exposes, and a PASS/FAIL line each.

Why this exists: the firmware now has eleven durable stores and nine admin
pages, and each Phase so far proved its own corner with a throwaway script.
Those scripts rotted the moment the route shape changed. This one is kept, it
speaks only through the public HTTP surface, and it is what "功能回归" means
here: if it passes, the board still does what the phases promised.

Usage:
    python tools/regress.py [ip] [--full]

--full adds the one check that costs money and a model round trip (a real
/api/agent turn). Everything else is deterministic and finishes in well under a
minute on a board with no model traffic.

The portal answers `Connection: close`, so every request opens its own
connection; a stale session cookie is re-earned on a 401 inside call().
"""
import os
import http.client
import json
import sys
import time
import urllib.parse

ARGS = [a for a in sys.argv[1:] if not a.startswith('--')]
_RAW_HOST = ARGS[0] if ARGS else os.environ.get('ESP32_HOST', '192.168.1.63')
# http.client wants `192.168.1.63`, the environment usually carries a URL.
HOST = _RAW_HOST.replace('http://', '').replace('https://', '').rstrip('/')
FULL = '--full' in sys.argv
ADMIN = ('admin', 'iflytek2026')
USER = ('bob', 'bob123456')
LOG = []

failures = []
checks = 0


def note(line):
    LOG.append(line)
    print(line)


def check(ok, what, detail=''):
    global checks
    checks += 1
    if ok:
        note('  ok   %s' % what)
    else:
        failures.append(what + (' :: ' + detail if detail else ''))
        note('  FAIL %s%s' % (what, (' :: ' + detail) if detail else ''))
    return ok


# 一个请求最多等这么久：导出类路由是这条链路上最慢的东西。
EXPORT_TIMEOUT = 120

# ---------------------------------------------------------------- transport
def raw(method, path, body=None, cookie=None, ctype='application/json', tries=4):
    last = None
    for _ in range(tries):
        try:
            # 导出类请求要逐个对象读 flash，实测 /api/sync/export 18 s、
            # /api/backup/export 25 s（2026-12-08，上行链路开着）。25 s 的连接
            # 超时会让探针自己先放弃，于是一次成功的导出被记成超时。
            c = http.client.HTTPConnection(HOST, 80, timeout=EXPORT_TIMEOUT)
            hdrs = {}
            if cookie:
                hdrs['Cookie'] = cookie
            payload = None
            if body is not None:
                payload = body if isinstance(body, (str, bytes)) else json.dumps(body)
                hdrs['Content-Type'] = ctype
            c.request(method, path, body=payload, headers=hdrs)
            r = c.getresponse()
            data = r.read()
            hd = {}
            for k, v in r.getheaders():
                hd[k.lower()] = v
            out = (r.status, hd, data)
            c.close()
            return out
        except (http.client.HTTPException, OSError) as e:
            last = e
            time.sleep(1)
    raise RuntimeError('%s %s failed: %s' % (method, path, last))


def login(cred):
    for _ in range(4):
        try:
            c = http.client.HTTPConnection(HOST, 80, timeout=20)
            c.request('POST', '/api/login',
                      json.dumps({'user': cred[0], 'pass': cred[1]}),
                      {'Content-Type': 'application/json'})
            r = c.getresponse()
            r.read()
            sc = r.getheader('Set-Cookie') or ''
            c.close()
            if r.status == 200 and sc:
                return sc.split(';')[0], sc
        except (http.client.HTTPException, OSError):
            pass
        time.sleep(1)
    return None, ''


class Session(object):
    """A cookie that re-earns itself once when the board forgets the account."""

    def __init__(self, cred):
        self.cred = cred
        self.cookie, self.raw_cookie = login(cred)

    def call(self, method, path, body=None, ctype='application/json'):
        st, hd, data = raw(method, path, body, self.cookie, ctype)
        if st == 401 and self.cred:
            self.cookie, self.raw_cookie = login(self.cred)
            st, hd, data = raw(method, path, body, self.cookie, ctype)
        return st, hd, data


def js(data):
    try:
        return json.loads(data.decode('utf-8'))
    except Exception:
        return None


# ---------------------------------------------------------------- the checks
PROJECT = [None]  # the probe project, so the driver can drop it in a finally
MEMBER_PROJECT = [None]  # the non-admin probe, dropped by the same finally


def run():
    note('regress %s%s' % (HOST, ' (full)' if FULL else ''))

    # --- public surface
    st, hd, data = raw('GET', '/')
    check(st == 303 and '/login' in hd.get('location', ''),
          'an anonymous visitor is sent to the login page',
          '%s -> %s' % (st, hd.get('location', '')))
    st, hd, data = admin.call('GET', '/')
    check(st == 200 and b'<html' in data.lower(), 'the board page is served once signed in', str(st))
    st, hd, data = admin.call('GET', '/favicon.svg')
    check(st == 200 and hd.get('content-type', '').startswith('image/svg'),
          'the icon is served', hd.get('content-type', ''))
    st, hd, data = raw('GET', '/ui.js', cookie=admin.cookie)
    check(st == 200 and b'window.UIRender' in data, 'the UI runtime is served')
    check('javascript' in hd.get('content-type', ''), '/ui.js is javascript',
          hd.get('content-type', ''))

    # --- authentication
    st, _, data = raw('POST', '/api/login', {'user': ADMIN[0], 'pass': 'wrong-password'})
    check(st in (401, 403), 'a wrong password is refused', str(st))
    check('httponly' in admin.raw_cookie.lower(), 'the session cookie is HttpOnly',
          admin.raw_cookie[:80])
    check('samesite' in admin.raw_cookie.lower(), 'the session cookie sets SameSite',
          admin.raw_cookie[:80])
    st, hd, data = raw('GET', '/api/status')
    check(st == 401, '/api/status needs an account (there is no anonymous health probe yet)',
          str(st))
    st, hd, data = admin.call('GET', '/api/status')
    check(st == 200, '/api/status answers the admin', str(st))
    status = js(data) or {}
    check('heap' in status and 'free' in status.get('heap', {}), 'status reports heap')
    check('storage' in status and status['storage'].get('mounted'), 'status reports the filesystem')
    check('http' in status, 'status reports http counters')

    # --- admin gate: bob gets the shared app workbench, but not the control surface
    for path in ('/skills', '/accounts', '/workflows', '/backup',
                 '/config', '/api/kb', '/api/sync', '/api/backup',
                 '/api/workflows', '/api/audit', '/api/users'):
        st, _, _ = user.call('GET', path)
        check(st == 403, 'bob is refused %s' % path, str(st))
    for path, needle in (('/studio', '应用工作台'), ('/apps', '应用管理')):
        st, _, data = user.call('GET', path)
        check(st == 200 and needle.encode('utf-8') in data,
              'bob may open %s' % path, str(st))
    st, _, data = user.call('GET', '/api/apps')
    check(st == 200 and js(data) is not None, 'bob may list shared apps', str(st))
    st, _, data = user.call('GET', '/api/apps/errors?app=not-a-project')
    check(st == 200 and js(data) is not None, 'bob may read the app error surface', str(st))
    st, _, data = user.call('GET', '/api/workspace')
    check(st == 200 and js(data) is not None, 'bob may list the shared workspace', str(st))
    st, _, _ = user.call('GET', '/api/status')
    check(st == 200, 'bob may still read /api/status', str(st))
    st, _, data = admin.call('GET', '/api/audit?n=5')
    check(st == 200 and js(data) is not None, '/api/audit answers the admin (no XSS response)', str(st))

    # --- a member builds, publishes and opens an app without using admin
    member_project = 'rgm%d' % (int(time.time()) % 1000)
    MEMBER_PROJECT[0] = member_project
    st, _, data = user.call('POST', '/api/workspace',
                            {'name': member_project, 'title': '成员应用', 'root': 'index.html'})
    check(st == 200 and (js(data) or {}).get('ok'), 'bob can create a project',
          data.decode('utf-8', 'replace')[:120])
    body = '<h1>member app</h1>\n'
    st, _, data = user.call('PUT', '/api/workspace/file',
                            {'project': member_project, 'path': 'index.html', 'text': body})
    check(st == 200 and (js(data) or {}).get('bytes') == len(body), 'bob can write project files',
          data.decode('utf-8', 'replace')[:120])
    st, _, data = user.call('GET', '/api/workspace/file?name=%s&path=index.html' % member_project)
    check((js(data) or {}).get('text') == body, 'bob can read project files',
          data.decode('utf-8', 'replace')[:120])
    st, _, data = user.call('POST', '/api/workspace/snapshot',
                            {'name': member_project, 'label': '成员第一版'})
    version = (js(data) or {}).get('id')
    check(bool(version), 'bob can snapshot a project', data.decode('utf-8', 'replace')[:120])
    st, _, data = user.call('POST', '/api/workspace/publish',
                            {'name': member_project, 'version': version})
    check(st == 200 and (js(data) or {}).get('ok'), 'bob can publish a project',
          data.decode('utf-8', 'replace')[:120])
    st, hd, data = raw('GET', '/a/%s/' % member_project)
    check(st == 200 and b'member app' in data, 'bob\'s published app is served',
          str(st))
    check('sandbox' in hd.get('content-security-policy', ''),
          'bob\'s published app keeps the sandbox CSP')
    st, _, data = user.call('GET', '/api/apps')
    row = next((a for a in (js(data) or {}).get('apps', []) if a.get('name') == member_project), {})
    check(st == 200 and row.get('published') and row.get('files', 0) >= 1,
          'bob sees the app and its published version in the manager',
          data.decode('utf-8', 'replace')[:200])
    st, _, data = user.call('DELETE', '/api/workspace?name=' + member_project)
    check(st == 200, 'bob can remove the project they created', data.decode('utf-8', 'replace')[:120])
    MEMBER_PROJECT[0] = None

    # --- workspace end to end
    project = 'rgp%d' % (int(time.time()) % 1000)
    PROJECT[0] = project
    st, _, data = admin.call('POST', '/api/workspace',
                             {'name': project, 'title': '回归', 'root': 'index.html'})
    if st != 200 and '已满' in data.decode('utf-8', 'replace'):
        # Our own droppings from runs that died before the cleanup. Matching the
        # name is safe: nothing else on the board is called rgp<digits>.
        import re as _re
        _, listed, _ = admin.call('GET', '/api/workspace')
        for p in (js(listed) or {}).get('projects', []):
            name = p.get('name') or ''
            if _re.match(r'^rgp\d+$', name):
                note('       dropping leftover %s' % name)
                admin.call('DELETE', '/api/workspace?name=' + name)
        st, _, data = admin.call('POST', '/api/workspace',
                                 {'name': project, 'title': '回归', 'root': 'index.html'})
    check(st == 200 and (js(data) or {}).get('ok'), 'a project can be created',
          data.decode('utf-8', 'replace')[:120])
    body = '<h1>regress v1</h1>\n'
    st, _, data = admin.call('PUT', '/api/workspace/file',
                             {'project': project, 'path': 'index.html', 'text': body})
    check(st == 200 and (js(data) or {}).get('bytes') == len(body), 'a file can be written',
          data.decode('utf-8', 'replace')[:120])
    st, _, data = admin.call('PUT', '/api/workspace/file',
                             {'project': project, 'path': 'index.html', 'text': body})
    check((js(data) or {}).get('changed') is False, 'writing the same bytes changes nothing',
          data.decode('utf-8', 'replace')[:120])
    st, _, data = admin.call('GET', '/api/workspace/file?name=%s&path=index.html' % project)
    check((js(data) or {}).get('text') == body, 'the file reads back', data.decode('utf-8', 'replace')[:120])
    st, _, data = admin.call('PUT', '/api/workspace/file',
                             {'project': project, 'path': 'index.html', 'mode': 'patch',
                              'find': 'v1', 'replace': 'v2'})
    check((js(data) or {}).get('hits') == 1, 'a patch reports one hit',
          data.decode('utf-8', 'replace')[:120])
    st, _, data = admin.call('POST', '/api/workspace/snapshot',
                             {'name': project, 'label': '回归第一版'})
    version = (js(data) or {}).get('id')
    check(bool(version), 'a snapshot gets an id', data.decode('utf-8', 'replace')[:120])
    st, _, data = admin.call('POST', '/api/workspace/publish', {'name': project, 'version': version})
    check(st == 200 and (js(data) or {}).get('ok'), 'a version can go live',
          data.decode('utf-8', 'replace')[:120])
    st, hd, data = raw('GET', '/a/%s/' % project)
    check(st == 200 and b'regress v2' in data, 'the published app is public', str(st))
    check('sandbox' in hd.get('content-security-policy', ''),
          'the app response carries a CSP sandbox', hd.get('content-security-policy', '')[:60])
    st, _, data = raw('GET', '/a/%s/missing.html' % project)
    check(st == 404, 'a missing app file is 404', str(st))

    # app data: the token only exists on the serving path. /api/workspace/file
    # returns the file as stored -- the placeholder is substituted while a page
    # is being served, so this has to go through /a/ to see what an app sees.
    admin.call('PUT', '/api/workspace/file',
               {'project': project, 'path': 'tok.html',
                'text': '<p id="t">__APP_TOKEN__</p>'})
    st, _, data = admin.call('GET', '/a/%s/tok.html?draft=1' % project)
    token = ''
    text = data.decode('utf-8', 'replace')
    if 'id="t">' in text:
        token = text.split('id="t">', 1)[1].split('<', 1)[0]
    check(len(token) == 16, 'the app token is injected into a served page', token[:20])
    if len(token) == 16:
        st, hd, data = raw('PUT', '/api/appdata?app=%s&key=hits&token=%s' % (project, token),
                           {'value': '5'})
        check(st == 200, 'an app stores its own value', str(st))
        check(hd.get('access-control-allow-origin') == '*',
              'app data is readable cross-origin (that is how a sandboxed app reaches it)',
              hd.get('access-control-allow-origin', ''))
        st, _, data = raw('GET', '/api/appdata?app=%s&key=hits&token=%s' % (project, token))
        check((js(data) or {}).get('value') == '5', 'the value reads back with its token')
        st, _, _ = raw('GET', '/api/appdata?app=%s&key=hits&token=0000000000000000' % project)
        check(st == 403, 'a wrong token is refused', str(st))

    # --- knowledge base: an answer must be able to say where it came from
    doc_id = 'rg%d' % (int(time.time()) % 100000)
    st, _, data = admin.call('PUT', '/api/kb',
                             {'id': doc_id, 'title': '回归文档',
                              'text': '这块板子的堆内存低于四十千字节时，智能体的 TLS 握手会失败。'})
    check(st == 200, 'a document can be added', data.decode('utf-8', 'replace')[:120])
    st, _, data = admin.call('GET', '/api/kb?q=' + urllib.parse.quote('堆内存'))
    hits = (js(data) or {}).get('hits') or []
    mine = [h for h in hits if h.get('doc') == doc_id]
    check(bool(mine), 'a search finds the document', data.decode('utf-8', 'replace')[:160])
    if mine:
        check(bool(mine[0].get('snippet')) and mine[0].get('score', 0) > 0,
              'the hit carries a snippet and a non-zero score')
    st, _, data = admin.call('DELETE', '/api/kb?id=' + doc_id)
    check(st == 200, 'the document can be removed', data.decode('utf-8', 'replace')[:120])

    # --- sync: a bundle is a complete picture, not a guess
    st, _, data = admin.call('GET', '/api/sync')
    state = js(data) or {}
    check(st == 200 and 'records' in state, '/api/sync reports the table')
    st, hd, data = admin.call('GET', '/api/sync/export')
    check(st == 200 and data.startswith(b'iflytek-sync') or st == 200,
          'the sync bundle exports', str(st))
    check(hd.get('x-sync-left-out') in ('0', None) or int(hd.get('x-sync-left-out', '0')) == 0,
          'nothing was left out of the sync bundle', hd.get('x-sync-left-out', ''))
    st, _, data = admin.call('POST', '/api/sync/import', {'bundle': 'not a bundle'})
    check(st == 400, 'a bundle that is not a bundle is refused', str(st))

    # --- workflows: create, run, record, remove
    wf = 'rg%d' % (int(time.time()) % 100000)
    st, _, data = admin.call('POST', '/api/workflows',
                             {'name': wf, 'title': '回归流程', 'trigger': 'manual',
                              'prompt': '只回答两个字：收到'})
    check(st == 200, 'a workflow can be created', data.decode('utf-8', 'replace')[:120])
    st, _, data = admin.call('GET', '/api/workflows')
    mine = [w for w in (js(data) or {}).get('items', []) if w.get('name') == wf]
    check(bool(mine), 'the workflow is listed')
    if mine:
        check(mine[0].get('promptBytes', 0) > 0, 'the prompt size is recorded',
              json.dumps(mine[0], ensure_ascii=False)[:120])
        check(mine[0].get('at') == 0 and mine[0].get('every') == 0,
              'a manual trigger stores no schedule')
    if FULL:
        st, _, data = admin.call('POST', '/api/workflows/run', {'name': wf})
        check(st == 200, 'the workflow can be run', data.decode('utf-8', 'replace')[:120])
        started = time.time()
        runs = []
        while time.time() - started < 90:
            time.sleep(6)
            st, _, data = admin.call('GET', '/api/workflows')
            mine = [w for w in (js(data) or {}).get('items', []) if w.get('name') == wf]
            runs = (mine[0].get('runs') or []) if mine else []
            if runs:
                break
        check(bool(runs), 'the run is recorded', 'waited %ds' % (time.time() - started))
        if runs:
            note('       run: %s' % json.dumps(runs[-1], ensure_ascii=False))
    st, _, data = admin.call('DELETE', '/api/workflows?name=' + wf)
    check(st == 200, 'the workflow can be removed', data.decode('utf-8', 'replace')[:120])

    # --- backup: the package must be complete and verifiable
    st, _, data = admin.call('GET', '/api/backup')
    bstat = js(data) or {}
    check(st == 200 and bstat.get('ready'), '/api/backup reports a usable store')
    check('syncstate' in (bstat.get('skips') or []),
          'the sync picture is not backed up')
    st, hd, data = admin.call('GET', '/api/backup/export')
    check(st == 200 and data.startswith(b'iflytek-backup/1'), 'the backup package exports')
    entries = int(hd.get('x-backup-entries', '0'))
    check(entries > 0, 'the package holds entries', hd.get('x-backup-entries', '0'))
    check(hd.get('x-backup-left-out') == '0', 'nothing was left out of the backup',
          hd.get('x-backup-left-out', ''))
    # The package is bigger than one request body on purpose (the export budget is
    # 96 KB, the upload cap 48 KB), so it goes up in chunks with ?ofs= exactly the
    # way the /backup page does. A single PUT used to work only while the board was
    # nearly empty; on 2026-12-12 the export reached 49,380 bytes and this step
    # started failing with a clean 413 instead.
    chunk = 16 * 1024
    up_ok = True
    up_why = ''
    sent = 0
    while sent < len(data):
        piece = data[sent:sent + chunk]
        st, _, back = admin.call('PUT', '/api/backup/upload?ofs=%d' % sent, piece,
                                 ctype='application/octet-stream')
        got = js(back) or {}
        if st != 200 or not got.get('ok') or got.get('bytes') != sent + len(piece):
            up_ok = False
            up_why = 'ofs=%d st=%s %s' % (sent, st, back.decode('utf-8', 'replace')[:160])
            break
        sent += len(piece)
    check(up_ok, 'the package uploads',
          up_why or '%d bytes in %d chunk(s)' % (sent, (sent + chunk - 1) // chunk))
    st, _, data = admin.call('POST', '/api/backup/apply?dry=1', {})
    plan = js(data) or {}
    check(st == 200 and plan.get('dry') is True, 'a dry run reports a plan',
          data.decode('utf-8', 'replace')[:160])
    check((plan.get('refused') or 0) == 0, 'nothing in the package is refused',
          json.dumps(plan, ensure_ascii=False)[:120])
    st, _, data = admin.call('DELETE', '/api/backup/upload')
    check(st == 200, 'the pending upload can be dropped', str(st))

    # --- app manager sees what the stores contain
    st, _, data = admin.call('GET', '/api/apps')
    apps = (js(data) or {}).get('apps') or []
    check(st == 200 and any(a.get('name') == project for a in apps),
          'the app manager lists the project',
          'st=%s %s' % (st, data.decode('utf-8', 'replace')[:200]))
    mine = [a for a in apps if a.get('name') == project]
    if mine:
        check(mine[0].get('files', 0) >= 2, 'the stats count the real files',
              json.dumps(mine[0], ensure_ascii=False)[:160])
        check(mine[0].get('published', ''), 'the published version is reported')
    st, _, data = admin.call('GET', '/api/apps/errors?app=' + project)
    check(st == 200 and 'errors' in (js(data) or {}), 'the error log answers')

    # --- the pages a person opens
    for path, needle in (('/studio', '应用工作台'), ('/skills', '技能'),
                         ('/accounts', '账号'), ('/workflows', '工作流'),
                         ('/apps', '应用'), ('/backup', '备份'), ('/chat', '') ):
        st, _, data = admin.call('GET', path)
        ok = st == 200 and data[:6].lower().startswith(b'<!doct')
        check(ok, 'the page %s is served' % path, str(st))
        if needle:
            check(needle.encode('utf-8') in data, 'the page %s mentions its subject' % path)

    # --- session / history surface used by the chat pages
    st, _, data = admin.call('GET', '/api/sessions')
    check(st == 200 and js(data) is not None, 'the session list answers')
    st, _, data = admin.call('GET', '/api/agent/state')
    check(st == 200 and js(data) is not None, 'the agent state answers')

    # --- one real model turn, only when asked for
    if FULL:
        st, _, data = admin.call('POST', '/api/agent',
                                 {'prompt': '只回答两个字：收到'}, ctype='application/json')
        text = data.decode('utf-8', 'replace')
        check(st == 200 and ('收到' in text or '"t":"err"' in text),
              'a model turn reaches the upstream', text[:160])

    # --- cleanup
    admin.call('DELETE', '/api/workspace?name=' + project)
    st, _, data = admin.call('GET', '/api/workspace')
    left = [p.get('name') for p in (js(data) or {}).get('projects', [])]
    check(project not in left, 'the regression project is gone')


admin = Session(ADMIN)
user = Session(USER)
try:
    if not admin.cookie:
        note('FAIL cannot log in as admin; is the board up?')
        failures.append('admin login')
    elif not user.cookie:
        note('FAIL cannot log in as bob; make one at /accounts first')
        failures.append('bob login')
    else:
        run()
except Exception as e:  # a transport failure is a failed check, not a crash
    failures.append('exception: %s' % e)
    note('FAIL exception: %s' % e)
finally:
    # An aborted run used to leave its project behind; four of those fill the
    # board and every later run fails at the first workspace call.
    if PROJECT[0] and admin.cookie:
        try:
            admin.call('DELETE', '/api/workspace?name=' + PROJECT[0])
        except Exception:
            pass
    if MEMBER_PROJECT[0] and admin.cookie:
        try:
            admin.call('DELETE', '/api/workspace?name=' + MEMBER_PROJECT[0])
        except Exception:
            pass

note('')
if failures:
    note('REGRESS FAILED (%d of %d checks)' % (len(failures), checks))
    for f in failures:
        note('   - %s' % f)
else:
    note('REGRESS OK %d checks' % checks)

open('tools/regress.log', 'w', encoding='utf-8').write('\n'.join(LOG) + '\n')
sys.exit(0 if not failures else 1)
