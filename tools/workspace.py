"""Admin deployment over the existing portal session. No flash operations."""
import argparse
import gzip
import os
from pathlib import Path
import urllib.request
import urllib.parse
import zlib

parser=argparse.ArgumentParser()
parser.add_argument("url", help="portal origin, e.g. http://192.168.4.1")
parser.add_argument("operation",choices=["deploy","rollback","verify"])
parser.add_argument("file",type=Path,nargs="?")
parser.add_argument("--slot",type=int,choices=range(8),default=0)
a=parser.parse_args()
url=a.url.rstrip("/")+"/api/html?id="+str(a.slot)
class Local(urllib.request.HTTPRedirectHandler):
    def redirect_request(self,*args):
        raise RuntimeError("unexpected redirect")
def request(method,suffix="",body=None):
    req=urllib.request.Request(url+suffix,method=method,data=body,
        headers={"Cookie":"sid="+os.environ["ESP_SID"],"Accept-Encoding":"gzip"})
    with urllib.request.build_opener(Local).open(req,timeout=130) as response:
        data=response.read()
        return gzip.decompress(data) if response.headers.get("Content-Encoding")=="gzip" else data
if a.operation=="rollback":
    request("POST","&action=rollback")
else:
    if not a.file:
        parser.error("supply the reviewed HTML file")
    raw=a.file.read_bytes()
    if not 0<len(raw)<=2097152:
        parser.error("file size must be within 1 B to 2 MiB")
    if a.operation=="deploy":
        body=gzip.compress(raw,mtime=0)
        request("PUT","&gzip=1&crc="+str(zlib.crc32(body)),body)
    if request("GET")!=raw:
        raise SystemExit("readback failed")
print(a.operation,"OK")
