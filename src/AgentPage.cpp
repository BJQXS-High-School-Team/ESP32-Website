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
.agwrap .askcard{margin:.5rem 0;padding:.6rem .7rem;border-radius:9px;border:1px solid color-mix(in srgb,var(--warn) 45%,var(--line));background:color-mix(in srgb,var(--warn) 9%,var(--surface))}
.agwrap .askcard h4{margin:0 0 .35rem;font-size:12px;font-weight:600;color:var(--warn)}
.agwrap .askcard code{display:block;margin:0 0 .5rem;padding:.35rem .45rem;border-radius:6px;background:var(--bg);border:1px solid var(--line);font:12px/1.5 ui-monospace,Consolas,monospace;color:var(--text);white-space:pre-wrap;word-break:break-all;max-height:120px;overflow:auto}
.agwrap .askcard .row{display:flex;gap:.5rem;align-items:center;flex-wrap:wrap}
.agwrap .askcard button{font:12px/1 inherit;padding:.4rem .8rem;border-radius:7px;border:1px solid var(--line);background:transparent;color:var(--text);cursor:pointer}
.agwrap .askcard button.ok{border-color:color-mix(in srgb,var(--ok) 55%,var(--line));color:var(--ok)}
.agwrap .askcard button.no{border-color:color-mix(in srgb,var(--bad) 55%,var(--line));color:var(--bad)}
.agwrap .askcard button:disabled{opacity:.45;cursor:default}
.agwrap .askcard .why{font-size:12px;color:var(--dim)}
.agwrap .askcard.settled h4{color:var(--dim)}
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
.agwrap .statusbar{display:flex;align-items:center;gap:7px;flex-wrap:wrap;padding:5px 2px 7px;font-size:12px;color:var(--dim);border-bottom:1px solid var(--line);margin:0 0 10px}
.agwrap .statusbar b{color:var(--text);font-variant-numeric:tabular-nums}
.agwrap .statusbar .sep{color:var(--faint)}
.agwrap .dot{width:7px;height:7px;border-radius:50%;background:var(--faint);flex:none}
.agwrap .dot.run{background:var(--accent);box-shadow:0 0 0 3px color-mix(in srgb,var(--accent) 22%,transparent)}
.agwrap .dot.ok{background:var(--ok)}
.agwrap .dot.bad{background:var(--bad)}
.agwrap .dot.wait{background:var(--warn)}
.agwrap .tool summary{display:flex;align-items:baseline;gap:4px}
.agwrap .tool-name{color:var(--accent);font-weight:600}
.agwrap .tool-args{color:var(--dim);margin-left:5px}
.agwrap .tool-badge{margin-left:auto;font-size:11px;padding:0 6px;border-radius:999px;border:1px solid color-mix(in srgb,var(--ok) 40%,var(--line));color:var(--ok);flex:none}
.agwrap .tool-badge.bad{border-color:color-mix(in srgb,var(--bad) 45%,var(--line));color:var(--bad)}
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
/* 高度别低于 24 px：手机上的触点检查就是按这个线卡的（20 px 会被判成误触） */
.agwrap .inspBtn{margin-left:auto;background:var(--surface-2);border:1px solid var(--line);color:var(--dim);border-radius:999px;padding:0 10px;font:inherit;font-size:11px;line-height:22px;min-height:24px;cursor:pointer;flex:none}
.agwrap .inspBtn[aria-expanded=true]{color:var(--accent);border-color:var(--accent)}
/* 检查器：桌面从右侧滑出，窄屏变成底部抽屉（UI-DESIGN 5.3 的"移动端以底部抽屉呈现"） */
.agwrap .insp{position:fixed;top:0;right:0;bottom:0;width:320px;max-width:86vw;z-index:40;display:flex;flex-direction:column;background:var(--surface);border-left:1px solid var(--line);box-shadow:-8px 0 24px rgba(0,0,0,.14);transform:translateX(102%);transition:transform .16s ease}
.agwrap .insp.open{transform:none}
.agwrap .insp>header{display:flex;align-items:center;gap:8px;padding:9px 12px;border-bottom:1px solid var(--line);font-size:13px;color:var(--text)}
.agwrap .insp>header span{color:var(--dim);font-size:11px}
.agwrap .insp>header button{margin-left:auto;background:none;border:0;color:var(--dim);font:inherit;font-size:16px;line-height:24px;width:28px;height:28px;cursor:pointer;padding:0}
.agwrap .insp .ilist{flex:1 1 auto;min-height:0;overflow:auto;padding:6px 12px 12px;font-size:12px;color:var(--dim)}
.agwrap .insp .irow{display:flex;align-items:baseline;gap:6px;padding:4px 0;border-bottom:1px dashed color-mix(in srgb,var(--line) 55%,transparent)}
.agwrap .insp .irow b{color:var(--text);font-weight:600;flex:none;min-width:3.2em}
.agwrap .insp .irow .x{white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.agwrap .insp .irow .t{margin-left:auto;color:var(--faint);font-variant-numeric:tabular-nums;flex:none}
.agwrap .insp .irow.step b{color:var(--warn)}
.agwrap .insp .irow.bad b,.agwrap .insp .irow.bad .x{color:var(--bad)}
.agwrap .insp .iempty{color:var(--faint);padding:10px 0}
.agwrap .insp .itabs{display:flex;gap:2px;padding:0 10px 4px;border-bottom:1px solid var(--line)}
.agwrap .insp .itab{background:none;border:0;border-bottom:2px solid transparent;color:var(--dim);font:inherit;font-size:12px;line-height:24px;min-height:26px;padding:0 7px;cursor:pointer}
.agwrap .insp .itab[aria-selected=true]{color:var(--accent);border-bottom-color:var(--accent)}
.agwrap .insp .itab .n{color:var(--faint);font-size:10px;margin-left:2px}
.agwrap .insp .ilist[hidden]{display:none}
.agwrap .insp .irow.sub{padding-left:9px;border-bottom:0}
.agwrap .insp .irow.sub b{color:var(--dim);font-weight:400}
.agwrap .insp .irow.file b{color:var(--accent);font-weight:600;flex:none}
.agwrap .insp .irow.wrap .x{white-space:normal;word-break:break-all}
@media (min-width:1000px){
  body.insp-open #main{padding-right:330px;transition:padding-right .16s ease}
}
@media (max-width:720px){
  .agwrap .insp{top:auto;left:0;right:0;bottom:0;width:auto;max-width:none;max-height:56vh;border-left:0;border-top:1px solid var(--line);border-radius:14px 14px 0 0;transform:translateY(102%);box-shadow:0 -8px 24px rgba(0,0,0,.14)}
  .agwrap .insp.open{transform:none}
}
/* 矮视口：sticky 输入区自己长到 180 px 就把日志区挤没了 —— 页脚先瘦身，
   页脚里的 meta 行和状态栏重复（模型/步数），直接让位。 */
@media (max-height:640px){
  .agwrap{height:calc(100dvh - 150px)}
  .agwrap .hint{margin:4px auto 0;line-height:1.6;font-size:12px}
  .agwrap footer{padding:6px 10px 8px}
  .agwrap textarea{min-height:40px;max-height:88px;padding:.45rem .6rem}
  .agwrap form{gap:.4rem}
  .agwrap button{padding:.45rem .8rem}
  .agwrap .chips{margin-top:6px;gap:.3rem}
  .agwrap .chip{padding:.1rem .55rem;font-size:.72rem}
  .agwrap .meta{display:none}
  .agwrap .statusbar{padding:2px 2px 5px;margin-bottom:6px}
</style></head><body>@@SHELL@@<div class=agwrap>)HTML";

const char kBody[] =
    "<div class=statusbar><span id=stDot class='dot idle'></span><span id=stState>空闲</span><span class=sep>·</span><span>第 <b id=stStep>0</b> 步</span><span class=sep>·</span><span id=stModel>—</span><span class=sep>·</span><span id=stTime>0.0s</span>"
    "<button type=button id=inspBtn class=inspBtn aria-expanded=false>详情</button></div>"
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
    "</div><div class=meta id=meta></div></footer>"
    "<aside id=insp class=insp aria-hidden=true><header>运行详情<span id=inspSub></span>"
"<button type=button id=inspX title='关闭'>×</button></header>"
"<div class=itabs role=tablist><button type=button class=itab role=tab id=tabRun aria-selected=true>运行</button>"
"<button type=button class=itab role=tab id=tabPlan aria-selected=false>计划</button>"
"<button type=button class=itab role=tab id=tabFile aria-selected=false>文件<span class=n id=fileCount></span></button></div>"
"<div class=ilist id=inspList role=tabpanel><div class=iempty>还没有事件。发一句话，这里会按步骤列出工具调用、耗时和错误。</div></div>"
"<div class=ilist id=planList role=tabpanel hidden><div class=iempty>按步骤列出它用了哪些工具；参数的前半截就写在这里。</div></div>"
"<div class=ilist id=fileList role=tabpanel hidden><div class=iempty>这一轮改过的项目和文件会列在这里；失败的标红。</div></div></aside>";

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
    "var stState=document.getElementById('stState'),stDot=document.getElementById('stDot'),"
    "stStep=document.getElementById('stStep'),stModel=document.getElementById('stModel'),"
    "stTime=document.getElementById('stTime'),tick=0,t0=0,stepNo=0;"
    "function setState(t,k){stState.textContent=t;stDot.className='dot '+(k||'idle')}"
    "function timerRun(){t0=Date.now();if(tick)clearInterval(tick);"
    "tick=setInterval(function(){stTime.textContent=((Date.now()-t0)/1000).toFixed(1)+'s'},200)}"
    "function timerStop(){if(tick){clearInterval(tick);tick=0}"
    "if(t0)stTime.textContent=((Date.now()-t0)/1000).toFixed(1)+'s'}"
    // 检查器（UI-DESIGN 5.3）：同一份 SSE 事件再喂一份到侧栏，主区域保持"聊天"，
    // 侧栏留"这次到底做了什么"——步、工具、错误、各自耗时。
    "var insp=document.getElementById('insp'),inspBtn=document.getElementById('inspBtn'),"
    "inspX=document.getElementById('inspX'),inspList=document.getElementById('inspList'),"
    "inspSub=document.getElementById('inspSub'),inspRows=0,"
    "planList=document.getElementById('planList'),fileList=document.getElementById('fileList'),"
    "fileCount=document.getElementById('fileCount'),"
    "tabs=[document.getElementById('tabRun'),document.getElementById('tabPlan'),document.getElementById('tabFile')],"
    "lists=[inspList,planList,fileList],inspTab=0;"
    "function inspToggle(open){var v=(open===undefined)?!insp.classList.contains('open'):open;"
    "insp.classList.toggle('open',v);insp.setAttribute('aria-hidden',v?'false':'true');"
    "document.body.classList.toggle('insp-open',v);"
    "inspBtn.setAttribute('aria-expanded',v?'true':'false')}"
    "function note(kind,name,text){if(!inspRows){inspList.textContent='';inspRows=1}"
    "var row=el('div','irow'+(kind==='step'?' step':'')+(kind==='bad'?' bad':''));"
    "row.appendChild(el('b',null,name));"
    "if(text)row.appendChild(el('span','x',text.length>80?text.slice(0,80)+'…':text));"
    "row.appendChild(el('span','t',t0?((Date.now()-t0)/1000).toFixed(1)+'s':''));"
    "inspList.appendChild(row);inspList.scrollTop=inspList.scrollHeight}"
    // The same events feed two structured views. Nothing new is sent by the board:
    // a `step` frame is a heading, and a `tool` frame carries name(args) -> result.
    "function resetList(list,text){if(!list)return;list.textContent='';list.appendChild(el('div','iempty',text))}"
    "function addRow(list,kind,name,text,extra){if(!list)return null;"
    "var empty=list.querySelector('.iempty');if(empty)empty.remove();"
    "var row=el('div','irow'+(kind==='step'?' step':'')+(kind==='bad'?' bad':'')+(extra?' '+extra:''));"
    "row.appendChild(el('b',null,name));"
    "if(text)row.appendChild(el('span','x',text.length>90?text.slice(0,90)+'…':text));"
    "list.appendChild(row);list.scrollTop=list.scrollHeight;return row}"
    "var FILE_TOOLS={file_write:'写',file_patch:'改',file_delete:'删',app_publish:'发布',app_unpublish:'下线',workspace_create:'建项目',workspace_remove:'删项目'};"
    "function splitTool(text){var s2=String(text||'');var at=s2.indexOf('(');"
    "var name=at>0?s2.slice(0,at):s2.slice(0,24);var rest=at>0?s2.slice(at+1):'';"
    "var cut=rest.indexOf(') -> ');"
    "return [name.slice(0,24),cut>=0?rest.slice(0,cut):rest,cut>=0?rest.slice(cut+5):'']}"
    "function planTool(text){var p=splitTool(text);"
    "addRow(planList,'sub','· '+p[0],(p[1]||'').replace(/\\s+/g,' ').slice(0,60),'sub');"
    "fileTool(p[0],p[1],p[2])}"
    "function fileTool(name,args,result){var verb=FILE_TOOLS[name];if(!verb)return;"
    "function pick(s2,key){var t=String(s2||'');var a=t.indexOf('\"'+key+'\"');if(a<0)return '';"
    "var q=t.indexOf('\"',a+key.length+2);if(q<0)return '';"
    "var z=t.indexOf('\"',q+1);return z<0?'':t.slice(q+1,z).slice(0,64)}"
    "var m=pick(args,'path')||pick(args,'name')||pick(args,'project');"
    "var bad=/\"ok\"\\s*:\\s*false/.test(result||'')||/^(error|failed)/i.test((result||'').trim());"
    "addRow(fileList,bad?'bad':'file',verb,m?m:'（没写名字）','wrap');"
    "var n=fileList.querySelectorAll('.irow').length;"
    "fileCount.textContent=n?String(n):''}"
    "function inspTabTo(idx){inspTab=idx;for(var i=0;i<tabs.length;i++){"
    "tabs[i].setAttribute('aria-selected',i===idx?'true':'false');lists[i].hidden=(i!==idx)}}"
    "for(var ti=0;ti<tabs.length;ti++)(function(i){tabs[i].addEventListener('click',function(){inspTabTo(i)})})(ti);"
    "inspBtn.addEventListener('click',function(){inspToggle()});"
    "inspX.addEventListener('click',function(){inspToggle(false)});"
    "document.addEventListener('keydown',function(e){if(e.key==='Escape')inspToggle(false)});"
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
    "else{banner.style.display='none'}"
    "if(st.ask){if(!askBox){askBox=askCard(String(st.ask));log.appendChild(askBox);scroll()}}"
    "else if(askBox&&!busy){askBox=null}}).catch(function(){})}"

    "function el(t,c,x){var n=document.createElement(t);if(c)n.className=c;"
    "if(x!=null)n.textContent=x;return n}"
    "function bubble(who){var d=el('div','turn '+who);"
    "d.appendChild(el('div','who',who==='me'?'你':'agent'));"
    "var b=el('div','bubble');d.appendChild(b);log.appendChild(d);"
    "return {box:d,body:b}}"
    // 日志区自己滚（.agwrap 是固定高的 flex 列，window 根本没有可滚的高度）
    "function scroll(){log.scrollTop=log.scrollHeight}"
    "function setBusy(v){busy=v;btn.disabled=v;"
    "pauseBtn.disabled=!v;stopBtn.disabled=!v;btn.textContent=v?'运行中…':'发送';"
    "if(!v){pauseBtn.textContent='暂停';paused=false;ctl=null}}"
    "function thinkCard(){var d=el('div','tick');"
    "d.appendChild(el('em',null,'思考'));"
    "var tail=el('span',null,'…');d.appendChild(tail);"
    "return {box:d,tail:tail}}"
    "var askBox=null;"
    "function askCard(text){"
    "var d=el('div','askcard');"
    "d.appendChild(el('h4',null,'这一步要改东西，等你看一眼'));"
    "d.appendChild(el('code',null,text||'（没有参数）'));"
    "var row=el('div','row'),yes=el('button','ok','允许'),no=el('button','no','拒绝'),"
    "why=el('span','why','一分钟内不回答就当作不同意');"
    "row.appendChild(yes);row.appendChild(no);row.appendChild(why);d.appendChild(row);"
    "function answer(allow){"
    "yes.disabled=true;no.disabled=true;"
    "why.textContent=allow?'已允许，等它跑完':'已拒绝，让它换个做法';"
    "fetch('/api/agent/approve'+qs('&allow='+(allow?1:0)),{method:'POST',cache:'no-store'})"
    ".then(function(r){if(!r.ok)throw new Error('HTTP '+r.status)})"
    ".catch(function(e){yes.disabled=false;no.disabled=false;"
    "why.textContent='没送到（'+String(e.message||e).slice(0,40)+'）：可能已经超时，问它一句再来'})}"
    "yes.addEventListener('click',function(){answer(true)});"
    "no.addEventListener('click',function(){answer(false)});"
    "return d}"
    ""
    // The board sends name(args) -> result (args <=200, result <=700 B). Splitting it
    // here is what turns a wall of text into a card: name, arguments, verdict.
    "function toolCard(text){var k=text.indexOf(') -> '),name=text,args='',out='';"
    "if(k>0){var head=text.slice(0,k),p=head.indexOf('(');"
    "if(p>0){name=head.slice(0,p);args=head.slice(p+1)}else{name=head}"
    "out=text.slice(k+5)}else{var p2=text.indexOf('(');"
    "if(p2>0){name=text.slice(0,p2);args=text.slice(p2+1)}}"
    "var d=el('details','tool'),sum=el('summary');"
    "sum.appendChild(el('span','tool-name',name));"
    "if(args)sum.appendChild(el('span','tool-args',args.length>60?args.slice(0,60)+'…':args));"
    "var q=out.slice(0,60),failed=q.indexOf('\"ok\":false')>=0||q.indexOf('error')>=0||"
    "q.indexOf('ERROR')>=0||q.indexOf('failed')>=0;"
    "sum.appendChild(el('span','tool-badge'+(failed?'':''),failed?'失败':'完成'));"
    "if(failed)sum.lastChild.className='tool-badge bad';"
    "d.appendChild(sum);d.appendChild(el('pre',null,out||'(无输出)'));"
    "if(failed)d.open=true;return d}"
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
    "if(h){lines.forEach(function(l){var hh=/^(#{1,4})\\s+/.exec(l);"
    "if(hh){var hd=el('div','h'+hh[1].length);mdInline(l.slice(hh[0].length),hd);"
    "frag.appendChild(hd);return}"
    "var pl=el('p');mdInline(l,pl);frag.appendChild(pl)});return}"
    "var p=el('p');mdInline(lines.join('\\n'),p);frag.appendChild(p)});"
    "});return frag}"
    // Same seam as /ai: the markdown parity check calls md() directly instead of
    // spending a model turn to get one answer.
    "window.AgentMarkdown=function(box,text){box.appendChild(md(text));return box};"
    // 4.4: a rendered panel is live here too. Controls keep state across a
    // repaint and across a page reload; an action comes back as the next prompt,
    // which is the only way a button inside an answer can mean anything.
    // The plumbing is /ui.js (`UIPage.mount`), shared with /ai.
    "function mountUi(box,body){"
    "return window.UIPage.mount(box,body,{session:sid||'',send:send})}"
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
    "stepNo=0;stStep.textContent='0';setState('运行中','run');timerRun();"
    "inspRows=0;inspList.textContent='等待第一个事件…';inspSub.textContent=sid||'';"
    "resetList(planList,'等待第一个事件…');resetList(fileList,'这一轮还没动过文件。');"
    "fileCount.textContent='';inspTabTo(0);"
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
    "queueLine.textContent=ev.d||'排队中';setState('排队中','wait');note('wait','排队',ev.d||'')}"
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
    "else if(ev.t==='ask'){if(askBox)askBox.remove();askBox=askCard(ev.d||'');"
    "body.insertBefore(askBox,txt);setState('等待确认','wait');"
    "note('wait','等你确认',(ev.d||'').slice(0,80))}"
    "else if(ev.t==='askdone'){if(askBox){askBox.className='askcard settled';"
    "var r=askBox.querySelector('.row');if(r){r.textContent=(ev.d==='allowed')?'已允许':"
    "(ev.d==='refused')?'已拒绝':'没人回答，跳过'}}askBox=null;setState('运行中','run')}"
    "else if(ev.t==='tool'){body.insertBefore(toolCard(ev.d||''),txt);"
    "note('tool',(ev.d||'').split('(')[0].slice(0,18),'');planTool(ev.d||'')}"
    "else if(ev.t==='step'){stepNo=ev.d;stStep.textContent=String(ev.d);"
    "note('step','第 '+ev.d+' 步','');"
    "addRow(planList,'step','第 '+ev.d+' 步','');"
    "var s=el('div','step','第 '+ev.d+' 步');"
    "out.box.insertBefore(s,body)}"
    "else if(ev.t==='err'){setState('失败','bad');note('bad','错误',ev.d||'');"
    "var e=el('div','bubble err','出错了：'+ev.d);body.appendChild(e)}"
    "else if(ev.t==='end'){done()}}"
    "scroll()})}return pump()})}return pump()})"
    ".catch(function(e){"
    "if(e&&e.name==='AbortError'){if(caret.parentNode)caret.remove();"
    "setState('已停止','idle');"
    "body.appendChild(el('div','step','已停止'));done();return}"
    "setState('失败','bad');"
    "body.textContent='';body.appendChild(el('div','bubble err',"
    "String(e.message||e).slice(0,300)));done()});"
    "function done(){if(caret.parentNode)caret.remove();setBusy(false);timerStop();"
    "if(stState.textContent!=='失败'&&stState.textContent!=='已停止')setState('完成','ok');"
    "scroll();"
    "if(ans&&ans.trim()){turns.push({role:'user',content:prompt.trim()});"
    "turns.push({role:'assistant',content:ans.slice(0,4000)});"
    "if(turns.length>16)turns.splice(0,turns.length-16)}}}"
    "pauseBtn.addEventListener('click',function(){"
    "if(!busy)return;paused=!paused;pauseBtn.textContent=paused?'继续':'暂停';"
    "setState(paused?'已暂停':'运行中',paused?'wait':'run');"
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
    "+' · key '+(a.ready?'已装':'缺失');"
    "stModel.textContent=(a.model||'—')}).catch(function(){});"
    "document.getElementById('wipe').onclick=function(){if(!confirm('清掉板子上这轮对话？所有客户端都会清空'))return;"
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
