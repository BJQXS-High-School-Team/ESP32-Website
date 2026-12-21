#include "AgentPage.h"

#include "Config.h"
#include "PortalPages.h"
#include "UiKit.h"
#include "SkillService.h"

namespace AgentPage {
namespace {

const char kHead[] = R"HTML(<!doctype html><html lang=zh-CN><head><meta charset=utf-8>
<title>板内 Agent · IFLYTEK TRACE</title><link rel=icon href='/favicon.svg'>
@@UIHEAD@@
<style>
.agwrap{--card:var(--surface);--fg:var(--text);--acc:var(--accent);--err:var(--bad);--line2:var(--surface-2);max-width:820px;margin:0 auto;padding:2px 0 0;display:flex;flex-direction:column;height:calc(100vh - 170px);height:calc(100dvh - 170px);min-height:320px}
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
.agwrap #skillPick{max-width:140px;padding:3px 8px;border-radius:10px;border:1px solid var(--line);color:var(--fg);background:var(--surface-2);font:inherit;font-size:13px}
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
.agwrap .insp .irow[role=button]{cursor:pointer}
.agwrap .insp .irow[role=button]:hover b{color:var(--accent)}
.agwrap .insp .irow button{background:none;border:0;color:var(--faint);font:inherit;font-size:13px;line-height:16px;padding:0 2px;cursor:pointer;flex:none}
.agwrap .insp .irow button:hover{color:var(--bad)}
@media (min-width:900px){
  body.insp-open #main{padding-right:330px;transition:padding-right .16s ease}
}
@media (max-width:720px){
  .agwrap .insp{top:auto;left:0;right:0;bottom:0;width:auto;max-width:none;max-height:56vh;border-left:0;border-top:1px solid var(--line);border-radius:14px 14px 0 0;transform:translateY(102%);box-shadow:0 -8px 24px rgba(0,0,0,.14)}
  .agwrap .insp.open{transform:none}
}
/* 矮视口：sticky 输入区自己长到 180 px 就把日志区挤没了 —— 页脚先瘦身，
   页脚里的 meta 行和状态栏重复（模型/步数），直接让位。 */
@media (max-height:640px){
  .agwrap{height:calc(100vh - 150px);height:calc(100dvh - 150px)}
  .agwrap .hint{margin:4px auto 0;line-height:1.6;font-size:12px}
  .agwrap footer{padding:6px 10px 8px}
  .agwrap textarea{min-height:40px;max-height:88px;padding:.45rem .6rem}
  .agwrap form{gap:.4rem}
  .agwrap button{padding:.45rem .8rem}
  .agwrap .chips{margin-top:6px;gap:.3rem}
  .agwrap .chip{padding:.1rem .55rem;font-size:.72rem}
  .agwrap .meta{display:none}
  .agwrap .statusbar{padding:2px 2px 5px;margin-bottom:6px}
  /* 底部抽屉在矮视口里也要给会话抽屉留出位置，否则两个抽屉会叠在一起 */
  .agwrap .drawer{width:320px;max-width:92vw}
}
/* 会话抽屉（和 /ai 同一个交互）：左边滑出，列表来自板子的 SessionStore，
   本地不留副本，两个标签页看到的是同一份数据。 */
.agwrap .drawer{position:fixed;top:0;bottom:0;left:0;right:auto;z-index:45;display:flex;flex-direction:column;
  background:var(--surface);border-right:1px solid var(--line);box-shadow:8px 0 24px rgba(0,0,0,.14);
  transform:translateX(-102%);transition:transform .16s ease;width:340px;max-width:88vw}
.agwrap .drawer:not(.open),.agwrap .insp:not(.open){visibility:hidden;pointer-events:none}
.agwrap .drawer .ilist>*{flex-shrink:0}
.agwrap .drawer.open{transform:none}
.agwrap .drawer>header{display:flex;align-items:center;gap:8px;padding:9px 12px;border-bottom:1px solid var(--line);font-size:13px;color:var(--text)}
.agwrap .drawer>header input{flex:1 1 auto;min-width:0;background:var(--card);border:1px solid var(--line);border-radius:8px;padding:5px 8px;color:var(--fg);font:inherit;font-size:12px}
.agwrap .drawer>header button{margin-left:auto;background:none;border:0;color:var(--dim);font:inherit;font-size:16px;line-height:24px;width:28px;height:28px;cursor:pointer;padding:0}
.agwrap .drawer .ilist{flex:1 1 auto;min-height:0;overflow:auto;padding:6px 8px 12px;display:flex;flex-direction:column;gap:2px;font-size:12px;color:var(--dim)}
.agwrap .drawer .srow{display:block;padding:7px 8px;border:1px solid transparent;border-radius:8px;cursor:pointer}
.agwrap .drawer .srow:hover{background:var(--surface-2);border-color:var(--line)}
.agwrap .drawer .srow.on{border-color:var(--accent);background:var(--surface-2)}
.agwrap .drawer .srow .t{color:var(--text);font-weight:600;font-size:12.5px;line-height:1.45;word-break:break-word}
.agwrap .drawer .srow .m{display:flex;gap:7px;flex-wrap:wrap;color:var(--faint);font-size:11px;margin-top:2px}
.agwrap .drawer .srow .badge{border:1px solid var(--line);border-radius:999px;padding:0 5px;color:var(--dim)}
.agwrap .drawer .srow .acts{display:flex;gap:2px;flex-wrap:wrap;margin-top:3px}
.agwrap .drawer .srow .acts button{background:none;border:0;color:var(--dim);font:inherit;font-size:11px;line-height:20px;min-height:20px;padding:0 4px;cursor:pointer}
.agwrap .drawer .srow .acts button:hover{color:var(--accent)}
.agwrap .drawer .srow.new{border:1px dashed var(--line);color:var(--dim)}
.agwrap .drawer .srow.new:hover{color:var(--accent);border-color:var(--accent)}
.agwrap .drawer .iempty{color:var(--faint);padding:10px 8px;font-size:11.5px;line-height:1.5}
.agwrap .drawer-foot{padding:8px 12px;border-top:1px solid var(--line);color:var(--faint);font-size:11px;line-height:1.5}
@media (max-height:640px){
  .agwrap .drawer>header{padding:5px 10px}
  .agwrap .drawer .srow{padding:5px 7px}
}
html.pad-gap .agwrap form > *:not(:last-child),html.pad-gap .agwrap .statusbar > *:not(:last-child),html.pad-gap .agwrap .insp>header > *:not(:last-child),html.pad-gap .agwrap .drawer>header > *:not(:last-child),html.pad-gap .agwrap .drawer .srow .m > *:not(:last-child){margin-right:8px}
html.pad-gap .agwrap .tick > *:not(:last-child),html.pad-gap .agwrap .tool summary > *:not(:last-child),html.pad-gap .agwrap .insp .irow > *:not(:last-child),html.pad-gap .agwrap .insp .itabs > *:not(:last-child),html.pad-gap .agwrap .drawer .srow .acts > *:not(:last-child){margin-right:5px}
html.pad-gap .agwrap .drawer .ilist > *:not(:last-child){margin-bottom:2px}
</style></head><body>@@SHELL@@<div class=agwrap>)HTML";

const char kBody[] =
    "<div class=statusbar><span id=stDot class='dot idle'></span><span id=stState>空闲</span><span class=sep>·</span><span>第 <b id=stStep>0</b> 步</span><span class=sep>·</span><span id=stModel>—</span><span class=sep>·</span><span id=stTime>0.0s</span>"
    "<button type=button id=sessionsBtn class=inspBtn title='这台板子上存着的对话'>会话</button>"
    "<button type=button id=inspBtn class=inspBtn aria-expanded=false>详情</button></div>"
    "<div id=log class=aglog><div class=hint id=hint><h2>交给 Agent 一项任务</h2>"
    "<p>运行中可查看工具调用和文件变化。需要你确认的操作会在这里提示。</p>"
    "</div></div><footer><form id=f>"
    "<textarea id=q rows=1 placeholder='让板子做点事，例如：做个状态页发布到 /p/status'></textarea>"
    "<label id=picBtn class=pick title='发图片给模型看，一次最多 4 张，浏览器会先缩到 768 像素'>图片"
    "<input id=pic type=file accept='image/*' multiple hidden></label>"
    "<button id=send type=submit>发送</button>"
    "<button id=pause class='ghost' type=button disabled title='在下一步之前挂住；上游正在生成的那一段会先收完'>暂停</button>"
    "<button id=stop class='ghost danger' type=button disabled title='立刻停：断开这一轮的流，板子这一步结束就收工'>停止</button>"
    "<button id=wipe class='ghost' type=button title='清掉板子上存的那轮对话，所有客户端一起清'>清空</button>"
    "</form>"
    "<div class=chips><button class=ghost type=button id=deskOpen>工作区</button><select id=skillPick aria-label=选择技能><option value=''>选择技能</option>@@SKILLS@@</select>"
    "<label><input type=checkbox id=inspectOnly> 只读规划</label>"
    "<label><input type=checkbox id=openUi checked> OpenUI</label>"
    "<span class=chip>板上现在什么状态？</span>"
    "<span class=chip>列出本机已发布的应用</span>"
    "<span class=chip>做个深色状态页发布到 /p/status</span>"
    "<span class=chip>设计一个番茄钟网页</span>"
    "</div><div class=meta id=meta></div></footer>"
    "<aside id=insp class=insp aria-hidden=true><header>运行详情<span id=inspSub></span>"
"<button type=button id=inspX title='关闭'>×</button></header>"
"<div class=itabs role=tablist><button type=button class=itab role=tab id=tabRun aria-selected=true>运行</button>"
"<button type=button class=itab role=tab id=tabPlan aria-selected=false>计划</button>"
"<button type=button class=itab role=tab id=tabFile aria-selected=false>文件<span class=n id=fileCount></span></button></div>"
"<div class=ilist id=inspList role=tabpanel><div class=iempty>还没有事件。发一句话，这里会按步骤列出工具调用、耗时和错误。</div></div>"
"<div class=ilist id=planList role=tabpanel hidden><div class=iempty>按步骤列出它用了哪些工具；参数的前半截就写在这里。</div></div>"
"<div class=ilist id=fileList role=tabpanel hidden><div class=iempty>这一轮改过的项目和文件会列在这里；失败的标红。</div></div></aside>"
"<aside id=drawer class=drawer aria-hidden=true><header>会话"
"<input id=sessQ placeholder='搜标题' autocomplete=off>"
"<button type=button id=sessX title='关闭'>×</button></header>"
"<div class=ilist id=sessList role=list></div>"
"<div class=drawer-foot id=sessNote>对话存在板子上，换手机、换浏览器、断电重启都还在。</div></aside>";

const char kScript[] =
    // The declarative-UI runtime is shared with /ai; if it fails to load, the
    // page still displays plain text through the md() fallback.
    "<script src=\"/ui.js\"></script>"
    "<script>(function(){"
    "var log=document.getElementById('log'),f=document.getElementById('f'),"
    "q=document.getElementById('q'),btn=document.getElementById('send'),"
    "pauseBtn=document.getElementById('pause'),stopBtn=document.getElementById('stop'),"
    "meta=document.getElementById('meta'),busy=false,ctl=null,paused=false;"
    "var pic=document.getElementById('pic'),picBtn=document.getElementById('picBtn'),pics=[];"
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
    // 会话是抽屉，不是检查器里的第四个标签：收起的侧栏让人找不到"我的对话"，
    // 而会话是入口而不是诊断信息（2026-12-12）。
    "var drawer=document.getElementById('drawer'),sessionsBtn=document.getElementById('sessionsBtn'),"
    "sessX=document.getElementById('sessX'),sessQ=document.getElementById('sessQ'),"
    "sessList=document.getElementById('sessList'),sessNote=document.getElementById('sessNote');"
    "window.addEventListener('workspace:suspend',function(){sessToggle(false);insp.classList.remove('open');insp.setAttribute('aria-hidden','true')});"
    "function sessToggle(open){var v=(open===undefined)?!drawer.classList.contains('open'):open;"
    "drawer.classList.toggle('open',v);drawer.setAttribute('aria-hidden',v?'false':'true');"
    "sessionsBtn.setAttribute('aria-expanded',v?'true':'false');"
    "if(v)loadSessions()}"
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
    "for(var ti=0;ti<tabs.length;ti++)(function(i){tabs[i].addEventListener('click',function(){"
    "inspTabTo(i)})})(ti);"
    "sessionsBtn.addEventListener('click',function(){sessToggle()});"
    "sessX.addEventListener('click',function(){sessToggle(false)});"
    "var searchTimer,searchCtl;sessQ.addEventListener('input',function(){clearTimeout(searchTimer);if(searchCtl)searchCtl.abort();searchTimer=setTimeout(loadSessions,250)});"
    "inspBtn.addEventListener('click',function(){inspToggle()});"
    "inspX.addEventListener('click',function(){inspToggle(false)});"
    "document.addEventListener('keydown',function(e){if(e.key==='Escape'){inspToggle(false);sessToggle(false)}});"
    // 板子才是这轮对话的家：它把每一轮存进 SessionStore，下一条请求不再把整段
    // 历史回传（8 KB 的正文上限 + 32 KB 的回声就是第二轮变成 network error 的原因）。
    "var banner=el('div','banner');banner.style.display='none';"
    "log.appendChild(banner);"
    // shown counts what renderTurns has already put on screen, so a re-sync after
    // a dropped stream appends only the turns that are missing.
    "var shown=0;"
    "function renderTurns(msgs){var hint=document.getElementById('hint');"
    "if(hint)hint.remove();"
    "for(var i=shown;i<msgs.length;i++){var m=msgs[i];"
    "var bb=bubble(m.role==='user'?'me':'bot');"
    "if(m.role==='user'){bb.body.textContent=m.content||''}"
    "else{bb.body.appendChild(md(m.content||''))}shown=i+1}"
    "scroll()}"
    // The id the board knows this thread by. Empty means "main", which is what a
    // first visit gets; the board mints a stored session on the first send (see
    // ensureSid) and names it in the `sess` frame.
    "var sid='',uiToggle=document.getElementById('openUi'),inspect=document.getElementById('inspectOnly');"
    "try{uiToggle.checked=localStorage.getItem('desk-openui')!=='0'}catch(e){}"
    "uiToggle.onchange=function(){try{localStorage.setItem('desk-openui',this.checked?'1':'0')}catch(e){}};"
    "try{sid=sessionStorage.getItem('agent-sid')||''}catch(e){}"
    "var desk=window.UIPage&&window.UIPage.workspace(document.getElementById('deskOpen'),function(){return sid;},send);"
    "function ensureSid(){if(sid)return Promise.resolve(sid);"
    "return fetch('/api/sessions',{method:'POST',headers:{'Content-Type':'application/json'},"
    "body:'{\"title\":\"\"}',cache:'no-store'}).then(function(r){return r.json()})"
    ".then(function(d){if(d&&d.ok&&d.id){sid=d.id;if(desk)desk.switched(true);"
    "try{sessionStorage.setItem('agent-sid',sid)}catch(e){}}return sid})"
    ".catch(function(){return sid})}"
    "function qs(extra){return '?s='+encodeURIComponent(sid)+(extra||'')}"
    "var rendered=false;"
    "function refreshState(first){"
    "fetch('/api/agent/state'+qs(),{cache:'no-store'}).then(function(r){return r.json()})"
    ".then(function(st){"
    "if(st.session&&!sid){sid=st.session;if(desk)desk.switched();"
    "try{sessionStorage.setItem('agent-sid',sid)}catch(e){}}"
    "if(first&&!rendered){rendered=true;"
    "if(st.messages&&st.messages.length)renderTurns(st.messages);"
    // A reload after a reboot: the RAM slot is empty but the stored thread is not,
    // and an empty page next to a non-empty list of sessions looks like data loss.
    "else if(sid)openSess(sid,1)}"
    "if(st.running){banner.style.display='';"
    "var p=(st.prompt||'').replace(/\\s+/g,' ');"
    "if(p.length>70)p=p.slice(0,70)+'…';"
    "var l=(st.live||'').replace(/\\s+/g,' ');"
    "banner.textContent='板子正在跑：'+p+' · 第 '+st.step+' 步'+(l?' · '+l.slice(-50):'')}"
    "else if(!busy&&st.checkpoint&&st.checkpoint.state==='interrupted'&&st.checkpoint.session===sid){"
    "var cp=st.checkpoint;banner.style.display='';"
    "banner.textContent='上次运行在第 '+cp.step+' 步中断'+(cp.tool?' · '+cp.tool:'');"
    "if(cp.resumable){var resume=el('button','', '续跑');resume.type='button';"
    "resume.onclick=function(){send(cp.prompt||'恢复任务',true)};banner.append(' ',resume)}"
    "else{banner.append('。若有工具正在执行，请先检查结果。')}}"
    "else{banner.style.display='none'}"
    "if(st.ask){if(!askBox){askBox=askCard(String(st.ask));log.appendChild(askBox);scroll()}}"
    "else if(askBox&&!busy){askBox=null}}).catch(function(){})}"
    // A dropped stream used to leave the page with a socket error and no way back.
    // The run keeps going on the board, so wait it out and then re-read the turn
    // it produced instead of asking the user to resend and pay for the tokens twice.
    "function heal(){var tries=0;"
    "function again(){"
    "if(tries++>24){setState('已断开','bad');return}"
    "setTimeout(function(){"
    "fetch('/api/agent/state'+qs(),{cache:'no-store'}).then(function(r){return r.json()})"
    ".then(function(st){"
    "if(st.session&&st.session!==sid){sid=st.session;if(desk)desk.switched();"
    "try{sessionStorage.setItem('agent-sid',sid)}catch(e){}"
    "inspSub.textContent=sid}"
    "if(!st.running){"
    "log.querySelectorAll('.turn,.step,.tick,.askcard').forEach(function(n){n.remove()});"
    "shown=0;renderTurns(st.messages||[]);"
    "setState(st.ok?'完成':'已断开',st.ok?'ok':'bad');"
    "refreshState(false);return}"
    "again()}).catch(function(){again()})},1200)}again()}"
    // ---- 会话 (SessionStore) ----
    // The list, the turns and the actions all read from the board: the page keeps
    // no copy, so two tabs cannot disagree about what a thread says.
    "function sessReq(method,url,payload,ctl){ctl=ctl||new AbortController();var timeout=setTimeout(function(){ctl.abort()},12000);var o={signal:ctl.signal,method:method,cache:'no-store',credentials:'same-origin'};"
    "if(payload!==undefined){o.headers={'Content-Type':'application/json'};o.body=JSON.stringify(payload)}"
    "return fetch(url,o).then(function(r){return r.text().then(function(t){"
    "var d=null;try{d=JSON.parse(t)}catch(e){}"
    "if(!r.ok||!d||d.ok===false)throw new Error((d&&d.message)||('HTTP '+r.status));"
    "return d})}).finally(function(){clearTimeout(timeout)})}"
    "function sessSay(t){sessNote.textContent=String(t).slice(0,160)}"
    // The list is only fetched when it is shown; switching threads just moves the
    // highlight, so opening ten conversations costs one list read, not eleven.
    "function sessMark(){var rows=sessList.querySelectorAll('.srow');"
    "for(var i=0;i<rows.length;i++){var t=rows[i].getAttribute('data-id');"
    "rows[i].classList.toggle('on',!!t&&t===sid)}}"
    "function sessAct(label,fn,confirmText){var b=el('button',null,label);b.type='button';"
    "b.addEventListener('click',function(e){e.stopPropagation();"
    "if(confirmText&&!window.confirm(confirmText))return;fn()});return b}"
    // One row = one stored thread. The actions mirror /ai exactly (打开/分支/改名/
    // 归档/删除) because they are the same SessionStore routes.
    "function sessRow(s){var row=el('div','srow'+(s.id===sid?' on':''));"
    "row.setAttribute('role','button');row.title=s.title||'';row.setAttribute('data-id',s.id);"
    "row.appendChild(el('div','t',(s.title||'(无标题)').slice(0,60)));"
    "var meta=el('div','m');"
    "if(s.updated)meta.appendChild(el('span',null,new Date(s.updated*1000).toLocaleString()));"
    "meta.appendChild(el('span',null,String(s.turns||0)+' 轮'));"
    "if(s.branch)meta.appendChild(el('span','badge','分支'));"
    "if(s.archive)meta.appendChild(el('span','badge','归档'));"
    "row.appendChild(meta);"
    "var acts=el('div','acts');"
    "acts.appendChild(sessAct('打开',function(){openSess(s.id)}));"
    "acts.appendChild(sessAct('分支',function(){"
    "var at=window.prompt('从第几轮分支（总共 '+s.turns+' 轮，留空=全部）',String(s.turns));"
    "if(at===null)return;"
    "sessReq('PUT','/api/sessions?action=branch&id='+encodeURIComponent(s.id)+"
    "'&at='+encodeURIComponent(at.trim()||s.turns)).then(function(d){"
    "sessSay('已开分支');loadSessions();openSess(d.id)}).catch(function(e){sessSay(e.message)})}));"
    "acts.appendChild(sessAct('改名',function(){"
    "var name=window.prompt('新标题',s.title||'');if(name===null)return;"
    "sessReq('PUT','/api/sessions?action=rename&id='+encodeURIComponent(s.id),{title:name})"
    ".then(function(){sessSay('标题已改');loadSessions()}).catch(function(e){sessSay(e.message)})}));"
    "acts.appendChild(sessAct(s.archive?'取消归档':'归档',function(){"
    "sessReq('PUT','/api/sessions?action='+(s.archive?'unarchive':'archive')+"
    "'&id='+encodeURIComponent(s.id)).then(function(){loadSessions()})"
    ".catch(function(e){sessSay(e.message)})}));"
    "acts.appendChild(sessAct('删除',function(){"
    "sessReq('DELETE','/api/sessions?id='+encodeURIComponent(s.id)+'&sweep=1').then(function(d){"
    "if(s.id===sid){sid='';if(desk)desk.switched();try{sessionStorage.removeItem('agent-sid')}catch(e2){}"
    "clearLog();refreshState(false);return}loadSessions()}).catch(function(e){sessSay(e.message)})},"
    "'删除「'+((s.title||'无标题').slice(0,18))+'」？它的分支也会一起删掉'));"
    "row.appendChild(acts);"
    "row.addEventListener('click',function(){openSess(s.id)});"
    "return row}"
    "function loadSessions(){if(searchCtl)searchCtl.abort();var current=searchCtl=new AbortController(),q=sessQ.value.trim();"
    "sessReq('GET','/api/sessions'+(q?'?q='+encodeURIComponent(q):''),undefined,current).then(function(d){if(current!==searchCtl||current.signal.aborted)return;"
    "sessList.innerHTML='';"
    "var add=el('div','srow new');add.setAttribute('role','button');"
    "add.appendChild(el('div','t','＋ 新建会话'));"
    "add.appendChild(el('div','m','下一句话开一条新对话'));"
    "add.addEventListener('click',function(){newSess()});"
    "sessList.appendChild(add);"
    "(d.sessions||[]).forEach(function(s){sessList.appendChild(sessRow(s))});"
    "if(!d.count)sessList.appendChild(el('div','iempty',"
    "d.persistent?'还没有存下来的对话。发一句话就会建一条。':'这一版没有文件系统，会话只在本次开机内有效。'));"
    "sessSay((d.count||0)+' 条对话 · '+(d.persistent?'存在板子上，重启也在':'只在本次开机内有效'))"
    "}).catch(function(e){if(current===searchCtl&&!current.signal.aborted)sessSay('读不到会话列表：'+String(e.message||e))})}"
    "function clearLog(){"
    "log.querySelectorAll('.turn,.step,.tick,.askcard,.hint').forEach(function(n){n.remove()});"
    "shown=0}"
    "function newSess(){if(busy)return;sid='';if(desk)desk.switched();try{sessionStorage.removeItem('agent-sid')}catch(e){}"
    "clearLog();inspSub.textContent='';sessMark();"
    "var h=el('div','hint');h.id='hint';h.appendChild(el('h2',null,'新会话'));"
    "h.appendChild(el('p',null,'下一句话会在这台板子上开一条新的对话。'));"
    "log.appendChild(h);setState('空闲','idle');refreshState(false)}"
    "function openSess(id,quiet){if(busy)return;"
    "sessReq('GET','/api/sessions/turns?id='+encodeURIComponent(id)).then(function(d){"
    "if(busy)return;"
    "sid=id;if(desk)desk.switched();try{sessionStorage.setItem('agent-sid',id)}catch(e){}"
    "clearLog();"
    "renderTurns((d.turns||[]).map(function(t){return {role:t.role,content:t.text}}));"
    "if(!(d.turns||[]).length){var h=el('div','hint');"
    "h.appendChild(el('h2',null,'这条会话还是空的'));"
    "h.appendChild(el('p',null,'发一句话就接着它聊。'));log.appendChild(h)}"
    "inspSub.textContent=id;sessMark();"
    "if(!quiet)setState('空闲','idle');refreshState(false)"
    "}).catch(function(e){sessSay('打不开这条会话：'+String(e.message||e))})}"

