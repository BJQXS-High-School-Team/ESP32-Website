#include "AgentPage.h"

#include "Config.h"
#include "PortalPages.h"
#include "UiKit.h"

namespace AgentPage {
namespace {

const char kHead[] = R"HTML(<!doctype html><html lang=zh-CN><head><meta charset=utf-8>
<title>板内 Agent · IFLYTEK TRACE</title><link rel=icon href='/favicon.svg'>
@@UIHEAD@@
<style>
.agwrap{--card:var(--surface);--fg:var(--text);--acc:var(--accent);--err:var(--bad);--line2:var(--surface-2);max-width:820px;margin:0 auto;padding:2px 0 0;display:flex;flex-direction:column;height:calc(100dvh - 170px);min-height:320px}
.agwrap .aglog{flex:1 1 auto;min-height:0;overflow-y:auto;overscroll-behavior:contain}
.agwrap .turn{margin:0 0 1rem}
.agwrap .who{font-size:.72rem;color:var(--dim);letter-spacing:.06em;text-transform:uppercase}
.agwrap .bubble{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:.7rem .85rem;white-space:pre-wrap;word-break:break-word}
.agwrap .me .bubble{background:color-mix(in srgb,var(--accent) 8%,transparent);border-color:var(--line)}
.agwrap .tool{margin:.45rem 0;border:1px solid color-mix(in srgb,var(--ok) 30%,var(--line));background:color-mix(in srgb,var(--ok) 7%,var(--surface));border-radius:8px}
.agwrap .tool summary{cursor:pointer;padding:.45rem .7rem;font:12px/1.5 ui-monospace,SFMono-Regular,Consolas,monospace;color:var(--acc)}
.agwrap .tool pre{margin:0;padding:0 .7rem .6rem;white-space:pre-wrap;word-break:break-all;font:12px/1.55 ui-monospace,SFMono-Regular,Consolas,monospace;color:var(--text);max-height:220px;overflow:auto}
.agwrap .err{color:var(--err);border-color:color-mix(in srgb,var(--bad) 35%,var(--line));background:color-mix(in srgb,var(--bad) 12%,transparent)}
.agwrap .step{color:var(--warn);font-size:.75rem;margin:.2rem 0 .4rem}
.agwrap .think{margin:.35rem 0 .5rem}
.agwrap .think summary{color:var(--dim)}
.agwrap .think pre{color:var(--dim);max-height:220px}
.agwrap .tick{display:flex;gap:.4rem;align-items:baseline;margin:.15rem 0 .45rem;font-size:12px;color:var(--dim);min-height:1.1em}
.agwrap .tick em{flex:none;font-style:normal;color:var(--faint)}
.agwrap .tick span{white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.agwrap .ans p{margin:.45rem 0}
.agwrap .ans p:first-child{margin-top:0}
.agwrap .ans .h1,.agwrap .ans .h2,.agwrap .ans .h3,.agwrap .ans .h4{font-weight:600;color:var(--text);margin:.7rem 0 .3rem}
.agwrap .ans .h1{font-size:1.05rem}
.agwrap .ans .h2{font-size:.98rem}
.agwrap .ans ul,.agwrap .ans ol{margin:.4rem 0 .4rem 1.15rem;padding:0}
.agwrap .ans li{margin:.15rem 0}
.agwrap .ans a{color:var(--acc)}
.agwrap .ans code{background:var(--surface-2);border:1px solid var(--line);border-radius:5px;padding:0 4px;font:12.5px/1.5 ui-monospace,Consolas,monospace}
.agwrap .ans pre{background:var(--bg);border:1px solid var(--line);border-radius:8px;padding:.55rem .65rem;overflow:auto;margin:.5rem 0}
.agwrap .ans pre code{background:none;border:0;padding:0}
.agwrap .ans strong{color:var(--text)}
.agwrap .hint{max-width:520px;margin:min(14vh,84px) auto 0;text-align:center;color:var(--faint);font-size:.85rem;line-height:1.9}
.agwrap .hint b{color:var(--dim);font-weight:600}
.agwrap .banner{position:sticky;top:0;z-index:5;margin:0 0 10px;padding:7px 10px;border-radius:9px;background:var(--surface-2);border:1px solid var(--line);color:var(--dim);font-size:12px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.agwrap .caret{display:inline-block;width:.5em;height:1em;background:var(--acc);vertical-align:-.12em;animation:blink 1s steps(2) infinite;margin-left:2px}
@keyframes blink{50%{opacity:0}}
/* 矮视口（笔记本横屏、平板分屏）留不出 14vh，空态别把自己顶到屏幕外 */
@media (max-height:640px){.agwrap .hint{margin:6px auto 0;line-height:1.7}}
.agwrap footer{position:sticky;bottom:0;z-index:6;background:var(--surface);border-top:1px solid var(--line);padding:.7rem 1rem .9rem}
.agwrap form{max-width:820px;margin:0 auto;display:flex;flex-wrap:wrap;gap:.5rem;align-items:flex-end}
.agwrap textarea{flex:1 1 100%;min-height:64px;max-height:150px;resize:vertical;background:var(--card);color:var(--fg);border:1px solid var(--line);border-radius:10px;padding:.6rem .7rem;font:inherit}
.agwrap button{background:var(--acc);color:var(--accent-ink);border:0;border-radius:10px;padding:.6rem 1rem;font:inherit;font-weight:600;cursor:pointer;white-space:nowrap}
.agwrap button:disabled{opacity:.45;cursor:default}
.agwrap button.ghost{background:var(--surface-2);color:var(--fg);border:1px solid var(--line);font-weight:500;padding:.5rem .8rem}
.agwrap button.danger.armed{background:var(--err);color:var(--text);border-color:var(--err)}
.agwrap label.pick{background:var(--surface-2);color:var(--fg);border:1px solid var(--line);border-radius:10px;padding:.5rem .8rem;font:inherit;cursor:pointer;white-space:nowrap}
.agwrap .chips{max-width:820px;margin:.5rem auto 0;display:flex;gap:.4rem;flex-wrap:wrap}
.agwrap .chip{background:var(--surface-2);border:1px solid var(--line);color:var(--dim);border-radius:999px;padding:.2rem .65rem;font-size:.78rem;cursor:pointer}
.agwrap .chip:hover{color:var(--fg);border-color:var(--accent)}
.agwrap .meta{max-width:820px;margin:.45rem auto 0;color:var(--dim);font-size:.72rem;display:flex;gap:.9rem;flex-wrap:wrap}
</style></head><body>@@SHELL@@<div class=agwrap>)HTML";

const char kBody[] =
    "<div id=log class=aglog><div class=hint id=hint>问一句，板子会先用工具看真实数据再回答；<br><b>它只能看到自己</b>：堆、屏幕、抓包、已发布的页面。"
    "<br>不限步数：它一直做，直到不再要工具、撞上内存门槛，或者你按<b>停止</b>。"
    "<br>做页面：写完的页面会<b>自动同步到服务器</b>（断电不丢），改已有的会先读回来再整篇重写。"
    "</div></div><footer><form id=f>"
    "<textarea id=q rows=1 placeholder='让板子做点事，例如：做个状态页发布到 /p/status'></textarea>"
    "<label id=picBtn class=pick title='发一张图给模型看，浏览器会先缩到 768 像素'>图片"
    "<input id=pic type=file accept='image/*' hidden></label>"
    "<button id=send type=submit>发送</button>"
    "<button id=pause class='ghost' type=button disabled title='在下一步之前挂住；上游正在生成的那一段会先收完'>暂停</button>"
    "<button id=stop class='ghost danger' type=button disabled title='立刻停：断开这一轮的流，板子这一步结束就收工'>停止</button>"
    "<button id=wipe class='ghost' type=button title='清掉板子上存的那轮对话，所有客户端一起清'>清空</button>"
    "</form>"
    "<div class=chips>"
    "<span class=chip>板上现在什么状态？</span>"
    "<span class=chip>最近抓到了哪些请求？</span>"
    "<span class=chip>做个深色状态页发布到 /p/status</span>"
    "<span class=chip>在屏幕上显示一句 hello</span>"
    "</div><div class=meta id=meta></div></footer>";

const char kScript[] =
    // The declarative-UI runtime is shared with /ai; if it fails to load, the
    // page still works because every caller checks window.UIRender first.
    "<script src=\"/ui.js\"></script>"
    "<script>(function(){"
    "var log=document.getElementById('log'),f=document.getElementById('f'),"
    "q=document.getElementById('q'),btn=document.getElementById('send'),"
    "pauseBtn=document.getElementById('pause'),stopBtn=document.getElementById('stop'),"
    "meta=document.getElementById('meta'),busy=false,ctl=null,paused=false;"
    "var pic=document.getElementById('pic'),picBtn=document.getElementById('picBtn'),hasImage=false;"
    // turns is what the board gets as context on the next question: the user's
    // words and the agent's final answer, nothing else (tool traffic would
    // bloat every later request).
    "var turns=[];"
    "var banner=el('div','banner');banner.style.display='none';"
    "log.appendChild(banner);"
    "function renderTurns(msgs){var hint=document.getElementById('hint');"
    "if(hint)hint.remove();"
    "msgs.forEach(function(m){var bb=bubble(m.role==='user'?'me':'bot');"
    "if(m.role==='user'){bb.body.textContent=m.content||''}"
    "else{bb.body.appendChild(md(m.content||''))}"
    "turns.push({role:m.role,content:(m.content||'').slice(0,4000)})});"
    "if(turns.length>16)turns.splice(0,turns.length-16)}"
    "var sid=(function(){try{var v=sessionStorage.getItem('agent-sid');"
    "if(!v){v='s'+Math.random().toString(36).slice(2,10);sessionStorage.setItem('agent-sid',v)}"
    "return v}catch(e){return 'main'}})();"
    "function qs(extra){return '?s='+encodeURIComponent(sid)+(extra||'')}"
    "var rendered=false;"
    "function refreshState(first){"
    "fetch('/api/agent/state'+qs(),{cache:'no-store'}).then(function(r){return r.json()})"
    ".then(function(st){"
    "if(first&&!rendered){rendered=true;"
    "if(st.messages&&st.messages.length)renderTurns(st.messages)}"
    "if(st.running){banner.style.display='';"
    "var p=(st.prompt||'').replace(/\\s+/g,' ');"
    "if(p.length>70)p=p.slice(0,70)+'…';"
    "var l=(st.live||'').replace(/\\s+/g,' ');"
    "banner.textContent='板子正在跑：'+p+' · 第 '+st.step+' 步'+(l?' · '+l.slice(-50):'')}"
    "else{banner.style.display='none'}}).catch(function(){})}"
    "function el(t,c,x){var n=document.createElement(t);if(c)n.className=c;"
    "if(x!=null)n.textContent=x;return n}"
    "function bubble(who){var d=el('div','turn '+who);"
    "d.appendChild(el('div','who',who==='me'?'你':'agent'));"
    "var b=el('div','bubble');d.appendChild(b);log.appendChild(d);"
    "return {box:d,body:b}}"
    "function scroll(){window.scrollTo(0,document.body.scrollHeight)}"
    "function setBusy(v){busy=v;btn.disabled=v;"
    "pauseBtn.disabled=!v;stopBtn.disabled=!v;btn.textContent=v?'运行中…':'发送';"
    "if(!v){pauseBtn.textContent='暂停';paused=false;ctl=null}}"
    "function thinkCard(){var d=el('div','tick');"
    "d.appendChild(el('em',null,'思考'));"
    "var tail=el('span',null,'…');d.appendChild(tail);"
    "return {box:d,tail:tail}}"
    "function toolCard(text){var d=el('details','tool');"
    "var head=text.length>90?text.slice(0,90)+'…':text;"
    "d.appendChild(el('summary',null,head));"
    "var pre=el('pre',null,text);d.appendChild(pre);return d}"
    "function mdInline(t,p){var re=/(\\*\\*[^*]+\\*\\*|`[^`]+`|\\[[^\\]]+\\]\\([^)]+\\))/g,last=0,m;"
    "while((m=re.exec(t))){"
    "if(m.index>last)p.appendChild(document.createTextNode(t.slice(last,m.index)));"
    "var k=m[0];"
    "if(k.slice(0,2)==='**'){p.appendChild(el('strong',null,k.slice(2,-2)))}"
    "else if(k.charAt(0)==='`'){p.appendChild(el('code',null,k.slice(1,-1)))}"
    "else{var mid=k.indexOf('](');var a=el('a');a.textContent=k.slice(1,mid);"
    "a.href=k.slice(mid+2,-1);a.target='_blank';a.rel='noreferrer';p.appendChild(a)}"
    "last=re.lastIndex}"
    "if(last<t.length)p.appendChild(document.createTextNode(t.slice(last)))}"
    "function md(text){var frag=document.createDocumentFragment();"
    "var parts=text.split(/```/);"
    "parts.forEach(function(part,i){"
    "if(i%2===1){var fence=/^([A-Za-z0-9_-]*)\\n/.exec(part);"
    "var lang=fence?fence[1]:'';var body=fence?part.slice(fence[0].length):part;"
    "if(lang==='ui'&&window.UIRender){var ubox=el('div','ui-doc');"
    "var uwhy=mountUi(ubox,body);"
    "if(!uwhy){frag.appendChild(ubox);return;}"
    "var upre=el('pre');upre.appendChild(el('code',null,body));frag.appendChild(upre);"
    "var unote=el('div',null,'UI 没能渲染：'+uwhy);"
    "unote.style.cssText='font-size:12px;color:#d29922;margin:2px 0 8px';"
    "frag.appendChild(unote);return}"
    "var pre=el('pre');"
    "pre.appendChild(el('code',null,body));"
    "frag.appendChild(pre);return}"
    "part.split(/\\n{2,}/).forEach(function(block){"
    "if(!block.trim())return;var lines=block.split('\\n');"
    "var isList=lines.every(function(l){return /^\\s*([-*+]|\\d+\\.)\\s+/.test(l)});"
    "if(isList){var ordered=/^\\s*\\d+\\./.test(lines[0]);"
    "var list=el(ordered?'ol':'ul');"
    "lines.forEach(function(l){var li=el('li');"
    "mdInline(l.replace(/^\\s*([-*+]|\\d+\\.)\\s+/,''),li);list.appendChild(li)});"
    "frag.appendChild(list);return}"
    "var h=/^(#{1,4})\\s+/.exec(block);"
    "if(h){var hd=el('div','h'+h[1].length);mdInline(block.slice(h[0].length),hd);"
    "frag.appendChild(hd);return}"
    "var p=el('p');mdInline(lines.join('\\n'),p);frag.appendChild(p)});"
    "});return frag}"
    // 4.4: a rendered panel is live here too. Controls keep state across a
    // repaint and across a page reload; an action comes back as the next prompt,
    // which is the only way a button inside an answer can mean anything.
    "function uiHash(t){var h=5381;for(var i=0;i<t.length;i++)h=((h*33)^t.charCodeAt(i))>>>0;"
    "return h.toString(36)}"
    "function mountUi(box,body){var doc;try{doc=JSON.parse(body)}"
    "catch(e){return '这段 UI 不是合法 JSON：'+((e&&e.message)||'解析失败')}"
    "var key='uir:'+sid+':'+uiHash(body),saved={};"
    "try{saved=JSON.parse(localStorage.getItem(key)||'{}')||{}}catch(e){saved={}}"
    "var c=window.UIRender.mount(doc,box,saved);if(c.error)return c.error;"
    "c.onSet=function(st){try{localStorage.setItem(key,JSON.stringify(st))}catch(e){}};"
    "box.addEventListener('uir-action',function(ev){var d=(ev&&ev.detail)||{};"
    "if(d.action)send(String(d.action))});"
    "box.addEventListener('uir-submit',function(ev){var d=(ev&&ev.detail)||{},st={};"
    "for(var k in c.state){if(Object.prototype.hasOwnProperty.call(c.state,k))st[k]=c.state[k]}"
    "send((d.action?String(d.action):'表单提交')+'：'+JSON.stringify(st))});"
    "return null}"
    "function send(prompt){"
    "if(busy||!prompt.trim())return;"
    "var hint=document.getElementById('hint');if(hint)hint.remove();"
    "var me=bubble('me');me.body.textContent=prompt.trim();"
    // Earlier turns are handed back so "那它呢 / 继续" has something to point at;
    // the board splices the tail of this list in front of the new question.
    "var history=turns.slice(-8);"
    "var out=bubble('bot'),body=out.body,ans='',thinkText='',think=null,queueLine=null,"
    "caret=el('span','caret'),txt=el('div','ans');body.appendChild(txt);body.appendChild(caret);"
    "ctl=('AbortController' in window)?new AbortController():null;"
    "setBusy(true);scroll();"
    "fetch('/api/agent',{method:'POST',headers:{'Content-Type':'application/json'},"
    "body:JSON.stringify({prompt:prompt.trim(),history:history,image:hasImage,session:sid}),cache:'no-store',"
    "signal:ctl?ctl.signal:undefined})"
    ".then(function(r){if(!r.ok||!r.body){return r.text().then(function(t){"
    "throw new Error('HTTP '+r.status+' '+t.slice(0,140))})}"
    "var rd=r.body.getReader(),dec=new TextDecoder(),tail='';"
    "function pump(){return rd.read().then(function(res){"
    "if(res.done){done();return}"
    "tail+=dec.decode(res.value,{stream:true});var i;"
    "while((i=tail.indexOf('\\n\\n'))>=0){"
    "var raw=tail.slice(0,i);tail=tail.slice(i+2);"
    "raw.split('\\n').forEach(function(line){"
    "if(line.indexOf('data:')!==0)return;"
    "var p=line.slice(5).trim();if(!p)return;var ev;"
    "try{ev=JSON.parse(p)}catch(e){return}"
    // Another device is talking to the board: this request waits in line, and
    // the line position is a normal frame so the page can show it.
    "if(ev.t==='queue'){if(!queueLine){queueLine=el('div','step','');out.box.insertBefore(queueLine,body)}"
    "queueLine.textContent=ev.d||'排队中'}"
    "else{if(queueLine){queueLine.remove();queueLine=null}"
    "if(ev.t==='text'){if(think&&think.box.parentNode){think.box.style.display='none';think=null}"
    "ans+=ev.d||'';txt.textContent='';txt.appendChild(md(ans));body.appendChild(caret)}"
    "else if(ev.t==='think'){if(!think){think=thinkCard();body.insertBefore(think.box,txt)}"
    // Keep only the tail: the ticker shows the last words, and the runaway
    // reasoning never piles up in the DOM (a reasoner step used to add 30+ cards).
    "thinkText=(thinkText+(ev.d||'')).slice(-600);"
    "var t=thinkText.replace(/\\s+/g,' ').trim();"
    "if(t.length>60){t='…'+t.slice(-60);var cut=t.indexOf(' ');if(cut>0&&cut<14)t='…'+t.slice(cut+1)}"
    "think.tail.textContent=t;think.tail.title=thinkText.slice(-400)}"
    "else if(ev.t==='tool'){body.insertBefore(toolCard(ev.d||''),txt)}"
    "else if(ev.t==='step'){var s=el('div','step','第 '+ev.d+' 步');"
    "out.box.insertBefore(s,body)}"
    "else if(ev.t==='err'){var e=el('div','bubble err','出错了：'+ev.d);body.appendChild(e)}"
    "else if(ev.t==='end'){done()}}"
    "scroll()})}return pump()})}return pump()})"
    ".catch(function(e){"
    "if(e&&e.name==='AbortError'){if(caret.parentNode)caret.remove();"
    "body.appendChild(el('div','step','已停止'));done();return}"
    "body.textContent='';body.appendChild(el('div','bubble err',"
    "String(e.message||e).slice(0,300)));done()});"
    "function done(){if(caret.parentNode)caret.remove();setBusy(false);scroll();"
    "if(ans&&ans.trim()){turns.push({role:'user',content:prompt.trim()});"
    "turns.push({role:'assistant',content:ans.slice(0,4000)});"
    "if(turns.length>16)turns.splice(0,turns.length-16)}}}"
    "pauseBtn.addEventListener('click',function(){"
    "if(!busy)return;paused=!paused;pauseBtn.textContent=paused?'继续':'暂停';"
    "fetch('/api/agent/pause'+qs(),{method:'POST',cache:'no-store',"
    "headers:{'Content-Type':'application/json'},"
    "body:JSON.stringify({on:paused})}).catch(function(){})});"
    "stopBtn.addEventListener('click',function(){"
    "if(!busy)return;if(ctl){try{ctl.abort()}catch(e){}}"
    "fetch('/api/agent/stop'+qs(),{method:'POST',cache:'no-store'}).catch(function(){})});"
        "pic.addEventListener('change',function(){"
    "var file=pic.files&&pic.files[0];if(!file)return;picBtn.textContent='读图…';"
    "var img=new Image(),url=URL.createObjectURL(file);"
    "img.onload=function(){var max=768,w=img.naturalWidth,h=img.naturalHeight,"
    "s=Math.min(1,max/Math.max(w,h)),cv=document.createElement('canvas');"
    "cv.width=Math.max(1,Math.round(w*s));cv.height=Math.max(1,Math.round(h*s));"
    "cv.getContext('2d').drawImage(img,0,0,cv.width,cv.height);URL.revokeObjectURL(url);"
    "cv.toBlob(function(b){if(!b){picBtn.textContent='图片';return}"
    "picBtn.textContent='上传中…';"
    "fetch('/api/image',{method:'POST',headers:{'Content-Type':'image/jpeg'},"
    "body:b,cache:'no-store'}).then(function(r){return r.json()}).then(function(j){"
    "if(!j.ok)throw new Error(j.message||'上传失败');"
    "hasImage=true;picBtn.textContent='图片 '+Math.round(j.bytes/1024)+'K'})"
    ".catch(function(e){hasImage=false;picBtn.textContent='图片';alert(String(e.message||e))})"
    ".then(function(){pic.value=''})},'image/jpeg',0.72)};"
    "img.onerror=function(){URL.revokeObjectURL(url);picBtn.textContent='图片'};"
    "img.src=url});"
"f.addEventListener('submit',function(e){e.preventDefault();"
    "var t=q.value;q.value='';send(t)});"
    "q.addEventListener('keydown',function(e){"
    "if(e.key==='Enter'&&!e.shiftKey){e.preventDefault();f.requestSubmit()}});"
    "Array.prototype.forEach.call(document.querySelectorAll('.chip'),function(c){"
    "c.addEventListener('click',function(){q.value=c.textContent;q.focus()})});"
    "fetch('/api/status',{cache:'no-store'}).then(function(r){return r.json()})"
    ".then(function(s){var p=(s.captures||{}),a=s.ai||{};"
    "meta.textContent='heap '+Math.round((s.heap&&s.heap.free||0)/1024)+' KB · 抓包 "
    "'+((p.dns||0)+(p.tls||0)+(p.http||0))+' 条 · 模型 '+(a.model||'-')"
    "+' · key '+(a.ready?'已装':'缺失')}).catch(function(){});"
    "el('wipe').onclick=function(){if(!confirm('清掉板子上这轮对话？所有客户端都会清空'))return;"
    "fetch('/api/agent/reset'+qs(),{method:'POST'}).then(function(){log.querySelectorAll('.turn,.bubble,.say').forEach(function(n){n.remove()});"
    "turns=[];refreshState(false)}).catch(function(){})};"
    "refreshState(true);"
    // The run's progress arrives on its own SSE stream (/api/agent), so the timer
    // here was only ever watching for another client's turns and for the run
    // ending. An event does that job the moment it happens.
    "if(window.EventSource){var es=new EventSource('/api/events');"
    "es.addEventListener('agent',function(){refreshState(false)});"
    "es.addEventListener('restart',function(){refreshState(true)});"
    "}else{setInterval(function(){refreshState(false)},3000)}"
    "q.focus()})();</script></div></main></div></div>"
    "<script src=\"/shell.js\"></script></body></html>";

}  // namespace

String html(const String& apIp, const String& apSsid) {
  String out;
  out.reserve(sizeof(kHead) + sizeof(kBody) + sizeof(kScript) + 4800);
  out += kHead;
  out += kBody;
  out += kScript;
  out.replace("@@UIHEAD@@", UiKit::head());
  out.replace("@@SHELL@@", UiKit::shell("/agent", "板内 Agent",
                                        "ESP32-S3 · 工具调用循环", ""));
  (void)apIp;
  (void)apSsid;
  return out;
}

}  // namespace AgentPage
