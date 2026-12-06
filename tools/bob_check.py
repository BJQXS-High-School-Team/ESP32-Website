import http.client, json, sys

IP = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'


def login(user, pw):
    c = http.client.HTTPConnection(IP, 80, timeout=40)
    c.request('POST', '/api/login', json.dumps({'user': user, 'pass': pw}),
              {'Content-Type': 'application/json'})
    r = c.getresponse()
    r.read()
    ck = (r.getheader('Set-Cookie') or '').split(';')[0]
    c.close()
    return ck


def go(path, cookie=''):
    c = http.client.HTTPConnection(IP, 80, timeout=30)
    c.request('GET', path, headers={'Cookie': cookie} if cookie else {})
    r = c.getresponse()
    r.read()
    c.close()
    return r.status


bob = login('bob', 'bob123456')
for path in ['/studio', '/api/workspace', '/a/freeze/', '/api/workspace/file?name=freeze&path=index.html']:
    print('bob', path, '->', go(path, bob))
