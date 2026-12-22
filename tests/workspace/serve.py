from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer
from pathlib import Path
import ctypes,time,json
from urllib.parse import urlsplit
lib=ctypes.CDLL('/tmp/lan.so')
lib.run.restype=ctypes.c_char_p
class Handler(BaseHTTPRequestHandler):
    def reply(self,data,mime='application/json'):
        self.send_response(200)
        self.send_header('Content-Type',mime+';charset=utf-8')
        self.send_header('Content-Length',str(len(data)))
        self.end_headers()
        self.wfile.write(data)
    def do_POST(self):
        data=self.rfile.read(int(self.headers['Content-Length']))
        if self.path=='/api/lan':
            res=lib.run(data,0,int(time.monotonic()*1000))
            self.reply(res,'text/plain')
        else:self.reply(b'{}')
    def do_GET(self):
        url=urlsplit(self.path)
        name=url.path[1:] or 'index.html'
        if name=='api/html':
            html=Path('../Blackmi-os/client/Blackmi_ESP_Workspace_2.html').read_bytes()
            if 'action=info' in url.query:return self.reply(json.dumps(dict(size=len(html),crc=3)).encode())
            return self.reply(html,'text/plain')
        if name.startswith('api/'):return self.reply(json.dumps(dict(ok=True,count=40,sessions=[dict(id=str(i),title='Session '+str(i)) for i in range(40)],ap=dict(clients=2),heap=dict(free=123456))).encode())
        f=Path('/tmp/www')/name.split('/')[-1]
        if name.endswith('/raw'):f=Path('/tmp/www')/(name.split('/')[1]+'.raw')
        if not f.is_file():return self.send_error(404)
        self.reply(f.read_bytes(),{'.js':'application/javascript','.css':'text/css'}.get(f.suffix,'text/html'))
ThreadingHTTPServer(('127.0.0.1',8099),Handler).serve_forever()
