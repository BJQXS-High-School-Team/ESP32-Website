#include "DesktopPage.h"

#include "UiKit.h"

namespace {

struct App {
  const char* path;
  const char* title;
  const char* icon;
  const char* color;
  bool admin;
  bool pinned;
  bool window;
};

const App kApps[] = {
    {"/ai", "AI 对话", "ai", "mint", false, true, true},
    {"/agent", "Agent", "agent", "blue", true, true, true},
    {"/studio", "应用工作台", "studio", "violet", false, true, true},
    {"/knowledge", "知识库", "book", "amber", true, true, true},
    {"/workflows", "任务中心", "tasks", "blue", true, true, true},
    {"/monitor", "系统监控", "pulse", "coral", false, true, true},
    {"/music", "音乐", "music", "coral", false, true, true},
    {"/chat", "聊天室", "room", "mint", false, true, false},
    {"/p", "已发布网页", "page", "blue", false, false, false},
    {"/play", "街机厅", "play", "violet", false, true, false},
    {"/apps#run0", "Blackmi OS", "blackmi", "blue", false, true, false},
    {"/apps", "应用管理", "apps", "violet", false, false, true},
    {"/skills", "Skills", "skill", "amber", true, false, true},
    {"/web", "网页阅读", "page", "mint", true, false, true},
    {"/cloud", "云端仓库", "cloud", "blue", true, false, false},
    {"/backup", "存储与备份", "db", "coral", true, false, true},
    {"/config", "设备设置", "config", "mint", true, false, false},
    {"/accounts", "账户管理", "user", "violet", true, false, true},
};

const char kFrameCss[] = R"CSS(<style>
body.desktop{--bar:44px;--canvas-ink:var(--accent);height:var(--view,100vh);overflow:hidden;
  display:flex;flex-direction:column;isolation:isolate;
  background:linear-gradient(155deg,#101432,#27336b 50%,#805590)}
html[data-theme="light"] .desktop{background:linear-gradient(150deg,#435ac6,#648fea 48%,#ffb8ad)}
@media(prefers-color-scheme:light){html[data-theme="auto"] .desktop{background:linear-gradient(150deg,#435ac6,#648fea 48%,#ffb8ad)}}
.desk-wall{position:absolute;bottom:0;left:0;width:100%;height:100%;z-index:-1;pointer-events:none}
.desk-dock{background:var(--side)}
.desk-bar{height:var(--bar);flex:none;display:flex;align-items:center;justify-content:space-between;
  gap:12px;padding:0 3.4vw;padding:0 clamp(16px,3.4vw,52px);background:var(--side);border-bottom:1px solid var(--line)}
.desk-brand,.desk-tray{display:flex;align-items:center;gap:12px;min-width:0}
.desk-brand{color:var(--text);font-weight:650;text-decoration:none;white-space:nowrap}
.desk-brand:hover{text-decoration:none}
.desk-tray #clock{font:13px var(--mono);color:var(--dim);white-space:nowrap}
.desk-tray .dev{font-size:13px;white-space:nowrap}
.desk-tray .icon-btn{width:44px;height:44px}
.desk-tray .icon-btn svg{width:19px;height:19px}
.desk-stage{flex:1;min-height:0;position:relative;isolation:isolate;display:flex}
.desk-content{width:100%;overflow:auto;overscroll-behavior:contain;display:flex}
.desk-shortcuts{display:flex;flex-wrap:wrap;justify-content:center;width:100%;max-width:720px;
  margin:auto;padding:8px 0;--cols:5;--tile:68px}
.desk-shortcuts.standard{max-width:576px;--cols:4}
.desk-shortcuts .desk-app{width:calc(100% / var(--cols));flex-direction:column;gap:6px;padding:14px 3px;
  font-weight:550;color:white;text-shadow:0 1px 3px #141647b3;font-size:14px}
.desk-shortcuts .app-symbol{width:var(--tile);height:var(--tile);border-radius:24%;
  box-shadow:inset 0 1px 1px #fff7,0 4px 8px #16174633;transition:transform .14s}
.desk-shortcuts svg{width:68%;height:68%}
.desk-shortcuts .app-label{max-width:100%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.desk-shortcuts .desk-app:active .app-symbol{transform:scale(.93)}
@media(hover:hover){.desk-shortcuts .desk-app:hover .app-symbol{transform:translateY(-3px)}}
.desk-app{display:flex;align-items:center;min-width:0;touch-action:manipulation;color:var(--text);font-size:14px}
.desk-app:hover{text-decoration:none}
.app-symbol{flex:none;display:grid;place-items:center;color:white;background:linear-gradient(155deg,#67caff,#2155eb)}
[data-color=mint] .app-symbol{background:linear-gradient(150deg,#41e4cc,#008c97)}
[data-color=violet] .app-symbol{background:linear-gradient(150deg,#cb91ff,#6542ee)}
[data-color=amber] .app-symbol{background:linear-gradient(150deg,#ffd65a,#fa7b22)}
[data-color=coral] .app-symbol{background:linear-gradient(150deg,#ff8683,#e51556)}
[href="/monitor"] .app-symbol{background:linear-gradient(145deg,#365574,#0a1735);color:#66ffcc}
[href="/chat"] .app-symbol{background:linear-gradient(145deg,#87ee81,#04af68)}
[href="/play"] .app-symbol{background:linear-gradient(145deg,#ff91cd,#8b28de)}
[href="/apps#run0"] .app-symbol{background:linear-gradient(145deg,#46516a,#080812)}
.desk-menu-apps .desk-app{padding:6px;border-radius:10px;min-height:48px;overflow-wrap:anywhere}
.desk-menu-apps .desk-app:hover{background:var(--surface-2)}
.desk-menu-apps .app-symbol{width:32px;height:32px;border-radius:9px;margin-right:9px}
.desk-menu-apps svg{width:22px}
.desk-prompt{display:flex;align-items:center;gap:8px;width:100%;padding:7px;border:1px solid var(--line);
  background:var(--side);border-radius:12px}
.desk-prompt:focus-within{border-color:var(--accent)}
.desk-prompt[hidden]{display:none}
.desk-prompt input{border:0;background:none;outline:none;min-width:0;width:100%;
  min-height:44px;padding:0 12px;font-size:16px}
.desk-prompt input::placeholder{color:var(--faint)}
.desk-prompt button{flex:none;min-height:44px;white-space:nowrap}
.desk-foot{flex:none;display:flex;justify-content:center;padding:0 8px 10px;z-index:3}
.desk-dock{display:flex;align-items:center;gap:6px;max-width:100%;padding:4px;border-radius:19px;
  border:1px solid #ffffff45;box-shadow:0 6px 20px #10134333}
.desk-dock summary.btn{border:0;background:var(--surface-2);border-radius:14px;padding:0 12px}
.desk-dock .icon-btn{touch-action:manipulation}
.desk-dock .icon-btn svg{width:23px;height:23px}
.desk-running .icon-btn{flex:none;width:44px;height:44px;padding:0}
.desk-running .app-symbol{width:36px;height:36px;border-radius:11px}
.desk-running>a:hover{ text-decoration:none }
.desk-dock details{flex:none}
.desk-dock summary{list-style:none;min-height:44px}
.desk-dock summary::-webkit-details-marker{display:none}
.desk-dock summary svg{width:18px;height:18px}
.desk-dock details[open] summary{background:var(--surface-2);color:var(--accent);border-color:var(--line)}
.desk-menu{position:fixed;left:50%;transform:translateX(-50%);bottom:72px;width:460px;max-width:calc(100vw - 20px);
  max-height:calc(var(--view,100vh) - 84px);overflow-y:auto;overscroll-behavior:contain;touch-action:pan-y;padding:12px;
  background:var(--side);border:1px solid var(--line);border-radius:14px;box-shadow:0 14px 42px #0004}
.desk-menu-top{display:flex;align-items:center;justify-content:space-between;margin-bottom:10px}
.desk-menu h2{font-size:16px}
.desk-menu-apps{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:4px}
.desk-running{display:flex;align-items:center;gap:5px;min-width:0;overflow-x:auto;scrollbar-width:none}
.desk-running:empty{display:none}
.desk-running::-webkit-scrollbar{display:none}
.desk-task{width:44px;height:44px;position:relative;flex:none}
.desk-task:focus-visible{outline-offset:-3px}
.desk-task[data-open]:after{content:"";position:absolute;bottom:0;width:6px;height:2px;border-radius:99px;background:var(--faint)}
.desk-task[aria-pressed=true]{background:var(--surface-2);color:var(--accent);border-color:var(--line)}
.desk-task[aria-pressed=true]:after{width:16px;background:var(--accent)}
.desk-device{font-size:12px;color:var(--dim);white-space:nowrap}
.desk-layer{position:absolute;top:0;right:0;bottom:0;left:0;pointer-events:none}
.desk-window{position:absolute;display:flex;flex-direction:column;left:var(--x,5%);top:var(--y,14px);
  width:90%;height:calc(100% - 32px);min-width:0;pointer-events:auto;overflow:hidden;
  border:1px solid var(--line);border-radius:12px;background:var(--bg);box-shadow:0 16px 48px #0005}
.desk-window.front{border-color:var(--canvas-ink)}
.desk-window.max{top:0;right:0;bottom:0;left:0;width:100%;height:100%;border-radius:0}
.desk-window[hidden]{display:none}
.desk-winbar{display:flex;align-items:center;min-height:44px;flex:none;background:var(--side);
  color:var(--dim);gap:8px;padding-left:12px;border-bottom:1px solid var(--line)}
.desk-winbar h2{font-size:13px;flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.desk-winbar .win-caption{flex:1;min-width:0;display:flex;align-items:center;gap:8px;touch-action:none;cursor:grab}
.desk-winbar .win-caption svg{width:17px;flex:none;color:var(--accent)}
.desk-winbar .icon-btn{width:44px;height:44px;flex:none;position:relative;z-index:1}
.desk-winbar .icon-btn[data-action=close]:hover{background:var(--bad);color:var(--side)}
.desk-window iframe{flex:1;min-height:0;border:0;width:100%;background:var(--bg)}
.desk-window:not(.front) iframe,.desk-layer.dragging iframe{pointer-events:none}
.desk-notice{position:fixed;right:12px;bottom:78px;pointer-events:none;max-width:calc(100vw - 24px);
  padding:9px 14px;color:var(--text);background:var(--side);border:1px solid var(--line);border-radius:8px}
.desk-notice:empty{display:none}
html.pad-gap .desk-brand > *:not(:last-child),html.pad-gap .desk-tray > *:not(:last-child){margin-right:10px}
html.pad-gap .desk-winbar > *:not(:last-child),html.pad-gap .win-caption > *:not(:last-child),
html.pad-gap .desk-dock > *:not(:last-child),html.pad-gap .desk-running > *:not(:last-child){margin-right:6px}
html.pad-gap .desk-shortcuts .app-symbol{margin-bottom:6px}
#closeApp{display:none}
@media(max-height:480px){
  .desk-shortcuts{--tile:54px;max-width:610px}
  .desk-shortcuts.standard{max-width:488px}
  .desk-shortcuts .desk-app{padding:9px 2px;font-size:13px}
}
@media(max-width:640px){
  .desk-tray #clock,.desk-tray .desk-device{display:none}
  .desk-shortcuts,.desk-shortcuts.standard{--cols:4;--tile:48px}
  .desk-menu-apps .desk-app{font-size:12px}
}
@media(max-width:400px){
  .desk-shortcuts,.desk-shortcuts.standard{--cols:3}
  .desk-tray .dev{font-size:11px}
  .working .desk-tray .dev{display:none}
  .desk-menu-apps{grid-template-columns:1fr}
}
@media(max-width:1024px),(pointer:coarse){
  .desk-bar{padding:0 10px}
  .desk-brand{min-height:44px;font-size:14px}
  .desk-brand span:last-child{overflow:hidden;text-overflow:ellipsis}
  .working .desk-content,.desk-winbar,.working .desk-running{display:none}
  .working .desk-bar{padding-left:56px}
  .working #closeApp{display:grid}
  .working .desk-foot{position:absolute;top:0;left:4px;padding:0}
  .working .desk-dock{padding:0;border:0;box-shadow:none}
  .working #deskStart{width:44px;padding:0;background:none;font-size:0;gap:0}
  html.pad-gap .working #deskStart svg{margin:0}
  .working .desk-menu{left:8px;top:48px;bottom:auto;transform:none;max-height:calc(var(--view,100vh) - 56px)}
  .desktop .desk-window{left:0;top:0;width:100%;height:100%;border:0;border-radius:0;box-shadow:none}
}
</style>)CSS";

const char kDesktop[] = R"HTML(</head><body class="desktop">
<a class="skip" href="#workspace">跳到桌面</a>
<header class="desk-bar">
  <a id="homeLink" class="desk-brand" href="/"><span class="mark">@@CHIP@@</span><span>ESP32 工作空间</span></a>
  <div class="desk-tray">
    <span class="dev" id="dev" data-state="warn" role="status"><i></i><span id="devTxt">正在连接</span></span>
    <span class="desk-device" id="devicePeer">ESP32-C5 状态未知</span>
    <time id="clock" aria-label="本地时间"></time>
    <button class="icon-btn" id="themeBtn" type="button" aria-label="切换主题">
      <svg id="icoMoon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" aria-hidden="true"><path d="M20 14.5A8.5 8.5 0 0 1 9.5 4a7 7 0 1 0 10.5 10.5z"/></svg>
      <svg id="icoSun" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" aria-hidden="true" style="display:none"><circle cx="12" cy="12" r="4"/><path d="M12 2v3m0 14v3M2 12h3m14 0h3M5 5l2 2m10 10 2 2M5 19l2-2M17 7l2-2"/></svg>
    </button>
    <button id="closeApp" type="button" class="icon-btn" aria-label="关闭当前应用"><svg viewBox="0 0 24 24" stroke="currentColor" stroke-width="2"><path d="M5 5L19 19M5 19L19 5"/></svg></button>
  </div>
</header>
<svg class="desk-wall" viewBox="0 0 900 400" preserveAspectRatio="none" aria-hidden="true">
  <defs>
    <linearGradient id="ridge" x2=".9" y2=".3"><stop stop-color="#685bf5"/><stop offset="1" stop-color="#ff9dad"/></linearGradient>
    <linearGradient id="wave" x2=".8" y2=".6"><stop stop-color="#4ecbff"/><stop offset=".5" stop-color="#2966dc"/><stop offset="1" stop-color="#322795"/></linearGradient>
  </defs>
  <path fill="url(#ridge)" opacity=".68" d="M0 80Q135 85 326 205T710 202Q815 141 900 134V400H0Z"/>
  <path fill="#3b2daa" opacity=".52" d="M0 220C238 130 362 410 650 236Q814 136 900 174V400H0Z"/>
  <path fill="url(#wave)" opacity=".83" d="M0 138C165 160 345 446 656 282Q825 192 900 190V400H0Z"/>
  <path fill="#191869" opacity=".36" d="M0 290Q90 260 300 350T704 327Q828 252 900 265V400H0Z"/>
</svg>
<main class="desk-stage" id="workspace">
  <div class="desk-content" id="desktopContent">
    <nav class="desk-shortcuts@@SIZE@@" aria-label="常用应用">@@PINNED@@</nav>
  </div>
  <div class="desk-layer" id="deskLayer"></div>
</main>
<footer class="desk-foot">
  <nav class="desk-dock" aria-label="任务栏">
    <details id="deskLauncher">
      <summary class="btn" id="deskStart" aria-label="所有应用">@@APPS@@ 应用</summary>
      <div class="desk-menu">
        <div class="desk-menu-top"><h2>所有应用</h2><a class="btn ghost sm" href="/api/logout">退出登录</a></div>
        <form class="desk-prompt" id="deskPrompt" action="/ai" hidden>
          <label class="sr" for="deskDraft">AI 对话草稿</label>
          <input id="deskDraft" placeholder="写下你想问的问题" autocomplete="off" required maxlength="4000">
          <button class="btn primary" type="submit">写入对话</button>
        </form>
        <div class="desk-menu-apps">@@CATALOG@@</div>
      </div>
    </details>
    <div class="desk-running" id="deskRunning"></div>
  </nav>

  <div class="desk-notice" id="deskNotice" role="status"></div>
</footer>
<template id="deskTemplate">
  <section class="desk-window" role="region">
    <header class="desk-winbar">
      <div class="win-caption"><h2 tabindex="-1"></h2></div>
      <a class="icon-btn" target="_blank" rel="noopener" title="在新标签页打开" aria-label="在新标签页打开">
        <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" aria-hidden="true"><path d="M13 5h6v6m0-6-8 8m6 0v6H5V7h6"/></svg></a>
      <button class="icon-btn" data-action="min" type="button" title="最小化" aria-label="最小化"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" aria-hidden="true"><path d="M6 12h12"/></svg></button>
      <button class="icon-btn" data-action="max" type="button" title="最大化" aria-label="最大化" aria-pressed="false"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" aria-hidden="true"><path d="M6 6h12v12H6z"/></svg></button>
      <button class="icon-btn" data-action="close" type="button" title="关闭" aria-label="关闭"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" aria-hidden="true"><path d="m6 6 12 12M18 6 6 18"/></svg></button>
    </header>
    <iframe data-desktop-app referrerpolicy="same-origin"></iframe>
  </section>
</template>
)HTML";

const char kDesktopScript[] = R"JS(<script>
(function(){
  'use strict';
  const layer=document.getElementById('deskLayer');
  const dock=document.getElementById('deskRunning');
  const launcher=document.getElementById('deskLauncher');
  const start=document.getElementById('deskStart');
  const notice=document.getElementById('deskNotice');
  const template=document.getElementById('deskTemplate');
  const draftForm=document.getElementById('deskPrompt');
  const draft=document.getElementById('deskDraft');
  const small=window.matchMedia('(max-width:1024px), (pointer:coarse)');
  const catalog=document.querySelector('.desk-menu-apps');
  const home=document.getElementById('homeLink');
  const homeTitle=home.lastElementChild;
  const homeLabel=homeTitle.textContent;
  const diag=window.workspaceStats={interruptions:0,switches:0,frames:0};
  function lifecycle(app,state){
    try{app.frame.contentWindow.dispatchEvent(new Event('workspace:'+state));}catch(e){}
  }
  function recover(){
    if(layer.classList.contains('dragging'))diag.interruptions++;
    opened.forEach(function(app){if(app.release)app.release();});
    layer.classList.remove('dragging');
    launcher.open=false;
  }
  // Native scrolling cancels touch pointers. Only release the captured
  // title bar in that case; closing the launcher would interrupt the scroll.
  ['blur','pagehide','pageshow'].forEach(function(type){
    window.addEventListener(type,recover);
  });
  document.addEventListener('visibilitychange',function(){
    recover();
    if(front)lifecycle(front,document.hidden?'suspend':'resume');
  });
  // The firmware serves AI and Agent over HTTP. Keep their full-page
  // behavior when opened from HTTPS, where the redirect cannot frame.
  const canFrameChat=location.protocol==='http:';
  const opened=new Map();
  const pins=new Map();
  const limit=3;
  let front=null, order=0, clearNotice;

  function say(message){
    notice.textContent=message;
    clearTimeout(clearNotice);
    clearNotice=setTimeout(function(){notice.textContent='';},5500);
  }
  function paint(){
    diag.frames=opened.size;
    document.body.classList.toggle('working',!!front);
    homeTitle.textContent=front&&small.matches?'‹ 桌面 · '+front.title.textContent:homeLabel;
    opened.forEach(function(app){
      const active=app===front;
      app.box.classList.toggle('front',active);
      app.frame.tabIndex=active?0:-1;
      app.frame.dataset.desktopActive=String(active);
      app.task.setAttribute('aria-pressed',String(active));
    });
  }
  function retained(app){
    return ['/ai','/agent','/studio'].includes(app.path)||
      (app.path==='/apps'&&app.frame.contentDocument&&app.frame.contentDocument.documentElement.dataset.htmlDirty==='true');
  }
  function focusWindow(app,focus){
    if(small.matches&&app!==front){
      recover();
      opened.forEach(function(other){
        if(other===app)return;
        if(!other.box.hidden)lifecycle(other,'suspend');
        other.box.hidden=true;
        if(!retained(other))hideWindow(other,true);
      });
      diag.switches++;
    }
    front=app;
    app.rank=++order;
    app.box.style.zIndex=app.rank;
    app.box.hidden=false;
    paint();
    lifecycle(app,'activate');
    if(focus) app.title.focus({preventScroll:true});
  }
  function sendDraft(app){
    if(!app.pendingDraft || !app.ready) return;
    try{
      if(app.frame.contentWindow.location.pathname!=='/ai'){
        say('请先在 AI 对话窗口登录，再提交草稿。');
        return;
      }
      app.frame.contentWindow.postMessage({type:'esp32:ai-draft',text:app.pendingDraft},location.origin);
      app.pendingDraft='';
    }catch(e){say('AI 对话未就绪，草稿仍在桌面。');}
  }
  function hideWindow(app,close){
    if(app.release)app.release();
    lifecycle(app,close?'destroy':'suspend');
    if(close){
      app.box.remove();
      opened.delete(app.path);
      if(pins.has(app.path)){
        delete app.task.dataset.open;
        app.task.setAttribute('aria-pressed','false');
      }else app.task.remove();
    }else app.box.hidden=true;
    if(front===app){
      const next=Array.from(opened.values()).filter(function(item){return !item.box.hidden;})
        .sort(function(a,b){return b.rank-a.rank;})[0];
      front=next||null;
    }
    paint();
    (close?(front?front.title:start):app.task).focus({preventScroll:true});
  }
  function maximize(app){
    if(small.matches) return;
    const filled=app.box.classList.toggle('max');
    const label=filled?'还原窗口':'最大化';
    app.max.title=label;
    app.max.setAttribute('aria-label',label);
    app.max.setAttribute('aria-pressed',String(filled));
    focusWindow(app,false);
  }
  function place(app,x,y){
    const bounds=layer.getBoundingClientRect();
    app.box.style.setProperty('--x',Math.max(0,Math.min(bounds.width-app.box.offsetWidth,x))+'px');
    app.box.style.setProperty('--y',Math.max(0,Math.min(bounds.height-app.box.offsetHeight,y))+'px');
  }
  function drag(app,bar){
    let grab;
    bar.addEventListener('pointerdown',function(e){
      if(small.matches||app.box.classList.contains('max')||e.button!==0) return;
      grab={id:e.pointerId,x:e.clientX-app.box.offsetLeft,y:e.clientY-app.box.offsetTop};
      bar.setPointerCapture(e.pointerId);
      layer.classList.add('dragging');
    });
    bar.addEventListener('pointermove',function(e){
      if(grab&&grab.id===e.pointerId) place(app,e.clientX-grab.x,e.clientY-grab.y);
    });
    app.release=function(){
      if(!grab)return;
      const id=grab.id;
      grab=null;
      if(bar.hasPointerCapture(id))bar.releasePointerCapture(id);
      layer.classList.remove('dragging');
    };
    ['lostpointercapture','pointerup','pointercancel'].forEach(function(type){
      bar.addEventListener(type,function(e){if(grab&&e.pointerId===grab.id)app.release();});
    });
    bar.addEventListener('dblclick',function(){maximize(app);});
  }
  function createTask(link){
    const task=document.createElement('button');
    const name=link.querySelector('.app-label').textContent;
    const path=link.getAttribute('href');
    task.type='button';
    task.className='icon-btn desk-task';
    task.title=name;
    task.setAttribute('aria-label',name);
    task.setAttribute('aria-pressed','false');
    task.dataset.color=link.dataset.color;
    task.append(link.querySelector('.app-symbol').cloneNode(true));
    task.addEventListener('click',function(){
      const app=opened.get(path);
      if(!app) openApp(link,'');
      else if(front===app&&!app.box.hidden) hideWindow(app,false);
      else focusWindow(app,true);
    });
    dock.append(task);
    return task;
  }
  function openApp(link,text){
    const path=link.getAttribute('href');
    const existing=opened.get(path);
    if(existing){
      focusWindow(existing,true);
      if(text){existing.pendingDraft=text;sendDraft(existing);}
      return true;
    }
    if(!small.matches&&opened.size>=limit){
      say('已打开 3 个窗口。关闭一个窗口后再试。');
      return false;
    }
    const box=template.content.firstElementChild.cloneNode(true);
    const caption=box.querySelector('.win-caption');
    const title=caption.querySelector('h2');
    const frame=box.querySelector('iframe');
    const max=box.querySelector('[data-action=max]');
    const name=link.querySelector('.app-label').textContent;
    const symbol=link.querySelector('svg');
    const task=pins.get(path)||createTask(link);
    const app={path:path,box:box,title:title,frame:frame,task:task,max:max,pendingDraft:text,ready:false};
    box.setAttribute('aria-label',name);
    title.textContent=name;
    frame.title=name;
    box.querySelector('.desk-winbar a').href=path;
    caption.prepend(symbol.cloneNode(true));
    task.dataset.open='';
    box.addEventListener('pointerdown',function(){if(front!==app)focusWindow(app,false);});
    box.addEventListener('focusin',function(){if(front!==app)focusWindow(app,false);});
    box.querySelector('[data-action=min]').onclick=function(){hideWindow(app,false);};
    box.querySelector('[data-action=close]').onclick=function(){
      if(path==='/studio'||path==='/apps'){
        const editor=frame.contentDocument;
        if(editor&&(editor.documentElement.dataset.studioDirty==='true'||editor.documentElement.dataset.htmlDirty==='true')&&
           !window.confirm('关闭应用并放弃未保存的更改？')) return;
      }
      hideWindow(app,true);
    };
    max.onclick=function(){maximize(app);};
    drag(app,caption);
    frame.addEventListener('load',function(){
      app.ready=true;
      lifecycle(app,'mount');
      lifecycle(app,app===front?'activate':'suspend');
      try{
        const here=frame.contentWindow.location;
        if(here.origin===location.origin&&here.pathname==='/'){
          hideWindow(app,true);
          return;
        }
      }catch(e){}
      sendDraft(app);
    });
    frame.src=path;
    const stagger=opened.size;
    opened.set(path,app);
    layer.append(box);
    if(!small.matches) place(app,layer.clientWidth*0.035+stagger*14,8+stagger*8);
    focusWindow(app,true);
    return true;
  }
  document.addEventListener('click',function(e){
    const link=e.target.closest('a[data-window]');
    if(!link||e.defaultPrevented||e.button!==0||e.ctrlKey||e.metaKey||e.shiftKey||e.altKey) return;
    if(!canFrameChat&&(link.pathname==='/ai'||link.pathname==='/agent'))return;
    e.preventDefault();
    launcher.open=false;
    if(!openApp(link,'')) start.focus();
  });
  document.addEventListener('pointerdown',function(e){
    if(launcher.open&&!launcher.contains(e.target)) launcher.open=false;
  });
  document.addEventListener('keydown',function(e){
    if(e.key==='Escape'&&launcher.open){launcher.open=false;start.focus();}
  });
  window.addEventListener('resize',function(){
    paint();
    if(small.matches){
      if(layer.classList.contains('dragging'))recover();
      opened.forEach(function(app){if(app!==front&&!app.box.hidden){app.box.hidden=true;lifecycle(app,'suspend');}});
    }
    if(!small.matches) opened.forEach(function(app){
      if(!app.box.hidden&&!app.box.classList.contains('max')) place(app,app.box.offsetLeft,app.box.offsetTop);
    });
  });
  window.addEventListener('message',function(e){
    if(e.origin===location.origin&&front&&e.source===front.frame.contentWindow&&
       (front.path==='/ai'||front.path==='/agent')&&e.data&&e.data.type==='esp32:edit-html'&&typeof e.data.text==='string'){
      if(openApp(document.querySelector('.desk-shortcuts a[href="/studio"]'),'')){
        const f=opened.get('/studio').frame;
        const deliver=function(){try{f.contentWindow.acceptHtml(e.data.text);}catch(err){say('工作台加载失败，请复制代码');}};
        if(f.contentWindow.acceptHtml)deliver();else f.addEventListener('load',deliver,{once:true});
      }
      return;
    }
    const app=opened.get('/ai');
    if(e.origin===location.origin&&app&&e.source===app.frame.contentWindow&&
       e.data&&e.data.type==='esp32:ai-draft-ready'&&draft.value.trim()===e.data.text){
      draft.value='';
    }
  });
  draftForm.addEventListener('submit',function(e){
    e.preventDefault();
    const text=draft.value.trim();
    launcher.open=false;
    if(text)openApp(document.querySelector('.desk-shortcuts a[href="/ai"]'),text);
  });
  ['/ai','/agent'].forEach(function(path){
    const link=document.querySelector('.desk-shortcuts a[href="'+path+'"]');
    if(link&&canFrameChat) pins.set(path,createTask(link));
  });
  ['/chat','/music','/play'].forEach(function(path){
    const link=catalog.querySelector('a[href="'+path+'"]').cloneNode(true);
    link.title=link.querySelector('.app-label').textContent;
    link.setAttribute('aria-label',link.title);
    link.className='icon-btn';
    link.querySelector('.app-label').remove();
    dock.appendChild(link);
  });
  document.getElementById('closeApp').onclick=function(){
    if(front)front.box.querySelector('[data-action=close]').click();
  };
  home.onclick=function(e){
    if(!small.matches)return;
    e.preventDefault();
    launcher.open=false;
    if(front){hideWindow(front,!retained(front));home.focus({preventScroll:true});}
    else document.getElementById('desktopContent').scrollTop=0;
  };
  draftForm.hidden=!canFrameChat;
  const catalogController=new AbortController();
  const deadline=setTimeout(function(){catalogController.abort();},8000);
  fetch('/api/html?action=list',{signal:catalogController.signal}).then(function(r){return r.json();}).then(function(items){
    if(!Array.isArray(items))return;
    items.forEach(function(item){
      if(!Number.isInteger(item[0])||item[0]<1||item[0]>7)return;
      const icon=['/apps','/play','/music','/p'][item[2]]||'/apps';
      const a=catalog.querySelector('a[href="'+icon+'"]').cloneNode(true);
      a.href='/apps#run'+item[0];a.removeAttribute('data-window');a.removeAttribute('aria-current');
      let label='应用 '+item[0];
      try{label=decodeURIComponent(item[1])||label;}catch(e){}
      a.setAttribute('aria-label',label);a.querySelector('.app-label').textContent=label;
      catalog.appendChild(a.cloneNode(true));
      document.querySelector('.desk-shortcuts').appendChild(a);
    });
  }).catch(function(){}).finally(function(){clearTimeout(deadline)});
  const clock=document.getElementById('clock');
  function updateClock(){
    if(!document.hidden)clock.textContent=new Date().toLocaleTimeString('zh-CN',{hour:'2-digit',minute:'2-digit'});
  }
  updateClock();
  setInterval(updateClock,15000);
  document.addEventListener('visibilitychange',updateClock);
})();
</script>)JS";

void appendApp(String& out, const App& app) {
  out += F("<a class=\"desk-app\" data-color=\"");
  out += app.color;
  out += F("\" href=\"");
  out += app.path;
  out += '"';
  if (app.window) out += F(" data-window");
  out += F("><span class=\"app-symbol\">");
  UiKit::icon(out, app.icon);
  out += F("</span><span class=\"app-label\">");
  out += app.title;
  out += F("</span></a>");
}

}  // namespace

String DesktopPage::html(bool admin) {
  String out;
  out.reserve(UiKit::cssLength() + UiKit::scriptLength() + sizeof(kFrameCss) + sizeof(kDesktop) +
              sizeof(kDesktopScript) + (admin ? 11000 : 6500));
  out = F("<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
          "<title>ESP32 工作空间</title><link rel=\"icon\" href=\"/favicon.svg\">");
  // Keep the desktop readable even when a second HTTP request fails. Append
  // directly from flash without building a second stylesheet in RAM.
  out += UiKit::themeHead();
  out += F("<style>");
  out.concat(UiKit::css(), UiKit::cssLength());
  out += F("</style>");
  out += kFrameCss;
  out += kDesktop;
  String chip, apps, pinned, catalog;
  UiKit::icon(chip, "chip");
  UiKit::icon(apps, "apps");
  for (const App& app : kApps) {
    if (app.admin && !admin) continue;
    if (app.pinned || (!admin && !strcmp(app.path, "/apps"))) appendApp(pinned, app);
    appendApp(catalog, app);
  }
  out.replace("@@CHIP@@", chip);
  out.replace("@@APPS@@", apps);
  out.replace("@@SIZE@@", admin ? "" : " standard");
  out.replace("@@PINNED@@", pinned);
  out.replace("@@CATALOG@@", catalog);
  // Keep controls responsive even when a separate shell.js request stalls.
  out += F("<script>");
  out.concat(UiKit::script(), UiKit::scriptLength());
  out += F("</script>");
  out += kDesktopScript;
  out += F("</body></html>");
  return out;
}
