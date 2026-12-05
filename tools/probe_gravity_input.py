"""Drive the new steering input in a headless copy and read the numbers back.

Chrome's stdout is not visible through this shell, so the DOM is dumped into a
file and the probe result is read from the page title.
"""

import io
import os
import re
import subprocess

CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
SRC = os.path.join("games", "gravity-well.html")
COPY = os.path.join("tools", "_no_ar", "gw-probe.html")
DOM = os.path.abspath(os.path.join("tools", "_dom_gw.txt"))
PROFILE = os.path.abspath(os.path.join("tools", "_chrome_probe"))

text = io.open(SRC, encoding="utf-8").read()
anchor = "raf=requestAnimationFrame(loop);"
assert anchor in text
expose = (
    "\nwindow.__gw={st:function(){return st},g:function(){return ball?ball.g:0},"
    "t:function(){return targetSteer},f:function(){return flipWant}};"
)
text = text.replace(anchor, anchor + expose, 1)

probe = """
<script>
function ev(el,type,x,y){
  try{
    el.dispatchEvent(new PointerEvent(type,{bubbles:true,cancelable:true,
      clientX:x,clientY:y,pointerId:1,pointerType:'touch'}));
  }catch(err){ return err.name; }
  return 'ok';
}
setTimeout(function(){
  var log={};
  try{
    var stage=document.getElementById('stage'), ov=document.getElementById('ov');
    var r=stage.getBoundingClientRect();
    log.state0=window.__gw.st();
    ev(ov,'pointerdown',r.left+r.width/2,r.top+r.height/2);
    log.stateAfterStartTap=window.__gw.st();
    log.down=ev(stage,'pointerdown',r.left+80,r.top+300);
    log.move=ev(stage,'pointermove',r.left+150,r.top+300);
    log.steerDuringDrag=+(window.__gw.t()*100|0)/100;
    ev(stage,'pointerup',r.left+150,r.top+300);
    log.steerAfterRelease=+(window.__gw.t()*100|0)/100;
    var g0=window.__gw.g();
    log.stateBeforeFlip=window.__gw.st();
    ev(stage,'pointerdown',r.left+80,r.top+200);
    ev(stage,'pointerup',r.left+80,r.top+200);
    log.flipWantRightAfterTap=window.__gw.f();
    setTimeout(function(){
      log.stateAfterFlip=window.__gw.st();
      log.tapFlipped=(window.__gw.g()!==g0);
      log.gravity=window.__gw.g();
    },200);
  }catch(err){ log.err=err.name+':'+err.message; }
  setTimeout(function(){ document.title='PROBE '+JSON.stringify(log); },900);
},900);
</script>
"""

os.makedirs(os.path.dirname(COPY), exist_ok=True)
io.open(COPY, "w", encoding="utf-8", newline="\n").write(text.replace("</body>", probe + "</body>"))
if os.path.exists(DOM):
    os.remove(DOM)

cmd = [
    CHROME, "--headless=old", "--disable-gpu", "--hide-scrollbars",
    "--window-size=512,746", "--virtual-time-budget=4000",
    "--user-data-dir=" + PROFILE, "--dump-dom",
    "file:///" + os.path.abspath(COPY).replace(os.sep, "/"),
]
with io.open(DOM, "w", encoding="utf-8") as fh:
    subprocess.run(cmd, stdout=fh, stderr=subprocess.DEVNULL, timeout=180)

dom = io.open(DOM, encoding="utf-8", errors="replace").read() if os.path.exists(DOM) else ""
m = re.search(r"<title>(PROBE .*?)</title>", dom, re.S)
print(m.group(1) if m else "no probe result (dom %d chars)" % len(dom))
