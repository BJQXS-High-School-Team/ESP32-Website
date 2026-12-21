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
    {"/apps#run0", "Blackmi OS", "apps", "blue", false, true, false},
    {"/apps", "应用管理", "apps", "violet", false, false, true},
    {"/skills", "Skills", "skill", "amber", true, false, true},
    {"/web", "网页阅读", "page", "mint", true, false, true},
    {"/cloud", "云端仓库", "cloud", "blue", true, false, false},
    {"/backup", "存储与备份", "db", "coral", true, false, true},
    {"/config", "设备设置", "config", "mint", true, false, false},
    {"/accounts", "账户管理", "user", "violet", true, false, true},
};

const char kFrameCss[] = R"CSS(<style>
.desktop{--paper:#12242d;--wire:#294550;--wall:#101c24;--glow:#193640;
  --canvas-ink:#779ba3;--mint:#8de0d1;--blue:#a1c3ff;--violet:#cebaff;--amber:#f6cf93;--coral:#f5ada7;
  --bar:52px;display:flex;flex-direction:column;min-height:100vh;min-height:100dvh;
  background:var(--wall);overflow-wrap:anywhere}
html[data-theme="light"] .desktop{
  --paper:#e0eeed;--wire:#b5cfce;--wall:#e8f0ee;--glow:#d0e5e2;--canvas-ink:#49747a;
  --mint:#125e54;--blue:#304f8c;--violet:#61478b;--amber:#74501c;--coral:#894640}
@media(prefers-color-scheme:light){html[data-theme="auto"] .desktop{
  --paper:#e0eeed;--wire:#b5cfce;--wall:#e8f0ee;--glow:#d0e5e2;--canvas-ink:#49747a;
  --mint:#125e54;--blue:#304f8c;--violet:#61478b;--amber:#74501c;--coral:#894640}}
.desk-bar{height:var(--bar);flex:none;display:flex;align-items:center;justify-content:space-between;
  gap:12px;padding:0 3.4vw;padding:0 clamp(16px,3.4vw,52px);background:var(--side);border-bottom:1px solid var(--line)}
.desk-brand,.desk-tray{display:flex;align-items:center;gap:12px;min-width:0}
.desk-brand{color:var(--text);font-weight:650;text-decoration:none;white-space:nowrap}
.desk-brand:hover{text-decoration:none}
.desk-tray #clock{font:13px var(--mono);color:var(--dim);white-space:nowrap}
.desk-tray .dev{font-size:13px;white-space:nowrap}
.desk-tray .icon-btn{width:44px;height:44px}
.desk-tray .icon-btn svg{width:19px;height:19px}
.desk-stage{flex:1;position:relative;isolation:isolate;display:grid;align-items:center;min-width:0;
  padding:38px 8vw;padding:38px clamp(24px,8vw,132px);background:radial-gradient(ellipse at 76% 41%,var(--glow),transparent 55%)}
.desk-wall{position:absolute;top:0;right:0;bottom:0;left:0;overflow:hidden;z-index:-1;pointer-events:none;color:var(--wire);
  background-image:linear-gradient(to right,var(--wire) 1px,transparent 1px),
    linear-gradient(to bottom,var(--wire) 1px,transparent 1px);
  background-size:44px 44px;background-position:50%;opacity:.30;
  mask-image:linear-gradient(to right,transparent 14%,#000 70%)}
.desk-orbit{position:absolute;top:49%;right:9vw;right:clamp(12px,9vw,152px);width:37vw;max-width:540px;
  height:37vw;max-height:540px;transform:translateY(-50%);color:var(--canvas-ink);display:grid;place-items:center;
  border:1px solid var(--wire);border-radius:50%;z-index:-1;pointer-events:none}
.desk-orbit:before,.desk-orbit:after,.desk-orbit>span:before{content:"";position:absolute;border-radius:50%;
  top:10%;right:10%;bottom:10%;left:10%;border:1px solid var(--wire)}
.desk-orbit:after{top:22%;right:22%;bottom:22%;left:22%;border-style:dashed}
.desk-orbit>span{width:34%;height:34%;display:grid;place-items:center;border:1px solid var(--wire);
  border-radius:24%;background:var(--paper);box-shadow:0 0 0 14px var(--wall);transform:rotate(-16deg)}
.desk-orbit>span:before{top:7%;right:7%;bottom:7%;left:7%;border-radius:19%}
.desk-orbit svg{width:50%;transform:rotate(16deg)}
.desk-axis{position:absolute;right:0;top:50%;width:100%;height:1px;background:var(--wire);z-index:-1}
.desk-axis.vert{transform:rotate(90deg)}
.desk-content{width:100%;max-width:570px}
.desk-heading{margin-bottom:24px}
.desk-heading h1{font-size:4vw;font-size:clamp(34px,4vw,64px);line-height:1.12;letter-spacing:-.055em;font-weight:690}
.desk-heading p{margin:11px 0 0;color:var(--dim);font-size:15px}
.desk-prompt{display:flex;align-items:center;gap:8px;width:100%;padding:7px;border:1px solid var(--line);
  background:var(--side);border-radius:12px}
.desk-prompt:focus-within{border-color:var(--accent)}
.desk-prompt[hidden]{display:none}
.desk-prompt input{border:0;background:none;outline:none;min-width:0;width:100%;
  min-height:44px;padding:0 12px;font-size:16px}
.desk-prompt input::placeholder{color:var(--faint)}
.desk-prompt button{flex:none;min-height:44px;white-space:nowrap}
.desk-label{margin:28px 0 10px;color:var(--dim);font-weight:600;font-size:13px}
.desk-shortcuts{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:8px;max-width:530px}
.desk-app{display:flex;align-items:center;gap:10px;color:var(--text);min-width:0;min-height:52px;
  border:1px solid transparent;border-radius:10px;padding:6px;text-decoration:none;font-size:13px}
.desk-app:hover{background:var(--surface);border-color:var(--line);text-decoration:none}
.desk-app .app-symbol{display:grid;place-items:center;width:36px;height:36px;flex:none;border-radius:9px;
  color:var(--app-color,var(--accent));background:var(--surface-2);
  border:1px solid var(--line);border:1px solid color-mix(in srgb,var(--app-color,var(--accent)) 30%,var(--line))}
.app-symbol svg{width:22px;height:22px}
.desk-app[data-color=mint]{--app-color:var(--mint)} .desk-app[data-color=blue]{--app-color:var(--blue)}
.desk-app[data-color=violet]{--app-color:var(--violet)} .desk-app[data-color=amber]{--app-color:var(--amber)}
.desk-app[data-color=coral]{--app-color:var(--coral)}
.desk-shortcuts .desk-app{flex-direction:column;gap:8px;text-align:center;justify-content:center;
  padding:12px 4px;min-height:89px;background:var(--side);background:color-mix(in srgb,var(--side) 72%,transparent);border-color:var(--line)}
.desk-shortcuts .desk-app:hover{background:var(--surface-2);border-color:var(--canvas-ink)}
.desk-shortcuts .app-symbol{width:39px;height:39px}
.desk-foot{z-index:2;display:flex;justify-content:space-between;align-items:center;gap:10px;
  padding:8px 3.4vw calc(8px + env(safe-area-inset-bottom));padding:8px clamp(16px,3.4vw,52px) calc(8px + env(safe-area-inset-bottom));
  background:var(--side);border-top:1px solid var(--line);position:sticky;bottom:0}
.desk-dock{display:flex;align-items:center;gap:6px;min-width:0}
.desk-dock details{flex:none}
.desk-dock summary{list-style:none;min-height:44px}
.desk-dock summary::-webkit-details-marker{display:none}
.desk-dock summary svg{width:18px;height:18px}
.desk-dock details[open] summary{background:var(--surface-2);color:var(--accent);border-color:var(--line)}
.desk-menu{position:absolute;left:3.4vw;left:clamp(12px,3.4vw,52px);bottom:calc(100% + 9px);width:440px;max-width:calc(100vw - 24px);
  max-height:calc(100vh - 138px);max-height:min(520px,calc(100dvh - 138px));overflow:auto;overscroll-behavior:contain;padding:16px;
  background:var(--side);border:1px solid var(--line);border-radius:14px;box-shadow:0 14px 42px #0004}
.desk-menu-top{display:flex;align-items:center;justify-content:space-between;margin-bottom:10px}
.desk-menu h2{font-size:16px}
.desk-menu-apps{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:4px}
.desk-running{display:flex;align-items:center;gap:5px;min-width:0;overflow-x:auto;scrollbar-width:none}
.desk-running:empty{display:none}
.desk-running::-webkit-scrollbar{display:none}
.desk-task{width:44px;height:44px;position:relative;flex:none}
.desk-task:focus-visible{outline-offset:-3px}
.desk-task[data-open]:after{content:"";position:absolute;bottom:4px;width:6px;height:2px;border-radius:99px;background:var(--faint)}
.desk-task[aria-pressed=true]{background:var(--surface-2);color:var(--accent);border-color:var(--line)}
.desk-task[aria-pressed=true]:after{width:16px;background:var(--accent)}
.desk-device{font:12px var(--mono);color:var(--faint);white-space:nowrap}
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
.desk-notice{position:absolute;right:12px;bottom:calc(100% + 10px);max-width:calc(100vw - 24px);
  padding:9px 14px;color:var(--text);background:var(--side);border:1px solid var(--line);border-radius:8px}
.desk-notice:empty{display:none}
@media(max-width:900px){
  .desk-orbit{right:6%;top:40%}
  .desk-stage{padding-left:5vw;padding-right:5vw;padding-inline:clamp(18px,5vw,60px)}
}
@media(max-width:640px){
  .desk-tray{gap:4px}.desk-tray .dev{font-size:11px}.desk-tray #clock{display:none}
  .desk-stage{padding-top:24px;padding-bottom:24px;align-items:start}
  .desk-wall{mask-image:linear-gradient(to right,transparent,#000)}
  .desk-orbit{width:45vw;right:4%;top:122px;opacity:.65}
  .desk-heading h1{font-size:36px}
  .desk-heading p{font-size:13px}
  .desk-shortcuts{grid-template-columns:repeat(3,minmax(0,1fr))}
  .desk-window{top:0;right:0;bottom:0;left:0;width:100%;height:100%;border-radius:0}
  .desk-window:not(.front),.desk-winbar [data-action=max]{display:none}
  .desk-winbar{gap:3px}
  .desk-winbar .win-caption{cursor:auto;touch-action:auto}
  .desk-foot{padding-inline:12px;gap:6px}
  .desk-device{font-size:11px}
}
html.pad-gap .desk-brand > *:not(:last-child),html.pad-gap .desk-tray > *:not(:last-child){margin-right:12px}
html.pad-gap .desk-prompt > *:not(:last-child),html.pad-gap .desk-winbar > *:not(:last-child),html.pad-gap .win-caption > *:not(:last-child),html.pad-gap .desk-menu-apps .desk-app > *:not(:last-child),html.pad-gap .desk-foot > *:not(:last-child){margin-right:8px}
html.pad-gap .desk-dock > *:not(:last-child),html.pad-gap .desk-running > *:not(:last-child){margin-right:6px}
html.pad-gap .desk-shortcuts .desk-app > *:not(:last-child){margin-bottom:8px}
@media(max-width:450px){html.pad-gap .desk-device{display:none}}
@media(min-width:721px) and (max-height:640px){
  .desk-stage{padding:12px 5vw}
  .desk-heading{margin-bottom:10px}
  .desk-label{margin:12px 0 6px}
  .desk-shortcuts .desk-app{padding:6px 4px;min-height:72px}
}
@media(max-width:450px){.desk-foot:has(.desk-task[data-open]) .desk-device{display:none}}
@media(max-width:360px){.desk-foot .desk-device{display:none}}
#rail{display:none}
@media(max-width:1024px),(pointer:coarse){
  body.desktop{--rail:52px;--bar:40px;height:var(--view,100vh);min-height:0;overflow:hidden;padding-left:var(--rail)}
  body.wideRail{--rail:160px}
  .desk-foot,.desk-wall,.desk-orbit,.desk-heading,.desk-winbar{display:none}
  #rail{display:block;position:fixed;top:0;left:0;width:var(--rail);height:var(--view,100vh);
    overflow-y:auto;overflow-x:hidden;overscroll-behavior:contain;border-right:1px solid var(--line);background:var(--side)}
  #rail a,#expand{touch-action:manipulation;width:100%;min-height:44px;display:flex;align-items:center;padding:4px 7px}
  #expand{justify-content:center;border:0;background:transparent;color:var(--text);font-size:20px}
  #rail a[aria-current]{background:var(--surface-2)}
  body:not(.wideRail) #rail .app-label{display:none}
  .desktop .desk-stage{min-height:0;padding:0;display:block;overflow:auto;background:var(--bg)}
  .desk-content{margin:auto;padding:18px 22px;max-width:900px}
  .desktop .desk-prompt{background:var(--surface);padding:4px}
  .desktop .desk-label{margin:16px 0 8px}
  .desktop .desk-shortcuts{max-width:none;grid-template-columns:repeat(auto-fit,minmax(134px,1fr));gap:10px}
  .desktop .desk-shortcuts .desk-app{background:var(--surface);flex-direction:row;padding:8px 10px;min-height:56px;border:1px solid var(--line)}
  .desktop .desk-shortcuts .app-symbol{background:var(--app-color);color:var(--wall);border:none}
  .desktop .desk-bar{padding:0 14px}
  #rail .desk-app .app-symbol{border:none;background:transparent}
  #rail .desk-app{border:none}
  #rail .btn{font-size:12px}
  html.pad-gap .desktop .desk-shortcuts .app-symbol{margin:0 8px 0 0}
  #rail .app-symbol{margin:0}
  #rail a .app-label{margin-left:6px}
  .desktop .desk-app:active{background:var(--surface-2)}
  .working .desk-content{display:none}
  .desktop .desk-window{position:absolute;left:0;top:0;width:100%;height:100%;border:0;border-radius:0;box-shadow:none}
  .desktop .desk-window.front iframe{pointer-events:auto}
}
</style>)CSS";

const char kDesktop[] = R"HTML(</head><body class="desktop">
<a class="skip" href="#workspace">跳到桌面</a>
<header class="desk-bar">
  <a id="homeLink" class="desk-brand" href="/"><span class="mark">@@CHIP@@</span><span>ESP32 工作空间</span></a>
  <div class="desk-tray">
    <span class="dev" id="dev" data-state="warn" role="status"><i></i><span id="devTxt">正在连接</span></span>
    <time id="clock" aria-label="本地时间"></time>
    <button class="icon-btn" id="themeBtn" type="button" aria-label="切换主题">
      <svg id="icoMoon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" aria-hidden="true"><path d="M20 14.5A8.5 8.5 0 0 1 9.5 4a7 7 0 1 0 10.5 10.5z"/></svg>
      <svg id="icoSun" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" aria-hidden="true" style="display:none"><circle cx="12" cy="12" r="4"/><path d="M12 2v3m0 14v3M2 12h3m14 0h3M5 5l2 2m10 10 2 2M5 19l2-2M17 7l2-2"/></svg>
    </button>
  </div>
</header>
<main class="desk-stage" id="workspace">
  <div class="desk-wall" aria-hidden="true"></div>
  <div class="desk-orbit" aria-hidden="true"><i class="desk-axis"></i><i class="desk-axis vert"></i><span>@@CHIP@@</span></div>
  <div class="desk-content" id="desktopContent">
    <div class="desk-heading">
      <h1>工作台</h1>
      <p>在本机对话、查找资料和创作应用。</p>
    </div>
    <form class="desk-prompt" id="deskPrompt" action="/ai" hidden>
      <label class="sr" for="deskDraft">AI 对话草稿</label>
      <input id="deskDraft" placeholder="写下你想问的问题" autocomplete="off" required maxlength="4000">
      <button class="btn primary" type="submit">写入对话</button>
    </form>
    <h2 class="desk-label">常用应用</h2>
    <nav class="desk-shortcuts" aria-label="常用应用">@@PINNED@@</nav>
  </div>
  <div class="desk-layer" id="deskLayer"></div>
</main>
<footer class="desk-foot">
  <nav class="desk-dock" aria-label="任务栏">
    <details id="deskLauncher">
      <summary class="btn" id="deskStart">@@APPS@@ 应用</summary>
      <div class="desk-menu">
        <div class="desk-menu-top"><h2>所有应用</h2><a class="btn ghost sm" href="/api/logout">退出登录</a></div>
        <div class="desk-menu-apps">@@CATALOG@@</div>
      </div>
    </details>
    <div class="desk-running" id="deskRunning"></div>
  </nav>
  <span class="desk-device" id="devicePeer">ESP32-C5 状态未知</span>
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
  const rail=document.createElement('nav');
  rail.id='rail';
  rail.setAttribute('aria-label','应用导航');
  rail.innerHTML='<button type="button" id="expand" aria-expanded="false" aria-label="展开导航"><svg width="20" height="20" viewBox="0 0 20 20" stroke="currentColor" stroke-width="1.7"><path d="M2 4H18M2 10H18M2 16H18"/></svg></button>';
  document.querySelectorAll('.desk-menu-apps a').forEach(function(a){
    const link=a.cloneNode(true);
    link.setAttribute('aria-label',a.textContent);
    rail.appendChild(link);
  });
  rail.appendChild(document.querySelector('.desk-menu-top a').cloneNode(true));
  document.body.appendChild(rail);
  const toggle=rail.firstChild;
  toggle.onclick=function(){
    toggle.setAttribute('aria-expanded',String(document.body.classList.toggle('wideRail')));
  };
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
  ['blur','pagehide','pageshow','touchcancel','pointercancel'].forEach(function(type){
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
    rail.querySelectorAll('a').forEach(function(a){
      if(front&&front.path===a.pathname)a.setAttribute('aria-current','page');
      else a.removeAttribute('aria-current');
    });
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
    task.append(link.querySelector('svg').cloneNode(true));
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
      if(path==='/studio'){
        const editor=frame.contentDocument;
        if(editor&&(editor.documentElement.dataset.studioDirty==='true'||editor.documentElement.dataset.htmlDirty==='true')&&
           !window.confirm('关闭应用工作台并放弃未保存的更改？')) return;
      }
      hideWindow(app,true);
    };
    max.onclick=function(){maximize(app);};
    if(!small.matches)drag(app,caption);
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
    if(small.matches){
      recover();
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
    if(text)openApp(document.querySelector('.desk-shortcuts a[href="/ai"]'),text);
  });
  ['/ai','/agent'].forEach(function(path){
    const link=document.querySelector('.desk-shortcuts a[href="'+path+'"]');
    if(link&&canFrameChat) pins.set(path,createTask(link));
  });
  document.getElementById('homeLink').onclick=function(e){
    if(small.matches&&front){e.preventDefault();hideWindow(front,!retained(front));}
  };
  draftForm.hidden=!canFrameChat;
  const catalogController=new AbortController();
  const deadline=setTimeout(function(){catalogController.abort();},8000);
  fetch('/api/html?action=list',{signal:catalogController.signal}).then(function(r){return r.json();}).then(function(items){
    if(!Array.isArray(items))return;
    items.forEach(function(item){
      if(!Number.isInteger(item[0])||item[0]<1||item[0]>7)return;
      const icon=['/apps','/play','/music','/p'][item[2]]||'/apps';
      const a=rail.querySelector('a[href="'+icon+'"]').cloneNode(true);
      a.href='/apps#run'+item[0];a.removeAttribute('data-window');a.removeAttribute('aria-current');
      const label=decodeURIComponent(item[1])||'应用 '+item[0];
      a.setAttribute('aria-label',label);a.querySelector('.app-label').textContent=label;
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
  out.reserve(UiKit::cssLength() + sizeof(kFrameCss) + sizeof(kDesktop) +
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
    if (app.pinned) appendApp(pinned, app);
    appendApp(catalog, app);
  }
  out.replace("@@CHIP@@", chip);
  out.replace("@@APPS@@", apps);
  out.replace("@@PINNED@@", pinned);
  out.replace("@@CATALOG@@", catalog);
  out += F("<script src=\"/shell.js?v=3\"></script>");
  out += kDesktopScript;
  out += F("</body></html>");
  return out;
}
