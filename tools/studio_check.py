import http.client, json, sys

IP = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'

c = http.client.HTTPConnection(IP, 80, timeout=40)
c.request('POST', '/api/login', json.dumps({'user': 'admin', 'pass': 'iflytek2026'}),
          {'Content-Type': 'application/json'})
r = c.getresponse()
r.read()
cookie = (r.getheader('Set-Cookie') or '').split(';')[0]
c.close()


def go(method, path, body=None, auth=True):
    cc = http.client.HTTPConnection(IP, 80, timeout=40)
    h = {}
    if auth and cookie:
        h['Cookie'] = cookie
    payload = None
    if body is not None:
        h['Content-Type'] = 'application/json'
        payload = json.dumps(body)
    cc.request(method, path, body=payload, headers=h)
    r = cc.getresponse()
    data = r.read()
    cc.close()
    return r.status, r.getheader('Content-Type'), data.decode('utf-8', 'replace')


st, ct, body = go('GET', '/studio')
print('/studio ->', st, ct, len(body))
for hook in ['应用工作台', 'id="files"', 'id="versions"', 'draft=1', '/api/workspace/snapshot']:
    print('  contains', hook, hook in body)

# draft preview must need a login and must serve the working copy (not the frozen one)
st, ct, draft = go('GET', '/a/freeze/?draft=1')
st2, ct2, anon = go('GET', '/a/freeze/?draft=1', auth=False)
print('draft with login ->', st, draft[:40])
print('draft without login ->', st2, anon[:40])
st3, _, frozen = go('GET', '/a/freeze/', auth=False)
print('published anon ->', st3, frozen[:40])
print('nav has studio link:', '工作台' in body)
