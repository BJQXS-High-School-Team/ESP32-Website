import http.client, sys

IP = sys.argv[1] if len(sys.argv) > 1 else '192.168.1.53'


def get(path, cookie=''):
    c = http.client.HTTPConnection(IP, 80, timeout=30)
    c.request('GET', path, headers={'Cookie': cookie} if cookie else {})
    r = c.getresponse()
    body = r.read()
    c.close()
    return r.status, r.getheader('Content-Type'), body


st, ct, body = get('/a/counter/')
print('anon /a/counter/ ->', st, ct, len(body))
text = body.decode('utf-8', 'replace')
print('has script:', '<script' in text, 'has buttons:', '+1' in text)
print(text.splitlines()[0][:80])
st, ct, b2 = get('/a/counter/index.html')
print('/a/counter/index.html ->', st, len(b2))
st, ct, b3 = get('/a/counter/missing.html')
print('/a/counter/missing.html ->', st, len(b3))
