"""Playwright loopback using the firmware pairing implementation, no board."""
from playwright.sync_api import sync_playwright
from pathlib import Path
import ctypes,sys,time
from urllib.parse import urlsplit
lib=ctypes.CDLL('/tmp/lan.so')
lib.run.restype=ctypes.c_char_p
html=Path('../Blackmi-os/client/Blackmi_ESP_Workspace_2.html').read_bytes()
def serve(r,user):
    u=urlsplit(r.request.url)
    if u.path=='/api/lan':
        req=r.request.post_data
        res=lib.run(req.encode(),user,int(time.monotonic()*1000)).decode()
        if not res.startswith(('rooms','wait')):print(user,req.split('|')[0],res.split('|')[0],flush=True)
        return r.fulfill(body=res,content_type='text/plain')
    if u.path=='/api/html':
        if 'action=info' in u.query:return r.fulfill(json=dict(size=len(html),crc=3))
        return r.fulfill(body=html,content_type='text/plain')
    if u.path.startswith('/api/'):return r.fulfill(json=dict(ok=True))
    f=Path('/tmp/www')/u.path.lstrip('/')
    if not f.is_file():return r.fulfill(status=404)
    r.fulfill(body=f.read_bytes(),content_type=({'.css':'text/css','.js':'application/javascript'}.get(f.suffix,'text/html'))+';charset=utf-8')
with sync_playwright() as pw:
    b=pw.chromium.launch(executable_path='/usr/bin/chromium',args=['--no-sandbox','--allow-loopback-in-peer-connection','--disable-features=WebRtcHideLocalIpsWithMdns','--disable-background-timer-throttling','--disable-renderer-backgrounding'])
    frames=[]
    kind=sys.argv[1]
    n=int(sys.argv[2])
    for i in range(n):
        p=b.new_page(viewport=dict(width=834,height=360),has_touch=True)
        p.on('pageerror',lambda e: print('page error',str(e)[:150],flush=True))
        p.on('console',lambda m:print('console',m.text[:160],flush=True) if m.type=='error' and '404' not in m.text else None)
        p.route('**/*',lambda r,request,i=i:serve(r,i))
        p.goto('http://local.test/apps#run0')
        p.wait_for_timeout(800)
        f=p.frames[-1]
        if i==0:p.screenshot(path='/workspace/shared/delivery/after/blackmi-834.png')
        f.locator('#espLan').click(timeout=4000)
        f.locator('section input[placeholder="昵称"]').last.fill('PAD'+str(i))
        row=f.locator('#'+kind)
        frames.append(row)
        if not i:
            p.wait_for_timeout(400)
            row.get_by_text('创建',exact=True).click(timeout=5000)
            p.wait_for_timeout(1000)
            print(row.inner_text(),flush=True)
    for row in frames[1:]:
        row.get_by_text('加入 ',exact=False).last.click(timeout=8000)
    for j in range(60):
        p.wait_for_timeout(1000)
        stats=[r.inner_text().splitlines()[-1] for r in frames]
        print(stats,flush=True)
        if str(n)+' 人' in stats[0] and all('已连接' in t for t in stats[1:]):break
    else:raise Exception('pairing incomplete')
    b.close()
