"""Ask a page what it measured, on a phone-sized viewport.

Chrome on Windows refuses windows narrower than ~512 px, so the shot is taken at
double size and `--force-device-scale-factor=2` halves the CSS viewport back to
a real phone width.
"""

import io
import os
import re
import subprocess
import sys

CHROME = r"C:\Program Files\Google\Chrome\Application\chrome.exe"
W, H = 390, 844

name = sys.argv[1] if len(sys.argv) > 1 else "crypt-run"
bare = "--bare" in sys.argv
src = os.path.join("games", name + ".html")
text = io.open(src, encoding="utf-8").read()
if bare:
    text = re.sub(r"aspect-ratio\s*:[^;}]*[;]?", "", text)

probe = """
<script>
setTimeout(function(){
  var st=document.querySelector('.stage')||document.getElementById('stage')||document.getElementById('app');
  var cv=document.querySelector('canvas');
  var r=st?st.getBoundingClientRect():{width:0,height:0,left:0,top:0};
  var out={
    inner:[window.innerWidth,window.innerHeight],
    stage:{w:Math.round(r.width),h:Math.round(r.height),left:Math.round(r.left),top:Math.round(r.top)},
    canvas:cv?{attrW:cv.width,attrH:cv.height,rectW:Math.round(cv.getBoundingClientRect().width)}:null
  };
  document.title='PROBE '+JSON.stringify(out);
},1300);
</script>
"""

copy = os.path.join("tools", "_no_ar", name + ("-bare" if bare else "") + "-probe.html")
os.makedirs(os.path.dirname(copy), exist_ok=True)
io.open(copy, "w", encoding="utf-8", newline="\n").write(text.replace("</body>", probe + "</body>"))

dom = os.path.abspath(os.path.join("tools", "_dom_layout.txt"))
if os.path.exists(dom):
    os.remove(dom)

cmd = [
    CHROME, "--headless=old", "--disable-gpu", "--hide-scrollbars",
    f"--window-size={W * 2},{H * 2}", "--force-device-scale-factor=2",
    "--virtual-time-budget=3000", "--dump-dom",
    "--user-data-dir=" + os.path.abspath("tools/_chrome_probe"),
    "file:///" + os.path.abspath(copy).replace(os.sep, "/"),
]
with io.open(dom, "w", encoding="utf-8") as fh:
    subprocess.run(cmd, stdout=fh, stderr=subprocess.DEVNULL, timeout=180)

text = io.open(dom, encoding="utf-8", errors="replace").read() if os.path.exists(dom) else ""
m = re.search(r"<title>(PROBE .*?)</title>", text, re.S)
print(name, "" if bare else "(aspect-ratio kept)")
print(m.group(1) if m else "no probe result (dom %d chars)" % len(text))
