#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""Render UI documents in a real browser.

`tools/ui_render_test.js` drives the runtime inside a hand-written fake DOM: it
proves the caps fire and that no model text becomes markup, but it cannot prove
that a real browser ends up with real elements, real input values, or a canvas
that is actually attached. That gap is exactly what ROADMAP 4.2 / 4.4 still
list as "未在真实浏览器里看过", so this tool closes it against the board.

What it does: opens the board's own `/login` page in headless Chrome, fetches
`/ui.js` from the board (the same bytes a phone gets), runs it in the page, then
mounts a handful of documents and inspects `document`.

    python -X utf8 tools/ui_browser_check.py
    python -X utf8 tools/ui_browser_check.py --board 192.168.1.63 --keep

Exit code 0 means every check passed. Failures print the check name and what was
seen, so a broken renderer says which part broke.
"""
import argparse
import asyncio
import json
import urllib.request
import os
import pathlib
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from pages_browser_check import (  # noqa: E402  (path set above)
    DevTools, free_port, new_target, start_chrome, wait_for_devtools,
)

DEFAULT_BOARD = "192.168.1.63"

# One script, one round trip: the page does the work and hands back a list of
# [name, ok, detail]. Keeping the battery in the page avoids a CDP call per
# assertion, which over the C5 pipe costs a third of a second each.
BATTERY = r"""
(async () => {
  const out = [];
  const add = (name, ok, detail) => out.push([name, !!ok, String(detail == null ? '' : detail)]);
  const src = await (await fetch('/ui.js', {cache: 'no-store'})).text();
  (0, eval)(src);
  const U = window.UIRender;
  add('runtime loads', U && U.version === 1, U && U.version);
  const caps = U.caps ? U.caps() : {};
  add('caps sane', caps.nodes > 0 && caps.depth > 0, JSON.stringify(caps));

  const doc = (root, extra) => Object.assign({v: 1, title: 't', root}, extra || {});
  const host = () => {
    const d = document.createElement('div');
    document.body.appendChild(d);
    return d;
  };
  const txt = (el) => (el ? el.textContent : '');

  // --- a plain document becomes real elements -------------------------
  let h = host();
  let why = U.render(doc({t: 'card', children: [
    {t: 'text', props: {text: '真实浏览器'}},
    {t: 'metric', props: {label: 'CPU', value: '12%'}},
  ]}), h);
  add('card renders', !why && h.querySelectorAll('*').length >= 3,
    why || (h.querySelectorAll('*').length + ' nodes'));
  add('text is in the DOM', txt(h).indexOf('真实浏览器') >= 0, txt(h).slice(0, 40));
  add('metric value is in the DOM', txt(h).indexOf('12%') >= 0, txt(h).slice(0, 60));

  // --- refusals still refuse ------------------------------------------
  h = host();
  why = U.render({root: {t: 'text', props: {text: 'x'}}}, h);
  add('missing v is refused', !!why && /schema/.test(why), why);
  h = host();
  // An unknown component is not a refusal: it degrades to a node that names it,
  // so the model's intent survives into the fallback.
  U.render(doc({t: 'carousel', props: {x: 'a'}}), h);
  add('unknown component is named', /未支持的组件/.test(txt(h)) && /carousel/.test(txt(h)),
    txt(h).slice(0, 40));

  // --- 4.4: binding reads state, set() repaints -----------------------
  h = host();
  const ctl = U.mount(doc({t: 'column', children: [
    {t: 'progress', props: {label: '音量', value: {bind: 'volume'}, max: 100}},
  ]}), h, {volume: 42});
  add('bind shows the state value', txt(h).indexOf('42') >= 0, txt(h).slice(0, 40));
  ctl.set('volume', 77);
  add('set repaints the bound control', txt(h).indexOf('77') >= 0, txt(h).slice(0, 40));
  add('set writes the state back', ctl.state.volume === 77, JSON.stringify(ctl.state));

  // --- 4.4: a control writes state and reports it once ----------------
  h = host();
  let sets = 0;
  let last = null;
  const form = U.mount(doc({t: 'form', children: [
    {t: 'slider', props: {label: '温度', value: {bind: 'temp'}, bind: 'temp'}},
  ]}), h, {temp: 20});
  form.onSet = (state, name, value) => { sets++; last = [name, value]; };
  const input = h.querySelector('input');
  add('slider becomes an input', !!input, input ? input.type : 'none');
  if (input) {
    input.value = '31';
    input.dispatchEvent(new Event('input', {bubbles: true}));
    input.dispatchEvent(new Event('change', {bubbles: true}));
  }
  add('control writes state', Number(form.state.temp) === 31, JSON.stringify(form.state));
  add('onSet fires', sets >= 1, 'sets=' + sets + ' last=' + JSON.stringify(last));

  // --- 4.3: when follows state ----------------------------------------
  h = host();
  const cond = U.mount(doc({t: 'column', children: [
    {t: 'text', props: {text: '条件是假的'}, when: 'state.n > 5'},
  ]}), h, {n: 0});
  add('when false hides', txt(h).indexOf('条件是假的') < 0, txt(h).slice(0, 30));
  cond.set('n', 9);
  add('when true shows after set', txt(h).indexOf('条件是假的') >= 0, txt(h).slice(0, 30));

  // --- 4.3: the expression evaluator refuses code ---------------------
  const okExpr = U.evalExpr('state.a > 1', {a: 2});
  add('comparison evaluates', okExpr.ok === true && okExpr.value === true, JSON.stringify(okExpr));
  // The grammar carries no arithmetic on purpose: a condition is a question, not
  // a computation, so `+` is refused instead of silently parsed.
  const plusExpr = U.evalExpr('state.a + 1', {a: 1});
  add('arithmetic is refused', plusExpr.ok === false, JSON.stringify(plusExpr));
  const badExpr = U.evalExpr('alert(1)');
  add('alert(1) does not evaluate', badExpr.ok === false,
    JSON.stringify(badExpr) + ' ' + String(badExpr.why));

  // --- 4.5: the chart is a real canvas and takes points ---------------
  h = host();
  // ctl.chart(sel) compares sel with node.id, so the id sits beside props.
  const charted = U.mount(doc({t: 'chart', id: 'cpu', props: {label: 'CPU'}}), h);
  const canvas = h.querySelector('canvas');
  add('chart becomes a canvas', !!canvas, canvas ? canvas.tagName : 'none');
  const c = charted.chart ? charted.chart('cpu') : null;
  if (c) {
    const before = c.size().points;
    c.push(11); c.push(12); c.push(13);
    const size = c.size();
    add('chart accepts points', size.points === before + 3,
      before + ' -> ' + size.points + ' in a ' + size.w + 'x' + size.h);
    add('chart stops redrawing at the cap', size.points <= 2000, size.points);
  } else {
    add('chart handle exists', false, 'no ctl.chart()');
  }

  // --- model text can never become markup ----------------------------
  h = host();
  U.render(doc({t: 'text', props: {text: '<img src=x onerror=alert(1)>'}}), h);
  add('markup in text stays text', h.querySelectorAll('img').length === 0 && txt(h).indexOf('<img') >= 0,
    txt(h).slice(0, 40));

  // --- fromText reports bad JSON --------------------------------------
  h = host();
  const bad = U.fromText('{oops', h);
  add('bad JSON is reported', !!bad && /JSON/.test(bad), bad);

  return out;
})()
"""


# The same document on both chat pages. 4.4's open question was "does one schema
# render identically on /ai and /agent" - the two pages each had their own copy of
# the mounting glue, so the honest answer was "looks the same, nobody checked".
# Now both call /ui.js's UIPage.mount, and this battery holds them to it: the same
# document must produce the same DOM signature, and an action must come back as a
# message on both.
PARITY = r"""
(async function(){
  var out=[];
  function push(n,ok,d){out.push([n,!!ok,String(d==null?'':d)]);}
  // /ui.js is a separate request; on a slow boot the page can be visible before
  // it arrives. Waiting here is the difference between "the page is broken" and
  // "we looked too early".
  for(var i=0;i<100&&!window.UIPage;i++){
    await new Promise(function(r){setTimeout(r,100);});
  }
  var form={v:1,root:{t:'form',props:{submit:'保存'},children:[
    {t:'slider',props:{value:{bind:'level'},min:0,max:10}},
    {t:'input',props:{value:{bind:'name'},label:'名字'}},
    {t:'text',props:{text:{bind:'label'}}},
    {t:'checkbox',props:{value:{bind:'on'},label:'开关'}}
  ]}};
  var body=JSON.stringify(form);
  // Both pages share one origin, so a value written by the previous page's run is
  // still there. Start clean, otherwise the second page "differs" only because the
  // first one saved a state - which is the point of the next check, not this one.
  var key='uir:parity:'+window.UIPage.hash(body);
  try{ localStorage.removeItem(key); }catch(e){}
  push('shared UIPage is on this page', !!(window.UIPage&&typeof window.UIPage.mount==='function'),
       'UIPage.mount');
  var sent=[];
  var box=document.createElement('div');
  document.body.appendChild(box);
  // The page-local bridge (mountUi) is inside the page's IIFE, so what is checked
  // here is the thing it calls: one implementation, the same on both pages.
  var why=window.UIPage.mount(box,body,{session:'parity',send:function(t){sent.push(String(t));}});
  push('a valid document mounts', why===null, why);
  var sig=[];
  (function walk(n){
    for(var i=0;i<n.childNodes.length;i++){
      var c=n.childNodes[i];
      if(c.nodeType===1){
        sig.push(c.tagName+'.'+(c.className||'')+(c.value!=null&&c.value!==''?('='+c.value):''));
        walk(c);
      }else if(c.nodeType===3&&String(c.nodeValue||'').trim()){
        sig.push('#'+String(c.nodeValue).trim());
      }
    }
  })(box);
  push('the panel is not empty', sig.length>0, sig.length+' node(s)');
  box.dispatchEvent(new CustomEvent('uir-action',{detail:{action:'按一下'}}));
  push('an action becomes a message', sent.length===1&&sent[0]==='按一下', sent.join('|'));
  box.dispatchEvent(new CustomEvent('uir-submit',{detail:{}}));
  push('a submit carries a state snapshot', sent.length===2&&/^表单提交：\{/.test(sent[1]||''),
       sent[1]);
  // Moving a bound control writes the state back under uir:<session>:<hash>.
  var range=null,all=box.querySelectorAll('input');
  for(var i=0;i<all.length;i++){ if(String(all[i].type)==='range') range=all[i]; }
  if(range){
    range.value='6';
    range.dispatchEvent(new Event('input',{bubbles:true}));
  }
  var saved=null;
  try{ saved=localStorage.getItem(key); }catch(e){ saved='x'; }
  push('moving a control persists the panel state', saved!==null&&/\"level\":6/.test(String(saved)),
       String(saved));
  return {rows:out, sig:sig.join(';')};
})()
"""



# docs/UI-SCHEMA.md item 5: the two chat pages each carry a small markdown renderer,
# and nobody ever compared them. They had already drifted - /agent knew `#` headings,
# /ai did not, so the same answer looked different on the two pages. Both now expose
# their renderer on window (AiMarkdown / AgentMarkdown) so this can call them without
# spending a model turn, and the check compares the two resulting trees node by node.
MARKDOWN = r"""
(function(){
  var out=[];
  function push(n,ok,d){out.push([n,!!ok,String(d==null?'':d)]);}
  var hook=window.location.pathname==='/ai'?window.AiMarkdown:window.AgentMarkdown;
  var name=window.location.pathname==='/ai'?'AiMarkdown':'AgentMarkdown';
  push('the page exposes '+name, typeof hook==='function', typeof hook);
  if(typeof hook!=='function') return {rows:out,sig:''};
  var src='## 小标题\n### 三级\n\n- 一\n- **二** 有 `x`\n\n正文 **粗** 与 `代码` 结束\n\n```\n逐行打印\n```\n';
  var box=document.createElement('div');
  hook(box,src);
  function text(sel){var n=box.querySelector(sel);return n?String(n.textContent||'').trim():null;}
  push('a heading becomes a heading', text('.h2')==='小标题', text('.h2'));
  push('the heading level is kept', text('.h3')==='三级', text('.h3'));
  var strongs=[],all=box.querySelectorAll('strong');
  for(var i=0;i<all.length;i++) strongs.push(String(all[i].textContent||'').trim());
  var code=text('code');
  push('bold survives', strongs.indexOf('粗')>=0&&strongs.indexOf('二')>=0, strongs.join('|'));
  push('inline code survives', code==='代码'||code==='x', code);
  var pre=box.querySelector('pre');
  push('a fence becomes a pre', !!pre&&/逐行打印/.test(String(pre.textContent||'')),
       pre?String(pre.textContent||'').trim().slice(0,24):'no pre');
  var li=box.querySelectorAll('li');
  push('a list keeps its items', li.length===2, li.length+' item(s)');
  // Node-by-node, tags and text only: the two pages style answers differently on
  // purpose, so class names are compared only where they carry meaning (headings).
  var sig=[];
  (function walk(n){
    for(var i=0;i<n.childNodes.length;i++){
      var c=n.childNodes[i];
      if(c.nodeType===1){
        var cls=String(c.className||'');
        sig.push(c.tagName+(/^h[1-4]$/.test(cls)?('.'+cls):''));
        walk(c);
      }else if(c.nodeType===3&&String(c.nodeValue||'').trim()){
        sig.push('#'+String(c.nodeValue).trim());
      }
    }
  })(box);
  return {rows:out, sig:sig.join(';')};
})()
"""

def login(board, user="admin", password="iflytek2026"):
    """Return the session cookie the asset routes need."""
    body = json.dumps({"user": user, "pass": password}).encode("utf-8")
    req = urllib.request.Request("http://%s/api/login" % board, data=body,
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=15) as r:
        cookie = r.getheader("Set-Cookie") or ""
    for part in cookie.split(";"):
        part = part.strip()
        if part.startswith("sid="):
            return part[4:]
    raise RuntimeError("login gave no sid cookie: %r" % cookie[:80])


async def run(board, profile_dir):
    profile = pathlib.Path(tempfile.mkdtemp(prefix="uidom-", dir=profile_dir))
    port = free_port()
    proc = start_chrome(port, profile)
    try:
        wait_for_devtools(port)
        target = new_target(port)
        import websockets  # imported late: --help should not need the wheel
        async with websockets.connect(target["webSocketDebuggerUrl"],
                                      max_size=1 << 24) as ws:
            dev = DevTools(ws)
            await dev.call("Page.enable")
            await dev.call("Runtime.enable")
            await dev.call("Emulation.setDeviceMetricsOverride", width=390, height=844,
                           deviceScaleFactor=2, mobile=True)
            sid = login(board)
            await dev.call("Network.enable")
            await dev.call("Network.setCookie", name="sid", value=sid,
                           domain=board, path="/", httpOnly=True)
            await dev.call("Page.navigate", url="http://%s/login" % board)
            await dev.drain(2.5)
            res = await dev.call("Runtime.evaluate", expression=BATTERY,
                                 returnByValue=True, awaitPromise=True)
            if res.get("exceptionDetails"):
                raise RuntimeError(json.dumps(res["exceptionDetails"])[:600])
            rows = list(res["result"]["value"])

            # The same document, twice, on the two pages that show answers.
            signatures = {}
            for page in ("/ai", "/agent"):
                await dev.call("Page.navigate", url="http://%s%s" % (board, page))
                await dev.drain(3.0)
                res = await dev.call("Runtime.evaluate", expression=PARITY,
                                     returnByValue=True, awaitPromise=True)
                if res.get("exceptionDetails"):
                    detail = res["exceptionDetails"]
                    real = ((detail.get("exception") or {}).get("description")
                            or detail.get("text") or "")
                    rows.append([page + " parity", False, str(real)[:300]])
                    continue
                got = res["result"]["value"]
                for name, ok, detail in got["rows"]:
                    rows.append(["%s %s" % (page, name), ok, detail])
                signatures[page] = got["sig"]

            # The same markdown answer, twice, through each page's own renderer.
            mdsig = {}
            for page in ("/ai", "/agent"):
                await dev.call("Page.navigate", url="http://%s%s" % (board, page))
                await dev.drain(3.0)
                res = await dev.call("Runtime.evaluate", expression=MARKDOWN,
                                     returnByValue=True, awaitPromise=True)
                if res.get("exceptionDetails"):
                    detail = res["exceptionDetails"]
                    real = ((detail.get("exception") or {}).get("description")
                            or detail.get("text") or "")
                    rows.append([page + " markdown", False, str(real)[:300]])
                    continue
                got = res["result"]["value"]
                for name, ok, detail in got["rows"]:
                    rows.append(["%s %s" % (page, name), ok, detail])
                mdsig[page] = got["sig"]
            if len(mdsig) == 2:
                same = mdsig["/ai"] == mdsig["/agent"]
                detail = ("identical (%d nodes)" % len(mdsig["/ai"].split(";")) if same
                          else "differs:\n  /ai    %s\n  /agent %s"
                               % (mdsig["/ai"][:400], mdsig["/agent"][:400]))
                rows.append(["/ai and /agent render the same markdown identically", same, detail])

            if len(signatures) == 2:
                same = signatures["/ai"] == signatures["/agent"]
                detail = ("identical (%d nodes)" % len(signatures["/ai"].split(";")) if same
                          else "differs:\n  /ai    %s\n  /agent %s"
                               % (signatures["/ai"][:400], signatures["/agent"][:400]))
                rows.append(["/ai and /agent render the same document identically", same, detail])
            return rows
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except Exception:
            proc.kill()
        shutil.rmtree(profile, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", default=os.environ.get("ESP32_HOST", DEFAULT_BOARD),
                    help="board address; a bare IP is fine")
    ap.add_argument("--keep", action="store_true", help="print every check, not only failures")
    args = ap.parse_args()
    board = args.board.replace("http://", "").replace("/", "")

    rows = asyncio.run(run(board, None))
    bad = [r for r in rows if not r[1]]
    for name, ok, detail in rows:
        if args.keep or not ok:
            print("%-4s %-34s %s" % ("ok" if ok else "FAIL", name, detail))
    if bad:
        print("UI BROWSER FAILED (%d of %d checks)" % (len(bad), len(rows)))
        return 1
    print("UI BROWSER OK (%d checks)" % len(rows))
    return 0


if __name__ == "__main__":
    sys.exit(main())
