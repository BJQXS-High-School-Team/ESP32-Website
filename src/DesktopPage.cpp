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
    {"/play/archers", "弓箭手们", "archers", "amber", false, true, false},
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
body.desktop{--art:34%;--edge:4.5vw;--canvas-ink:var(--accent);height:var(--view,100vh);overflow:hidden;
  background:var(--side);display:flex;flex-direction:column;padding-left:var(--art);position:relative;
  --side:#16191f;--surface:#1f232c;--surface-2:#282e39;--text:#f2f4fb;--dim:#abb4c6;--line:#2e343f}
html[data-theme="light"] .desktop{--side:#f8f9fc;--surface:#fff;--surface-2:#e9edf5;--text:#192236;--dim:#5c6980;--line:#e1e6ee}
@media(prefers-color-scheme:light){html[data-theme="auto"] .desktop{--side:#f8f9fc;--surface:#fff;--surface-2:#e9edf5;--text:#192236;--dim:#5c6980;--line:#e1e6ee}}
.vista{position:absolute;left:0;top:0;bottom:0;width:var(--art);overflow:hidden;color:white;background:#283f59;pointer-events:none}
.vista>svg{display:block}
.almanac{position:absolute;left:0;right:0;top:11%;text-align:center;font-size:14px;letter-spacing:.06em}
#clock{display:block;font:300 7.7vw/1.12 "Helvetica Neue",Arial,sans-serif;letter-spacing:-.065em;margin:0 .055em 6px 0;font-variant-numeric:tabular-nums}
.signature{position:absolute;bottom:6%;left:0;right:0;display:flex;justify-content:center;align-items:center;font:600 16px Arial,sans-serif;letter-spacing:-.035em}
.signature svg{width:27px;margin-right:7px}
.desk-bar,.desk-foot,.desk-brand,.desk-tray,.desk-dock,.device-pair{display:flex;align-items:center;min-width:0}
.desk-bar,.desk-foot{margin:0 var(--edge);justify-content:space-between;flex:none}
.desk-bar{height:16vh;min-height:56px;max-height:112px}
.desk-brand{color:var(--text);font-weight:650;font-size:26px;letter-spacing:-.035em;white-space:nowrap;min-height:44px}
.desk-brand:hover{text-decoration:none}
.desk-brand span{overflow:hidden;text-overflow:ellipsis}
.desk-tray{margin-left:8px}
.desk-tray .icon-btn{width:44px;height:44px;flex:none;border-radius:50%;touch-action:manipulation}
#themeBtn{background:var(--surface-2)}
.desk-tray .icon-btn svg{width:20px;height:20px}
.desk-stage{flex:1;min-height:0;position:relative;isolation:isolate;display:flex}
.desk-content{width:100%;overflow-y:auto;overscroll-behavior:contain;display:flex}
.desk-shortcuts{width:100%;max-width:900px;margin:auto;display:flex;flex-wrap:wrap;justify-content:center;
  --cols:5;--tile:6.9vw;padding:0 2.5vw}
.desk-shortcuts.standard{--cols:4;--tile:7.2vw}
@media(min-width:760px) and (orientation:landscape){
  .desk-shortcuts.compact{--cols:6;--tile:6vw}
  .desk-shortcuts.compact .desk-app{font-size:12px}
}
.desk-app{display:flex;align-items:center;min-width:0;touch-action:manipulation;color:var(--text);font-size:14px}
.desk-app:hover{text-decoration:none}
.desk-shortcuts .desk-app{width:calc(100% / var(--cols));flex-direction:column;padding:4vh 2px;line-height:1.4;font-size:15px;font-weight:500}
.app-symbol{flex:none;display:grid;place-items:center}
.desk-shortcuts .app-symbol{width:var(--tile);height:var(--tile);max-width:86px;max-height:86px;overflow:hidden;border-radius:24%;margin-bottom:11px;
  box-shadow:0 1px 2px #11234c17,0 5px 11px #24385e16;transition:transform .14s}
.desk-shortcuts svg{width:100%;height:100%}
.desk-shortcuts .app-label{max-width:100%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.desk-shortcuts .desk-app:active .app-symbol{transform:scale(.93)}
@media(hover:hover){.desk-shortcuts .desk-app:hover .app-symbol{transform:translateY(-3px)}}
.desk-menu-apps .desk-app{padding:6px;border-radius:10px;min-height:48px;overflow-wrap:anywhere}
.desk-menu-apps .desk-app:hover{background:var(--surface-2)}
.desk-menu-apps .app-symbol{width:32px;height:32px;border-radius:9px;margin-right:9px;background:var(--surface-2);color:var(--accent)}
.desk-menu-apps svg{width:22px}
.desk-shortcuts a[data-slot] .app-symbol{background:linear-gradient(155deg,#749fff,#4058bf);color:white}
.desk-shortcuts a[data-kind="1"] .app-symbol{background:linear-gradient(155deg,#ac8bff,#6946d4)}
.desk-shortcuts a[data-kind="2"] .app-symbol{background:linear-gradient(155deg,#ff977f,#d54163)}
.desk-shortcuts a[data-kind="3"] .app-symbol{background:linear-gradient(155deg,#50c7b3,#097873)}
.desk-shortcuts a:not([data-art]) svg{width:60%}
.desk-prompt{display:flex;align-items:center;gap:8px;width:100%;padding:7px;border:1px solid var(--line);
  background:var(--side);border-radius:12px}
.desk-prompt:focus-within{border-color:var(--accent)}
.desk-prompt[hidden]{display:none}
.desk-prompt input{border:0;background:none;outline:none;min-width:0;width:100%;
  min-height:44px;padding:0 12px;font-size:16px}
.desk-prompt input::placeholder{color:var(--faint)}
.desk-prompt button{flex:none;min-height:44px;white-space:nowrap}
.desk-foot{height:14vh;min-height:56px;max-height:90px;--menu-bottom:calc(7vh + 28px);z-index:3;border-top:1px solid var(--line)}
.device-pair{color:var(--dim);font-size:12px;white-space:nowrap}
.device-pair .dev i{margin-right:6px}
.device-pair .dev{gap:0}
.desk-device{margin-left:14px;padding-left:14px;border-left:1px solid var(--line)}
.desk-dock{max-width:100%}
.desk-dock summary.btn{touch-action:none;background:none;min-height:44px;list-style:none;cursor:pointer;border:0;padding:0 4px;color:var(--text);font-size:14px;gap:0}
.desk-dock summary::-webkit-details-marker{display:none}
.desk-dock summary svg{width:18px;margin-right:7px}
.desk-dock details[open] summary,.desk-dock summary:hover{background:var(--surface-2)}
.desk-menu{position:fixed;right:var(--edge);bottom:var(--menu-bottom);width:460px;max-width:calc(100vw - 20px);
  max-height:calc(var(--view,100vh) - var(--menu-bottom) - 12px);overflow-y:auto;overscroll-behavior:contain;touch-action:pan-y;padding:12px;
  background:var(--surface);border:1px solid var(--line);border-radius:18px;box-shadow:0 14px 42px #09193033}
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
html.pad-gap .desk-winbar > *:not(:last-child),html.pad-gap .win-caption > *:not(:last-child){margin-right:6px}
.desk-running{margin-right:12px}
.desk-running .desk-task{padding:4px}
.desk-running .app-symbol{width:32px;height:32px;border-radius:8px;overflow:hidden}
.desk-running .app-symbol svg{width:22px;height:22px}
#closeApp{display:none}
body.desktop.working{padding-left:0}
.working .vista,.working .desk-content{display:none}
.working .desk-bar{height:44px;min-height:44px;margin:0 12px;border-bottom:1px solid var(--line)}
.working .desk-brand{font-size:15px;letter-spacing:0}
.working #themeBtn{background:none}
@media(max-height:480px){
  .desk-shortcuts .desk-app{padding:2.4vh 2px;font-size:13px}
  .desk-shortcuts .app-symbol{max-width:54px;max-height:54px;margin-bottom:8px}
  .desk-brand{font-size:21px}
  .signature{font-size:14px}.signature svg{width:22px}
  .almanac{font-size:12px;top:9%}
  #clock{font-size:15vh;margin-bottom:4px}
}
@media(max-width:720px){
  .desk-device{display:none}
  .desk-shortcuts .desk-app{font-size:12px}
}
@media(max-width:600px),(max-aspect-ratio:1/1){
  body.desktop{--art:0px;--edge:6vw}
  .vista{display:none}
  .desk-brand{font-size:21px}
  .desk-bar{height:11vh}.desk-foot{height:10vh;--menu-bottom:calc(5vh + 30px)}
  .desk-shortcuts,.desk-shortcuts.standard{--cols:4;--tile:13vw}
  .desk-shortcuts .desk-app{padding:3vh 2px}
  .desk-menu-apps .desk-app{font-size:12px}
}
@media(max-width:400px){
  .desk-shortcuts,.desk-shortcuts.standard{--cols:3}
  .desk-menu-apps{grid-template-columns:1fr}
}
@media(max-aspect-ratio:1/1) and (min-height:540px){
  .vista{display:block;position:relative;flex:none;width:100%;height:28vh;order:-1}
  .vista:after{content:"";position:absolute;top:0;bottom:0;left:0;right:0;background:linear-gradient(115deg,#112a4e91,transparent 65%)}
  .almanac{z-index:1;top:12%;left:6%;right:auto;text-align:left;text-shadow:0 1px 8px #0e233ea6;font-size:12px}
  #clock{font-size:12vw;margin-bottom:0}
  .signature{display:none}
  .desk-shortcuts,.desk-shortcuts.standard{--cols:4;--tile:12vw}
  .desk-shortcuts .desk-app{padding:3vh 2px}
  .working .vista{display:none}
}
@media(max-width:1024px),(pointer:coarse){
  .working .device-pair,.desk-winbar,.working .desk-running{display:none}
  .working .desk-bar{padding-left:44px}
  .working #closeApp{display:grid}
  .working .desk-foot{position:absolute;top:0;left:4px;margin:0;height:44px;min-height:44px;border:0}
  .working #deskStart{width:44px;padding:0;font-size:0;gap:0}
  .working #deskStart svg{margin:0}
  .working .desk-menu{left:8px;right:auto;top:48px;bottom:auto;max-height:calc(var(--view,100vh) - 56px)}
  .desktop .desk-window{left:0;top:0;width:100%;height:100%;border:0;border-radius:0;box-shadow:none}
}
</style>)CSS";

const char kDesktop[] = R"HTML(</head><body class="desktop">
<a class="skip" href="#workspace">跳到桌面</a>
<header class="desk-bar">
  <a id="homeLink" class="desk-brand" href="/"><span>工作空间</span></a>
  <div class="desk-tray">
    <div class="desk-running" id="deskRunning"></div>
    <button class="icon-btn" id="themeBtn" type="button" aria-label="切换主题">
      <svg id="icoMoon" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" aria-hidden="true"><path d="M20 14.5A8.5 8.5 0 0 1 9.5 4a7 7 0 1 0 10.5 10.5z"/></svg>
      <svg id="icoSun" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" aria-hidden="true" style="display:none"><circle cx="12" cy="12" r="4"/><path d="M12 2v3m0 14v3M2 12h3m14 0h3M5 5l2 2m10 10 2 2M5 19l2-2M17 7l2-2"/></svg>
    </button>
    <button id="closeApp" type="button" class="icon-btn" aria-label="关闭当前应用"><svg viewBox="0 0 24 24" stroke="currentColor" stroke-width="2"><path d="M5 5L19 19M5 19L19 5"/></svg></button>
  </div>
</header>
<aside class="vista" aria-label="本地时间">
  <svg viewBox="0 0 320 420" width="100%" height="100%" preserveAspectRatio="xMidYMid slice" aria-hidden="true">
    <defs>
      <linearGradient id="sky" x2="0" y2="1">
        <stop stop-color="#173354"/><stop offset=".27" stop-color="#708cae"/><stop offset=".46" stop-color="#ffc4a0"/><stop offset=".62" stop-color="#ffebbd"/>
      </linearGradient>
      <linearGradient id="lake" x2=".12" y2="1">
        <stop stop-color="#e3af9c"/><stop offset=".3" stop-color="#7887a0"/><stop offset="1" stop-color="#1b3750"/>
      </linearGradient>
      <linearGradient id="rock" x2=".5" y2="1">
        <stop stop-color="#505578"/><stop offset="1" stop-color="#aca1ac"/>
      </linearGradient>
      <path id="fir" d="M0 0l-3 13 2-1-5 11 3-1-5 10 4-1-6 11 4-2-6 12 10-3v7h4v-7l10 3-6-12 4 2-6-11 4 1-5-10 3 1-5-11 2 1Z"/>
      <g id="grove">
        <use href="#fir" transform="translate(0 12) scale(.72)"/><use href="#fir" x="12"/>
        <use href="#fir" transform="translate(21 20) scale(.6)"/><use href="#fir" x="32" y="6"/>
        <use href="#fir" transform="translate(42 9) scale(.86)"/>
      </g>
    </defs>
    <path fill="url(#sky)" d="M0 0h320v420H0z"/>
    <g fill="#fff" opacity=".7">
      <circle cx="43" cy="65" r=".9"/><circle cx="78" cy="32" r=".7"/><circle cx="267" cy="84" r="1"/><circle cx="212" cy="12" r=".8"/>
      <circle cx="65" cy="127" r=".65"/><circle cx="247" cy="38" r=".8"/><path d="M59 91l1 4 4 1-4 1-1 4-1-4-4-1 4-1z"/>
      <path d="M0 151l30 2 13 3 55 3H0zm320-19-32 3-10 3-43 2h85zM65 169h52l-37-2z" opacity=".35"/>
    </g>
    <circle fill="#ffdea9" opacity=".18" cx="229" cy="194" r="43"/>
    <circle fill="#ffedc4" opacity=".23" cx="229" cy="194" r="32"/>
    <circle fill="#fff4d2" cx="229" cy="194" r="22"/>
    <path fill="#bd93a0" d="M0 210l28-12 24 14 43-6 33-8 30 22 18-7 13 7 20-3 14-9 9 3 28-14 16 2 44-15v100H0z"/>
    <path fill="url(#rock)" d="M0 216l47-19 11 2 17-14 9-3 29-32 16 25 15 7 19 21 9 2 44 35 49 40H0z"/>
    <path fill="#ffe1c8" d="M113 150l16 25 15 7 19 21 9 2 44 35-52-27-11-1-19-25 6 18-20-22-5-19-9 15 3-16-19 22 5-11z"/>
    <path fill="#ffb799" d="M113 150l16 25 15 7 19 21-21-16-13-7-5-8 3 13-7-12zm13 40 8 13 24 26-22-16z"/>
    <path fill="#c6bcc7" d="M110 153l-25 36-10 3-30 22 24-22 12-7zm-10 35-7 18-38 21 26-20zm13-9-3 32-8 4z"/>
    <path fill="#777797" d="M320 189l-17 7-11-2-18 18-11 3-16 12-9-2-17 7-32 20-23 8 154 23z"/>
    <path fill="#ffd0ad" d="M292 194l-18 18-11 3-16 12 13-4 16-8z"/>
    <path fill="#4c6080" d="M0 191l37 25 16 3 42 25 27 5 53 22H0z"/>
    <path fill="#354f70" d="M320 217l-37 12-33 18-41 8-69 20h180z"/>
    <path fill="url(#lake)" d="M0 267h320v153H0z"/>
    <path fill="#ffdbb0" opacity=".8" d="M184 269h52l-29 2 16 2-33 1 18 3h-46l37-3-9-2 15-1zm-11 14h50l-26 2h-20zm0 10h28l-37 2zm-28 10h40l-14 2zm43 7h26l-32 1z"/>
    <path fill="#24415e" d="M0 218l49 22 22 14 52 11 32 5H0zm320 17-46 18-62 11-18 3h126z"/>
    <g fill="#1a344e"><use href="#grove" transform="translate(16 211) scale(.9)"/><use href="#grove" transform="translate(53 237) scale(.52)"/>
      <use href="#grove" transform="translate(84 251) scale(.32)"/><use href="#grove" transform="translate(289 230) scale(.66)"/>
      <use href="#grove" transform="translate(260 250) scale(.29)"/></g>
    <path fill="#152e46" d="M320 266l-50 12-27 2-40 13-12 5h129zm-320 0 55 13 22 12 51 12 18 11H0z"/>
    <path fill="#c6dded" opacity=".47" d="M98 280h55l-29 1zm67 8h-28l23 1zm30 15h45l-35 1zm-79 20h54l-42 2zm41 11h21l-25 1z"/>
    <g fill="#112940"><use href="#grove" transform="translate(259 230) scale(1.15)"/><use href="#grove" transform="translate(232 253) scale(.75)"/>
      <use href="#grove" transform="translate(58 261) scale(.85)"/><use href="#grove" transform="translate(12 220) scale(1.55)"/></g>
    <path fill="#081d32" d="M0 287l29 14 31 7 38 26 61 22 58-21 49-26 54-6v117H0z"/>
    <g fill="#081d32"><use href="#grove" transform="translate(18 205) scale(2.25)"/><use href="#grove" transform="translate(268 201) scale(2.1)"/>
      <use href="#grove" transform="translate(211 263) scale(1.53)"/><use href="#grove" transform="translate(99 296) scale(1.2)"/></g>
  </svg>
  <div class="almanac"><time id="clock"></time><div id="calendar"></div></div>
  <div class="signature"><svg viewBox="0 0 36 24" aria-hidden="true"><path fill="currentColor" d="M0 22 12 2h6L6 22zm10 0L22 2h3l11 20h-7l-6-11-6 11z"/></svg>Blackmi</div>
</aside>
<main class="desk-stage" id="workspace">
  <div class="desk-content" id="desktopContent">
    <nav class="desk-shortcuts@@SIZE@@" aria-label="常用应用">@@PINNED@@</nav>
  </div>
  <div class="desk-layer" id="deskLayer"></div>
</main>
<footer class="desk-foot">
  <div class="device-pair">
    <span class="dev" id="dev" data-state="warn" role="status"><i></i><span id="devTxt">正在连接</span></span>
    <span class="desk-device" id="devicePeer">ESP32-C5 状态未知</span>
  </div>
  <nav class="desk-dock" aria-label="任务栏">
    <details id="deskLauncher">
      <summary class="btn" id="deskStart" aria-label="所有应用">@@APPS@@ 全部应用</summary>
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
  // A tap during kinetic scrolling can stop the fling without generating
  // a click. Handle dismissal on the summary only, never on the list.
  start.addEventListener('touchend',function(e){
    if(!launcher.open||e.touches.length||!e.cancelable)return;
    e.preventDefault();
    launcher.open=false;
  },{passive:false});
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
    homeTitle.textContent=front?'‹ 桌面 · '+front.title.textContent:homeLabel;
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
      app.task.remove();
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
    task.append(catalog.querySelector('a[href="'+path+'"] .app-symbol').cloneNode(true));
    task.addEventListener('click',function(){
      const app=opened.get(path);
      if(!app)return;
      if(front===app&&!app.box.hidden) hideWindow(app,false);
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
    const symbol=catalog.querySelector('a[href="'+path+'"] svg');
    const task=createTask(link);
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
  document.getElementById('closeApp').onclick=function(){
    if(front)front.box.querySelector('[data-action=close]').click();
  };
  home.onclick=function(e){
    e.preventDefault();
    launcher.open=false;
    if(!small.matches){
      opened.forEach(function(app){
        if(!app.box.hidden)hideWindow(app,false);
      });
      home.focus({preventScroll:true});
      return;
    }
    if(front){hideWindow(front,!retained(front));home.focus({preventScroll:true});}
    else document.getElementById('desktopContent').scrollTop=0;
  };
  draftForm.hidden=!canFrameChat;
  const shortcuts=document.querySelector('.desk-shortcuts');
  let catalogController, catalogTime=0, lastCatalog;
  async function refreshCatalog(){
    if(catalogController)catalogController.abort();
    const controller=new AbortController();
    catalogController=controller;
    const deadline=setTimeout(function(){controller.abort();},8000);
    try{
      const r=await fetch('/api/html?action=list',{signal:controller.signal,cache:'no-store'});
      if(!r.ok||r.redirected)throw Error();
      const items=await r.json();
      if(controller.signal.aborted)return;
      if(!Array.isArray(items))throw Error();
      catalogTime=Date.now();
      const current=JSON.stringify(items);
      if(current===lastCatalog)return;
      const links=document.createDocumentFragment();
      items.forEach(function(item){
        if(!Array.isArray(item)||!Number.isInteger(item[0])||item[0]<1||item[0]>7)return;
        const icon=['/apps','/play','/music','/p'][item[2]]||'/apps';
        const a=catalog.querySelector('a[href="'+icon+'"]').cloneNode(true);
        a.href='/apps#run'+item[0];
        a.removeAttribute('data-window');
        a.dataset.slot=String(item[0]);
        a.dataset.kind=String(item[2]);
        let label='应用 '+item[0];
        try{label=decodeURIComponent(item[1]||'')||label;}catch(e){}
        a.setAttribute('aria-label',label);
        a.querySelector('.app-label').textContent=label;
        links.appendChild(a);
      });
      [catalog,shortcuts].forEach(function(list){
        list.querySelectorAll('a[data-slot]').forEach(function(a){a.remove();});
      });
      catalog.appendChild(links.cloneNode(true));
      shortcuts.appendChild(links);
      lastCatalog=current;
      shortcuts.classList.toggle('standard',shortcuts.children.length===8);
      shortcuts.classList.toggle('compact',shortcuts.children.length>10);
    }catch(e){
      if(catalogController===controller){
        catalogTime=0;
        say('应用列表未更新，请重新打开全部应用。');
      }
    }finally{
      clearTimeout(deadline);
      if(catalogController===controller)catalogController=null;
    }
  }
  window.addEventListener('workspace:catalog',refreshCatalog);
  launcher.addEventListener('toggle',function(){
    if(launcher.open&&!catalogController&&Date.now()-catalogTime>30000)refreshCatalog();
  });
  refreshCatalog();
  const clock=document.getElementById('clock');
  function updateClock(){
    if(document.hidden)return;
    const now=new Date();
    clock.textContent=('0'+now.getHours()).slice(-2)+':'+('0'+now.getMinutes()).slice(-2);
    document.getElementById('calendar').textContent=(now.getMonth()+1)+'月'+now.getDate()+'日  星期'+'日一二三四五六'[now.getDay()];
  }
  updateClock();
  setInterval(updateClock,15000);
  document.addEventListener('visibilitychange',updateClock);
})();
</script>)JS";

// Keep detailed artwork on the home screen only. The menu uses smaller line icons.
const char* tileArt(const char* name) {
  if (!strcmp(name, "ai")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-ai" x2=".2" y2="1"><stop stop-color="#78cfff"/><stop offset="1" stop-color="#1660e7"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-ai)"/><path fill="#fff" d="M29 9Q31 28 50 30Q31 32 29 53Q27 32 7 30Q27 28 29 9Z"/><path fill="#dcf9ff" d="M49 6Q50 14 58 15Q50 16 49 24Q48 16 40 15Q48 14 49 6ZM13 41Q14 47 20 48Q14 49 13 55Q12 49 6 48Q12 47 13 41Z"/></svg>)ICON";
  if (!strcmp(name, "studio")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-studio" x2=".2" y2="1"><stop stop-color="#a998ff"/><stop offset="1" stop-color="#5e43dc"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-studio)"/><path fill="#cfbaff" d="M7 39l25-13 25 13-25 14Z"/><path fill="#876aeb" d="M7 32l25-13 25 13-25 14Z"/><path fill="#fff" d="M7 24l25-13 25 13-25 14Z"/><path fill="#aa96fc" d="M23 24l9-5 9 5-9 5Z"/></svg>)ICON";
  if (!strcmp(name, "pulse")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-pulse" x2=".2" y2="1"><stop stop-color="#39465a"/><stop offset="1" stop-color="#0d1627"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-pulse)"/><path stroke="#667589" stroke-width=".7" d="M0 19h64M0 32h64M0 45h64M19 0v64M32 0v64M45 0v64"/><path stroke="#6ff3bc" stroke-width="4" stroke-linejoin="round" stroke-linecap="round" d="M7 34h11l7-18 10 32 7-21 4 7h11"/></svg>)ICON";
  if (!strcmp(name, "music")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-music" x2=".2" y2="1"><stop stop-color="#ff8d76"/><stop offset="1" stop-color="#e72c4c"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-music)"/><circle fill="#291f31" cx="32" cy="32" r="24"/><path fill="#514251" d="M32 32 12 19Q18 10 28 8zm0 0 20 13Q46 54 36 56Z"/><circle cx="32" cy="32" r="18" stroke="#ffffff36"/><circle fill="#ff735f" cx="32" cy="32" r="10"/><circle fill="#fff" cx="32" cy="32" r="3"/></svg>)ICON";
  if (!strcmp(name, "room")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-room" x2=".2" y2="1"><stop stop-color="#5cd9bd"/><stop offset="1" stop-color="#079482"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-room)"/><path fill="#acf4da" d="M55 49l2 7-10-4a17 15 0 1 1 8-3"/><path fill="#fff" d="M12 39l-3 9 12-5a20 17 0 1 0-9-4"/><path stroke="#189d8c" stroke-width="4.2" stroke-linecap="round" d="M19 27h.1m7 0h.1m7 0h.1"/></svg>)ICON";
  if (!strcmp(name, "play")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-play" x2=".2" y2="1"><stop stop-color="#ffc564"/><stop offset="1" stop-color="#ff803a"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-play)"/><path fill="#fff" d="M23 16h18q11 0 14 24 2 16-14 1H23Q7 56 9 40q3-24 14-24Z"/><path stroke="#353447" stroke-width="4" stroke-linecap="round" d="M17 29h11m-5.5-5.5v11"/><circle cx="40" cy="31" r="3.3" fill="#688fff"/><circle cx="46" cy="25" r="3.3" fill="#ff664e"/></svg>)ICON";
  if (!strcmp(name, "archers")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-archers" x2=".3" y2="1"><stop stop-color="#1c485b"/><stop offset="1" stop-color="#102136"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-archers)"/><path stroke="#ffca79" stroke-width="3.5" stroke-linecap="round" d="M12 16Q43 18 48 52"/><path stroke="#ffca79" stroke-width="1.6" d="M12 16v36h36"/><path stroke="white" stroke-width="3" stroke-linejoin="round" stroke-linecap="round" d="M12 52L51 13l-10 2m10-2-2 10"/></svg>)ICON";
  if (!strcmp(name, "blackmi")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-blackmi" x2=".2" y2="1"><stop stop-color="#404756"/><stop offset="1" stop-color="#0a0e18"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-blackmi)"/><path fill="#fff" d="M7 46l17-29h8L15 46zm14 0 17-29h4l16 29H48l-8-16-9 16Z"/></svg>)ICON";
  if (!strcmp(name, "apps")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-apps" x2=".2" y2="1"><stop stop-color="#f9fbff"/><stop offset="1" stop-color="#d8e1ee"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-apps)"/><rect x="12" y="12" width="18" height="18" rx="5" fill="#6088da"/><rect x="34" y="12" width="18" height="18" rx="5" fill="#fa8e6a"/><rect x="12" y="34" width="18" height="18" rx="5" fill="#40b49d"/><path stroke="#45577c" stroke-width="4" stroke-linecap="round" d="M36 43h14m-7-7v14"/></svg>)ICON";
  if (!strcmp(name, "book")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-book" x2=".2" y2="1"><stop stop-color="#ffd070"/><stop offset="1" stop-color="#f49322"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-book)"/><path fill="#fff" d="M10 16q10-4 20 2v32q-10-6-20-2zm44 0q-10-4-20 2v32q10-6 20-2z"/></svg>)ICON";
  if (!strcmp(name, "agent")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-agent" x2=".2" y2="1"><stop stop-color="#7796ff"/><stop offset="1" stop-color="#3654be"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-agent)"/><rect x="9" y="16" width="46" height="34" rx="14" fill="#fff"/><rect x="15" y="23" width="34" height="19" rx="9" fill="#1d2c62"/><path stroke="#75eaff" stroke-linecap="round" stroke-width="4" d="M25 30v5m14-5v5"/></svg>)ICON";
  if (!strcmp(name, "tasks")) return R"ICON(<svg viewBox="0 0 64 64" fill="none" aria-hidden="true"><defs><linearGradient id="tile-tasks" x2=".2" y2="1"><stop stop-color="#8acbff"/><stop offset="1" stop-color="#456ce7"/></linearGradient></defs><rect width="64" height="64" rx="15" fill="url(#tile-tasks)"/><rect fill="white" x="13" y="9" width="38" height="46" rx="8"/><path stroke-width="3" stroke-linecap="round" stroke="#5376e0" d="M21 22h1m6 0h14M21 32h1m6 0h14M21 42h1m6 0h14"/></svg>)ICON";
  return nullptr;
}

void appendApp(String& out, const App& app, bool featured = false) {
  const char* art = featured ? tileArt(app.icon) : nullptr;
  out += F("<a class=\"desk-app\" data-color=\"");
  out += app.color;
  out += F("\" href=\"");
  out += app.path;
  out += '"';
  if (art) out += F(" data-art");
  if (app.window) out += F(" data-window");
  out += F("><span class=\"app-symbol\">");
  if (art) out += art;
  else UiKit::icon(out, app.icon);
  out += F("</span><span class=\"app-label\">");
  out += app.title;
  out += F("</span></a>");
}

}  // namespace

String DesktopPage::html(bool admin) {
  String out;
  out.reserve(UiKit::cssLength() + UiKit::scriptLength() + sizeof(kFrameCss) + sizeof(kDesktop) +
              sizeof(kDesktopScript) + (admin ? 16800 : 11200));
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
  String apps, pinned, catalog;
  UiKit::icon(apps, "apps");
  for (const App& app : kApps) {
    if (app.admin && !admin) continue;
    if (app.pinned || (!admin && !strcmp(app.path, "/apps"))) appendApp(pinned, app, true);
    appendApp(catalog, app);
  }
  out.replace("@@APPS@@", apps);
  out.replace("@@SIZE@@", admin ? " compact" : "");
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
