"""Measure the chart's per-point cost in a real Canvas.

The claim in Phase 4.5 is "a 2000-point curve stays smooth". Smooth is a frame
budget, and the only honest way to know is to time the real thing in a real
engine: extract the runtime the board serves out of src/UiRuntime.cpp, render a
2000-point chart in headless Chrome, and time (a) the full first paint, (b) 300
incremental pushes, (c) 20 forced full repaints.

Usage: python tools/fps_bench.py
"""

import io
import json
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNTIME = os.path.join(ROOT, 'src', 'UiRuntime.cpp')
CHROME_CANDIDATES = [
    r'C:\Program Files\Google\Chrome\Application\chrome.exe',
    r'C:\Program Files (x86)\Google\Chrome\Application\chrome.exe',
    os.path.expandvars(r'%LOCALAPPDATA%\Google\Chrome\Application\chrome.exe'),
]


def extract_script():
    text = io.open(RUNTIME, encoding='utf-8').read()
    start = text.index('R"JS(')
    end = text.index(')JS"', start)
    return text[start + len('R"JS('):end]


PAGE = """<!doctype html>
<meta charset="utf-8">
<body style="margin:0">
<div id="host" style="width:360px;height:260px"></div>
<pre id="out">pending</pre>
<script>
%s
</script>
<script>
function series(n){
  var a=[];
  for(var i=0;i<n;i++)a.push((Math.sin(i/20)*40+50+((i*37)%%7)).toFixed(1));
  return a.join(',');
}
var hostEl=document.getElementById('host');
var doc={v:1,title:'bench',root:{t:'chart',id:'m',props:{label:'CPU',window:2000,series:series(2000)}}};
var t0=performance.now();
var ctl=UIRender.mount(doc,hostEl,{});
var paint=performance.now()-t0;
var ch=ctl.chart('m');
// Canvas commands are recorded asynchronously, so a timer around push() alone
// measures bookkeeping, not drawing. getImageData forces the raster to finish,
// which is what a frame actually costs.
var sync=document.getElementById('host').querySelector('canvas').getContext('2d');
var push=[],syncPush=[],i,a,b;
t0=performance.now();
for(i=0;i<300;i++){
  a=performance.now();ch.push(50+Math.sin(i/5)*10);push.push(performance.now()-a);
  a=performance.now();ch.push(60+Math.cos(i/7)*10);sync.getImageData(0,0,sync.canvas.width,sync.canvas.height);syncPush.push(performance.now()-a);
}
var pushTotal=performance.now()-t0;
var repaint=[],repaintSync=[];
for(i=0;i<20;i++){
  b=performance.now();ch.push(99999+i);repaint.push(performance.now()-b);
  b=performance.now();ch.push(88888+i);sync.getImageData(0,0,sync.canvas.width,sync.canvas.height);repaintSync.push(performance.now()-b);
}
function stat(v){
  v=v.slice().sort(function(x,y){return x-y;});
  return {p50:+v[Math.floor(v.length*0.5)].toFixed(2),
          p95:+v[Math.floor(v.length*0.95)].toFixed(2),
          max:+v[v.length-1].toFixed(2)};
}
var res={points:ch.size().points,paint_ms:+paint.toFixed(1),push:stat(push),
         push_frame:stat(syncPush),push_per_s:Math.round(600/(pushTotal/1000)),
         repaint:stat(repaint),repaint_frame:stat(repaintSync),
         dpr:window.devicePixelRatio||1};
document.getElementById('out').textContent='BENCHJSON'+JSON.stringify(res)+'ENDJSON';
</script>
"""


def main():
    chrome = next((p for p in CHROME_CANDIDATES if os.path.exists(p)), None)
    if chrome is None:
        print('no chrome, nothing measured')
        return 2
    script = extract_script()
    page = PAGE % script
    tmpdir = tempfile.mkdtemp(prefix='uir_fps_')
    path = os.path.join(tmpdir, 'bench.html')
    io.open(path, 'w', encoding='utf-8').write(page)
    out = subprocess.run(
        [chrome, '--headless=new', '--disable-gpu', '--no-sandbox',
         '--window-size=400,320', '--dump-dom', 'file:///' + path.replace('\\', '/')],
        capture_output=True, text=True, encoding='utf-8', timeout=180)
    dom = out.stdout or ''
    hit = re.search(r'BENCHJSON(\{.*?\})ENDJSON', dom)
    if hit is None:
        print('no result; chrome said:', (out.stderr or '')[-400:])
        print('dom:', dom[:400])
        return 1
    res = json.loads(hit.group(1))
    print(json.dumps(res, indent=2))
    per_frame = 1000.0 / 60.0
    ok = res['push_frame']['p95'] < per_frame and res['repaint_frame']['p95'] < per_frame
    print('points=%d paint=%.1fms push p50=%.2fms p95=%.2fms (%d/s) '
          'one push end-to-end p95=%.2fms repaint end-to-end p95=%.2fms'
          % (res['points'], res['paint_ms'], res['push']['p50'], res['push']['p95'],
             res['push_per_s'], res['push_frame']['p95'], res['repaint_frame']['p95']))
    print('VERDICT', 'within a 60fps frame' if ok else 'over a 60fps frame',
          '(chrome headless, --disable-gpu, 360x260 css px)')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
