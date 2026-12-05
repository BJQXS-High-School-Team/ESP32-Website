"""Check the pointer shim: with PointerEvent deleted, a touch must still start
the game (that is what a browser without pointer events looks like).
"""

import io
import os
import re
import subprocess

CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
SRC = os.path.join("games", "gravity-well.html")
COPY = os.path.join("tools", "_no_ar", "gw-touch.html")
DOM = os.path.abspath(os.path.join("tools", "_dom_touch.txt"))

text = io.open(SRC, encoding="utf-8").read()
# pretend the engine has no Pointer Events, before the shim decides anything
text = text.replace("<head>", "<head>\n<script>window.PointerEvent=undefined;</script>", 1)
anchor = "raf=requestAnimationFrame(loop);"
text = text.replace(
    anchor,
    anchor + "\nwindow.__gw={st:function(){return st}};",
    1,
)

probe = """
<script>
function touch(el,type,x,y){
  var e=document.createEvent('Event');
  e.initEvent(type,true,true);
  e.changedTouches=[{clientX:x,clientY:y,pageX:x,pageY:y}];
  e.touches=type==='touchend'?[]:e.changedTouches;
  el.dispatchEvent(e);
}
setTimeout(function(){
  var log={pe:typeof window.PointerEvent};
  try{
    var ov=document.getElementById('ov');
    var r=ov.getBoundingClientRect();
    log.state0=window.__gw.st();
    touch(ov,'touchstart',r.left+r.width/2,r.top+r.height/2);
    touch(ov,'touchend',r.left+r.width/2,r.top+r.height/2);
    log.state1=window.__gw.st();
  }catch(err){ log.err=err.name+':'+err.message; }
  document.title='PROBE '+JSON.stringify(log);
},900);
</script>
"""

os.makedirs(os.path.dirname(COPY), exist_ok=True)
io.open(COPY, "w", encoding="utf-8", newline="\n").write(text.replace("</body>", probe + "</body>"))
if os.path.exists(DOM):
    os.remove(DOM)

cmd = [
    CHROME, "--headless=old", "--disable-gpu", "--hide-scrollbars",
    "--window-size=512,746", "--virtual-time-budget=3000", "--dump-dom",
    "--user-data-dir=" + os.path.abspath("tools/_chrome_probe"),
    "file:///" + os.path.abspath(COPY).replace(os.sep, "/"),
]
with io.open(DOM, "w", encoding="utf-8") as fh:
    subprocess.run(cmd, stdout=fh, stderr=subprocess.DEVNULL, timeout=180)

dom = io.open(DOM, encoding="utf-8", errors="replace").read() if os.path.exists(DOM) else ""
m = re.search(r"<title>(PROBE .*?)</title>", dom, re.S)
print(m.group(1) if m else "no probe result (dom %d chars)" % len(dom))