    "function el(t,c,x){var n=document.createElement(t);if(c)n.className=c;"
    "if(x!=null)n.textContent=x;return n}"
    "function bubble(who){var d=el('div','turn '+who);"
    "d.appendChild(el('div','who',who==='me'?'你':'agent'));"
    "var b=el('div','bubble');d.appendChild(b);log.appendChild(d);"
    "return {box:d,body:b}}"
    // 日志区自己滚（.agwrap 是固定高的 flex 列，window 根本没有可滚的高度）
    "var follow=true;log.addEventListener('scroll',function(){follow=log.scrollHeight-log.clientHeight-log.scrollTop<72});"
    "function scroll(){if(follow)log.scrollTop=log.scrollHeight}"
    "function setBusy(v){busy=v;btn.disabled=v;uiToggle.disabled=inspect.disabled=skillPick.disabled=v;"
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
    // Skill bodies can exceed the preview length. Only read the leading metadata.
    "if(name==='skill_load'){var hit=/^\\{\"ok\":true,\"id\":\"([^\"]+)\",\"name\":\"([^\"]+)\"/.exec(out);"
    "if(hit){name='已加载技能';args=hit[2]+' · '+hit[1]}"
    "else{try{var failInfo=JSON.parse(out);if(failInfo.available_ids){name='加载技能';args=failInfo.error;"
    "out=failInfo.message+(failInfo.available_ids.length?'\\n可用 ID：'+failInfo.available_ids.join('、'):'')}}catch(ignore){}}}"
    "sum.appendChild(el('span','tool-name',name));"
    "if(args)sum.appendChild(el('span','tool-args',args.length>60?args.slice(0,60)+'…':args));"
    "var q=out.slice(0,60),failed=name==='加载技能'||q.indexOf('\"ok\":false')>=0||q.indexOf('error')>=0||"
    "q.indexOf('ERROR')>=0||q.indexOf('failed')>=0;"
    "sum.appendChild(el('span','tool-badge'+(failed?'':''),failed?'失败':'完成'));"
    "if(failed)sum.lastChild.className='tool-badge bad';"
    "d.appendChild(sum);d.appendChild(el('pre',null,out||'(无输出)'));"
    "if(failed)d.open=true;return d}"
    "function md(text,streaming){return window.UIPage?window.UIPage.markdown(text,uiToggle.checked?mountUi:null,streaming,desk):document.createTextNode(text)}"
    // Same seam as /ai: the markdown parity check calls md() directly instead of
    // spending a model turn to get one answer.
    "window.AgentMarkdown=function(box,text){box.appendChild(md(text));return box};"
    // 4.4: a rendered panel is live here too. Controls keep state across a
    // repaint and across a page reload; an action comes back as the next prompt,
    // which is the only way a button inside an answer can mean anything.
    // The plumbing is /ui.js (`UIPage.mount`), shared with /ai.
    "function mountUi(box,body,streaming){"
    "return window.UIPage.mount(box,body,{streaming:streaming,session:sid||'',send:send})}"
    "function send(prompt,resumeRun){"
    "if(busy||!prompt.trim())return;follow=true;"
    "setBusy(true);"
    "ensureSid().then(function(){"
    "if(!prompt.trim()){setBusy(false);return}"
    "var hint=document.getElementById('hint');if(hint)hint.remove();"
    "var me=bubble('me');me.body.textContent=prompt.trim();"
    // No transcript is echoed: the board keeps the thread in SessionStore and
    // splices it in itself, which is also what keeps this body under the 8 KB cap.
    "var out=bubble('bot'),body=out.body,ans='',thinkText='',think=null,queueLine=null,"
    "caret=el('span','caret'),txt=el('div','ans');body.appendChild(txt);body.appendChild(caret);var frame=0,ended=false,toolLine=null;function paintAnswer(streaming){frame=0;if(window.UIPage)window.UIPage.paintAnswer(txt,ans,streaming,md,uiToggle.checked?mountUi:null,desk);else txt.textContent=ans;scroll()}"
    "ctl=('AbortController' in window)?new AbortController():null;"
    "stepNo=0;stStep.textContent='0';setState('运行中','run');timerRun();"
    "inspRows=0;inspList.textContent='等待第一个事件…';inspSub.textContent=sid||'';"
    "resetList(planList,'等待第一个事件…');resetList(fileList,'这一轮还没动过文件。');"
    "fileCount.textContent='';inspTabTo(0);"
    "scroll();"
    "fetch('/api/agent',{method:'POST',headers:{'Content-Type':'application/json'},"
    "body:JSON.stringify(resumeRun?{resume:true,session:sid,inspectOnly:inspect.checked,markdownOnly:!uiToggle.checked}:{prompt:prompt.trim(),inspectOnly:inspect.checked,markdownOnly:!uiToggle.checked,skill:skillPick.value,image:pics.length>0,session:sid,workspaceOwner:desk?desk.owner():'',workspaceContext:desk?desk.context():''}),cache:'no-store',"
    "signal:ctl?ctl.signal:undefined})"
    ".then(function(r){if(!r.ok||!r.body){return r.text().then(function(t){"
    "var d={};try{d=JSON.parse(t)}catch(ignore){}if(!q.value&&!resumeRun)q.value=prompt;throw new Error(d.message||('HTTP '+r.status+' '+t.slice(0,140)))})}"
    "var rd=r.body.getReader(),dec=new TextDecoder(),tail='';"
    "function pump(){return rd.read().then(function(res){"
    "if(res.done){if(!ended)throw new TypeError('数据流提前结束');return}"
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
    "ans+=ev.d||'';if(!frame)frame=setTimeout(function(){paintAnswer(true)},125)}"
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
    "else if(ev.t==='tool_start'){toolLine=el('div','step','执行中 · '+ev.d);body.insertBefore(toolLine,txt);setState('执行工具','run')}"
    "else if(ev.t==='tool_ms'){if(toolLine)toolLine.textContent=toolLine.textContent.replace('执行中','耗时 '+ev.d+' ms');toolLine=null;setState('运行中','run')}"
    "else if(ev.t==='tool'){body.insertBefore(toolCard(ev.d||''),txt);"
    "note('tool',(ev.d||'').split('(')[0].slice(0,18),'');planTool(ev.d||'')}"
    "else if(ev.t==='step'){stepNo=ev.d;stStep.textContent=String(ev.d);"
    "note('step','第 '+ev.d+' 步','');"
    "addRow(planList,'step','第 '+ev.d+' 步','');"
    "var s=el('div','step','第 '+ev.d+' 步');"
    "out.box.insertBefore(s,body)}"
    // The board names the thread it stored this turn in. Adopting it means a
    // reload (or a second tab) lands on the same conversation instead of "main".
    "else if(ev.t==='sess'){if(ev.d&&ev.d!==sid){sid=ev.d;if(desk)desk.switched(true);"
    "try{sessionStorage.setItem('agent-sid',sid)}catch(e){}"
    "inspSub.textContent=sid}}"
    "else if(ev.t==='err'){setState('失败','bad');note('bad','错误',ev.d||'');"
    "var e=el('div','bubble err','出错了：'+ev.d);body.appendChild(e)}"
    "else if(ev.t==='end'){done()}}"
    "if(ev.t!=='text')scroll()})}return pump()})}return pump()})"
    ".catch(function(e){"
    "if(ended)return;if(e&&e.name==='AbortError'){if(caret.parentNode)caret.remove();"
    "setState('已停止','idle');"
    "body.appendChild(el('div','step','已停止'));done();return}"
    "var msg=String(e.message||e);"
    // A stream that breaks is not an answer. It used to paint the socket error as
    // if it were the result (that is the "network error" the user saw); the board
    // keeps running, so say that and go fetch what it actually said.
    "if(e instanceof TypeError||/network|Network|fetch|Failed|Timeout|超时/.test(msg)){"
    "setState('重连中','wait');"
    "body.appendChild(el('div','bubble err',"
    "'和板子的连接断了（'+msg.slice(0,60)+'）。任务可能还在板子上跑，正在重连…'));"
    "done();heal();return}"
    "setState('失败','bad');"
    "body.textContent='';body.appendChild(el('div','bubble err',msg.slice(0,300)));done()});"
    "function done(){if(ended)return;ended=true;if(ans){clearTimeout(frame);paintAnswer(false)}if(caret.parentNode)caret.remove();setBusy(false);timerStop();"
    "if(stState.textContent!=='失败'&&stState.textContent!=='已停止'&&stState.textContent!=='重连中'){setState('完成','ok');"
    // The board has read the pictures by now; leaving them would attach them to
    // the next question as well.
    "if(pics.length){fetch('/api/image',{method:'DELETE',cache:'no-store'}).catch(function(){});"
    "pics=[];picBtn.textContent='图片'}}"
    "scroll();if(resumeRun||stState.textContent==='失败')refreshState(false)}})}"
    "pauseBtn.addEventListener('click',function(){"
    "if(!busy)return;paused=!paused;pauseBtn.textContent=paused?'继续':'暂停';"
    "setState(paused?'已暂停':'运行中',paused?'wait':'run');"
    "fetch('/api/agent/pause'+qs(),{method:'POST',cache:'no-store',"
    "headers:{'Content-Type':'application/json'},"
    "body:JSON.stringify({on:paused})}).catch(function(){})});"
    "stopBtn.addEventListener('click',function(){"
    "if(!busy||!ctl)return;var stopCtl=ctl;"
    "fetch('/api/agent/stop'+qs(),{method:'POST',cache:'no-store'}).then(function(r){if(!r.ok)throw Error();stopCtl.abort()}).catch(function(){setState('停止失败，请重试','bad')})});"
        "pic.addEventListener('change',function(){"
    "var files=Array.prototype.slice.call(pic.files||[]);pic.value='';"
    "if(!files.length)return;picBtn.textContent='上传中…';"
    // One at a time: the portal has a single socket, and the nth picture's id is
    // what the × (or a later wipe) needs to be able to name.
    "files.reduce(function(chain,file){return chain.then(function(){"
    "return new Promise(function(resolve,reject){"
    "var img=new Image(),url=URL.createObjectURL(file);"
    "img.onload=function(){var max=768,w=img.naturalWidth,h=img.naturalHeight,"
    "s=Math.min(1,max/Math.max(w,h)),cv=document.createElement('canvas');"
    "cv.width=Math.max(1,Math.round(w*s));cv.height=Math.max(1,Math.round(h*s));"
    "cv.getContext('2d').drawImage(img,0,0,cv.width,cv.height);URL.revokeObjectURL(url);"
    "cv.toBlob(function(b){if(!b){reject(new Error('canvas 出不了图'));return}"
    "fetch('/api/image',{method:'POST',headers:{'Content-Type':'image/jpeg'},"
    "body:b,cache:'no-store'}).then(function(r){return r.json()}).then(function(j){"
    "if(!j.ok)throw new Error(j.message||'上传失败');"
    "pics.push(j.id);picBtn.textContent='图片 '+pics.length;resolve()}).catch(reject)},"
    "'image/jpeg',0.72)};"
    "img.onerror=function(){URL.revokeObjectURL(url);reject(new Error('读不出这张图'))};"
    "img.src=url})})},Promise.resolve())"
    ".catch(function(e){alert(String(e.message||e))})"
    ".then(function(){if(!pics.length)picBtn.textContent='图片'})});"
"f.addEventListener('submit',function(e){e.preventDefault();"
    "if(busy)return;var t=q.value;q.value='';send(t)});"
    "var skillPick=document.getElementById('skillPick');"
    "skillPick.hidden=skillPick.options.length<2;"
    "skillPick.onchange=function(){if(!this.value)return;"
    "if(this.value==='intelligent-ui'&&!uiToggle.checked){this.selectedIndex=0;setState('请先开启 OpenUI','wait')}q.focus()};"
    "var composing=false;q.addEventListener('compositionstart',function(){composing=true});q.addEventListener('compositionend',function(){composing=false});q.addEventListener('keydown',function(e){"
    "if(e.key==='Enter'&&!e.shiftKey&&!composing&&!e.isComposing&&e.keyCode!==229){e.preventDefault();btn.click()}});"
    "Array.prototype.forEach.call(document.querySelectorAll('.chip'),function(c){"
    "c.addEventListener('click',function(){q.value=c.textContent;q.focus()})});"
    "fetch('/api/status',{cache:'no-store'}).then(function(r){return r.json()})"
    ".then(function(s){var p=(s.captures||{}),a=s.ai||{};"
    "var h=s.heap||{},u=s.sta||{};meta.textContent='SRAM '+Math.round((h.free||0)/1024)+' KB · 最大块 '+Math.round((h.block||0)/1024)+' KB · PSRAM '+Math.round((h.psram||0)/1024)+' KB · '+(u.uplink==='c5'?'C5':u.uplink==='sta'?'S3':'离线')+(u.rssi < -1?' '+u.rssi+' dBm':'')+' · HTTP "
    "'+((s.http||{}).live||0)+' 连接 · 模型 '+(a.model||'-')"
    "+' · key '+(a.ready?'已装':'缺失');"
    "stModel.textContent=(a.model||'—')}).catch(function(){});"
    "document.getElementById('wipe').onclick=function(){if(!confirm('清掉板子上这轮对话？所有客户端都会清空'))return;"
    "fetch('/api/agent/reset'+qs(),{method:'POST'}).then(function(){clearLog();refreshState(false)}).catch(function(){})};"
    "refreshState(true);"
    // The run's progress arrives on its own SSE stream (/api/agent), so the timer
    // here was only ever watching for another client's turns and for the run
    // ending. An event does that job the moment it happens.
    "var es=null,pollTimer=0;"
    "function suspend(){if(es)es.close();es=null;clearInterval(pollTimer);pollTimer=0}"
    "function fallback(){suspend();pollTimer=setInterval(function(){if(!busy&&!document.hidden)refreshState(false)},4500)}"
    "function activate(){if(es||pollTimer||document.hidden||(window.frameElement&&window.frameElement.dataset.desktopActive==='false'))return;"
    "if(!window.EventSource){fallback();return}"
    "es=new EventSource('/api/events');"
    "es.addEventListener('agent',function(){refreshState(false)});"
    "es.addEventListener('restart',function(){refreshState(true)});"
    "es.onerror=function(e){if(e.target===es)fallback()}}"
    "window.addEventListener('workspace:suspend',suspend);window.addEventListener('workspace:activate',activate);"
    "window.addEventListener('pagehide',suspend);window.addEventListener('pageshow',activate);"
    "document.addEventListener('visibilitychange',function(){if(document.hidden)suspend();else activate()});activate();"
    "if(!document.documentElement.dataset.embedded)q.focus()})();</script></div></main></div></div>"
    "<script src=\"/shell.js?v=3\"></script></body></html>";

}  // namespace

String html(const String& apIp, const String& apSsid) {
  String out;
  out.reserve(sizeof(kHead) + sizeof(kBody) + sizeof(kScript) + 4800);
  out += kHead;
  out += kBody;
  out += kScript;
  String options;
  for (size_t i = 0; i < SkillService::count(); ++i) {
    const char* id;
    const char* name;
    if (!SkillService::enabledEntry(i, id, name)) continue;
    options += F("<option value='");
    options += PortalPages::escape(String(id));
    options += F("'>");
    options += PortalPages::escape(String(name));
    options += F("</option>");
  }
  out.replace("@@SKILLS@@", options);
  out.replace("@@UIHEAD@@", UiKit::head());
  out.replace("@@SHELL@@", UiKit::shell("/agent", "板内 Agent", ""));
  (void)apIp;
  (void)apSsid;
  return out;
}

}  // namespace AgentPage
