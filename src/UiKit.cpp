#include "UiKit.h"
#include "UserService.h"

namespace {

// ---------------------------------------------------------------- tokens + css
//
// 一份 CSS，服务在 /ui.css。它做四件事：设计 tokens（深色、浅色默认、跟随系统）、
// 应用壳层（侧栏 + 顶栏 + 内容区，三档断点）、基础组件（按钮/输入/卡片/表格/
// 提示/空态……）、以及可访问性（可见焦点、44 px 触控、prefers-reduced-motion）。
//
// 为什么不是一堆页面各自的内联样式：14 个页面各有自己的一套配色，同一个"次要文字"
// 在四个文件里是四个灰值，改一次颜色要改十几次——这就是这次重构的起点。
const char kCss[] = R"CSS(:root{
  color-scheme:dark;
  --bg:#111a20; --side:#0c141a; --surface:#17232b; --surface-2:#1e3039; --line:#2e424e;
  --text:#eaf3f4; --dim:#a7bac2; --faint:#879fa9; --accent:#8de0d1; --accent-ink:#102621;
  --ok:#55b995; --warn:#d8ac61; --bad:#e16d72;
  --r-sm:8px; --r:10px; --r-lg:14px; --r-pill:999px;
  --s-1:4px; --s-2:8px; --s-3:12px; --s-4:16px; --s-5:24px; --s-6:32px;
  --side-w:236px; --side-w-min:64px; --main-max:1100px;
  --fs-xs:12px; --fs-sm:13px; --fs:15px; --fs-lg:17px; --fs-xl:22px;
  --shadow:0 1px 2px rgba(0,0,0,.28);
  --font:system-ui,"Segoe UI","PingFang SC","Microsoft YaHei",sans-serif;
  --mono:ui-monospace,SFMono-Regular,"Cascadia Mono","Consolas",monospace;
}
html[data-theme="light"]{
  color-scheme:light;
  --bg:#f3f5f9; --side:#fafbfc; --surface:#fff; --surface-2:#e7edf7; --line:#d6deeb;
  --text:#182439; --dim:#465773; --faint:#50637b; --accent:#235fac; --accent-ink:#fff;
  --ok:#1f8f6b; --warn:#9a6d15; --bad:#c0454a;
  --shadow:0 1px 2px rgba(16,18,22,.06);
}
@media (prefers-color-scheme:light){
  html[data-theme="auto"]{
    color-scheme:light;
    --bg:#f3f5f9; --side:#fafbfc; --surface:#fff; --surface-2:#e7edf7; --line:#d6deeb;
    --text:#182439; --dim:#465773; --faint:#50637b; --accent:#235fac; --accent-ink:#fff;
    --ok:#1f8f6b; --warn:#9a6d15; --bad:#c0454a;
    --shadow:0 1px 2px rgba(16,18,22,.06);
  }
}

*,*::before,*::after{box-sizing:border-box}
html,body{height:100%;overscroll-behavior-y:none}
/* Keep native WebView away from both refresh edges. Content scrolls inside body. */
html.wv-scroll{overflow-y:scroll}
html.wv-scroll:before,html.wv-scroll:after{content:"";display:block;height:3px}
html.wv-scroll body{overflow-y:auto;overscroll-behavior-y:none}
html.wv-scroll body.desktop{overflow:hidden}
body{margin:0;background:var(--bg);color:var(--text);font:var(--fs)/1.6 var(--font);
  -webkit-text-size-adjust:100%;text-rendering:optimizeLegibility}
h1,h2,h3,h4{margin:0;font-weight:650;letter-spacing:-.01em}
h1{font-size:var(--fs-xl)} h2{font-size:var(--fs-lg)} h3{font-size:var(--fs)}
p{margin:0 0 var(--s-3)}
a{color:var(--accent);text-decoration:none}
a:hover{text-decoration:underline}
img,svg{max-width:100%}
button,input,select,textarea{font:inherit;color:inherit}
:focus-visible{outline:2px solid var(--accent);outline-offset:2px;border-radius:var(--r-sm)}
::selection{background:rgba(98,200,212,.28)}
.skip{position:absolute;left:-9999px;top:0;background:var(--accent);color:var(--accent-ink);
  padding:10px 14px;border-radius:0 0 var(--r) 0;z-index:100}
.skip:focus{left:0}
.muted{color:var(--dim)} .faint{color:var(--faint)} .mono{font-family:var(--mono);font-size:var(--fs-sm)}
.nowrap{white-space:nowrap} .grow{flex:1;min-width:0} .right{margin-left:auto}
.hide{display:none!important}
.sr{position:absolute;width:1px;height:1px;overflow:hidden;clip:rect(0 0 0 0);white-space:nowrap}

/* ------------------------------------------------------------ app shell */
.shell{display:grid;grid-template-columns:var(--side-w) minmax(0,1fr);min-height:100vh;min-height:100dvh}
.side{background:var(--side);border-right:1px solid var(--line);display:flex;flex-direction:column;
  position:sticky;top:0;height:100vh;height:var(--view,100vh);min-height:0;overflow:hidden}
.side-inner>*{flex-shrink:0}
.side-inner{min-height:0;overscroll-behavior:contain;display:flex;flex-direction:column;gap:var(--s-3);padding:var(--s-4) var(--s-3);
  height:100%;overflow-y:auto;overflow-x:hidden;touch-action:pan-y;scrollbar-width:thin}
.side-inner::-webkit-scrollbar{width:4px}
.side-inner::-webkit-scrollbar-thumb{background:var(--line);border-radius:4px}
.side-inner .nav-link,.top .icon-btn{touch-action:manipulation}
.brand{display:flex;align-items:center;gap:var(--s-2);padding:0 var(--s-1) var(--s-1)}
.brand-link{display:flex;align-items:center;gap:10px;min-width:0;color:inherit;text-decoration:none}
.brand-link:hover{text-decoration:none}
.mark{width:32px;height:32px;flex:0 0 auto;border-radius:8px;display:grid;place-items:center;
  background:var(--surface-2);border:1px solid var(--line);color:var(--accent)}
.mark svg{width:20px;height:20px}
.brand-t{font-weight:650;font-size:var(--fs);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.brand-t em{font-style:normal;color:var(--dim);font-weight:500}
.side-toggle{margin-left:auto}
.new{display:flex;align-items:center;justify-content:center;gap:8px;min-height:40px;padding:0 12px;
  border-radius:var(--r);background:var(--accent);color:var(--accent-ink);font-weight:650;
  font-size:var(--fs-sm);text-decoration:none;border:1px solid transparent}
.new:hover{filter:brightness(1.06);text-decoration:none}
.nav{display:flex;flex-direction:column;gap:var(--s-4);margin-top:var(--s-1)}
.nav-group{display:flex;flex-direction:column;gap:2px}
.nav-h{font-size:11px;letter-spacing:.08em;text-transform:uppercase;color:var(--faint);
  padding:6px 8px 2px}
.nav-link{display:flex;align-items:center;gap:10px;min-height:38px;padding:0 8px;border-radius:var(--r-sm);
  color:var(--dim);font-size:var(--fs-sm);text-decoration:none;border:1px solid transparent}
.nav-link svg{width:18px;height:18px;flex:0 0 auto;opacity:.85}
.nav-link:hover{background:var(--surface-2);color:var(--text);text-decoration:none}
.nav-link[aria-current="page"]{background:var(--surface-2);color:var(--text);border-color:var(--line);
  font-weight:600}
.nav-link[aria-current="page"] svg{opacity:1;color:var(--accent)}
.nav-t{white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.side-foot{margin-top:auto;padding-top:var(--s-3);border-top:1px solid var(--line);
  display:flex;align-items:center;gap:var(--s-2);font-size:var(--fs-xs);color:var(--dim)}
.dev{display:inline-flex;align-items:center;gap:6px;min-width:0}
.dev i{width:7px;height:7px;border-radius:50%;background:var(--faint);flex:0 0 auto}
.dev[data-state="ok"] i{background:var(--ok)} .dev[data-state="bad"] i{background:var(--bad)}
.dev[data-state="warn"] i{background:var(--warn)}

.body{display:flex;flex-direction:column;min-width:0}
.top{position:sticky;top:0;z-index:20;display:flex;align-items:center;gap:var(--s-2);
  min-height:56px;padding:8px var(--s-5);background:var(--side);border-bottom:1px solid var(--line)}
.crumb{display:flex;align-items:center;gap:8px;font-size:var(--fs-sm);color:var(--dim);min-width:0}
.crumb strong{color:var(--text);font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.crumb .sep{color:var(--faint)}
.top-actions{display:flex;align-items:center;gap:var(--s-2);margin-left:auto}
.main{width:100%;max-width:var(--main-max);padding:var(--s-5);flex:1;min-width:0;margin-left:auto;margin-right:auto}
.main.wide{max-width:none}

/* ------------------------------------------------------------ components */
.btn{display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:38px;
  padding:0 14px;border-radius:var(--r-sm);border:1px solid var(--line);background:var(--surface);
  color:var(--text);font-size:var(--fs-sm);font-weight:550;cursor:pointer;text-decoration:none;
  transition:background .15s,border-color .15s,color .15s}
.btn:hover{background:var(--surface-2);border-color:var(--faint);text-decoration:none}
.btn:disabled,.btn[aria-disabled="true"]{opacity:.55;cursor:not-allowed}
.btn.primary{background:var(--accent);border-color:transparent;color:var(--accent-ink);font-weight:650}
.btn.primary:hover{filter:brightness(1.06);background:var(--accent)}
.btn.ghost{background:transparent;border-color:transparent;color:var(--dim)}
.btn.ghost:hover{color:var(--text);background:var(--surface-2)}
.btn.danger{color:var(--bad);border-color:color-mix(in srgb,var(--bad) 40%,var(--line))}
.btn.danger:hover{background:color-mix(in srgb,var(--bad) 12%,transparent)}
.btn.sm{min-height:32px;padding:0 10px;font-size:var(--fs-xs)}
.icon-btn{display:inline-grid;place-items:center;width:38px;height:38px;border-radius:var(--r-sm);
  border:1px solid transparent;background:transparent;color:var(--dim);cursor:pointer}
.icon-btn:hover{background:var(--surface-2);color:var(--text)}
.icon-btn svg{width:18px;height:18px}
#drawerBtn{display:none}

.field{display:flex;flex-direction:column;gap:6px;min-width:0}
.field > label,.label{font-size:var(--fs-xs);color:var(--dim);font-weight:550}
.input,.select,.textarea{width:100%;min-height:40px;padding:8px 12px;border-radius:var(--r-sm);
  border:1px solid var(--line);background:var(--surface);color:var(--text);font-size:var(--fs-sm)}
.textarea{min-height:88px;resize:vertical;line-height:1.55}
.input:hover,.select:hover,.textarea:hover{border-color:var(--faint)}
.input:focus,.select:focus,.textarea:focus{outline:none;border-color:var(--accent);
  box-shadow:0 0 0 3px color-mix(in srgb,var(--accent) 22%,transparent)}
.input::placeholder,.textarea::placeholder{color:var(--faint)}
.select{appearance:none;background-image:linear-gradient(45deg,transparent 50%,var(--dim) 50%),
  linear-gradient(135deg,var(--dim) 50%,transparent 50%);
  background-position:calc(100% - 16px) 17px,calc(100% - 11px) 17px;background-size:5px 5px;
  background-repeat:no-repeat;padding-right:34px}
input[type="checkbox"],input[type="radio"]{width:18px;height:18px;min-width:18px;accent-color:var(--accent)}
.hint{font-size:var(--fs-xs);color:var(--faint)}
.err{font-size:var(--fs-xs);color:var(--bad)}

.card{background:var(--surface);border:1px solid var(--line);border-radius:var(--r);
  padding:var(--s-4);box-shadow:var(--shadow)}
.card > h2,.card-h{display:flex;align-items:center;gap:var(--s-2);margin:0 0 var(--s-3);
  font-size:var(--fs-sm);font-weight:650;letter-spacing:.01em}
.card-h .right{margin-left:auto;font-weight:400;color:var(--dim);font-size:var(--fs-xs)}
.card-h .right a{color:var(--dim)}
.grid{display:grid;gap:var(--s-3);grid-template-columns:repeat(auto-fit,minmax(240px,1fr))}
.grid.two{grid-template-columns:repeat(auto-fit,minmax(320px,1fr))}
.stack{display:flex;flex-direction:column;gap:var(--s-3)}
.row{display:flex;align-items:center;gap:var(--s-2);flex-wrap:wrap}
.row.between{justify-content:space-between}

.kpi{display:flex;flex-direction:column;gap:2px}
.kpi .k{font-size:var(--fs-xs);color:var(--dim)}
.kpi .v{font-size:var(--fs-xl);font-weight:650;font-variant-numeric:tabular-nums}
.kpi .s{font-size:var(--fs-xs);color:var(--faint)}

.badge{display:inline-flex;align-items:center;gap:6px;padding:2px 8px;border-radius:var(--r-pill);
  border:1px solid var(--line);font-size:var(--fs-xs);color:var(--dim);background:var(--surface-2)}
.badge.ok{color:var(--ok);border-color:color-mix(in srgb,var(--ok) 38%,var(--line))}
.badge.warn{color:var(--warn);border-color:color-mix(in srgb,var(--warn) 38%,var(--line))}
.badge.bad{color:var(--bad);border-color:color-mix(in srgb,var(--bad) 38%,var(--line))}
.badge.accent{color:var(--accent);border-color:color-mix(in srgb,var(--accent) 40%,var(--line))}
.chip{display:inline-flex;align-items:center;gap:6px;padding:6px 10px;border-radius:var(--r-pill);
  border:1px solid var(--line);background:var(--surface);color:var(--dim);font-size:var(--fs-xs)}
.chip[aria-pressed="true"],.chip.on{color:var(--text);border-color:var(--accent)}

.table{width:100%;border-collapse:collapse;font-size:var(--fs-sm)}
.table th,.table td{padding:9px 10px;text-align:left;border-bottom:1px solid var(--line);
  vertical-align:top}
.table th{font-size:var(--fs-xs);color:var(--dim);font-weight:600;white-space:nowrap}
.table tr:last-child td{border-bottom:0}
.table .num{text-align:right;font-variant-numeric:tabular-nums}

.tabs{display:flex;gap:var(--s-1);border-bottom:1px solid var(--line);margin-bottom:var(--s-3);
  overflow-x:auto;scrollbar-width:none}
.tab{appearance:none;border:0;background:transparent;color:var(--dim);padding:10px 12px;
  font-size:var(--fs-sm);font-weight:550;cursor:pointer;border-bottom:2px solid transparent;
  white-space:nowrap}
.tab:hover{color:var(--text)}
.tab[aria-selected="true"]{color:var(--text);border-bottom-color:var(--accent)}
.tab:focus-visible{outline-offset:-4px}

.empty{display:flex;flex-direction:column;align-items:center;gap:var(--s-2);padding:var(--s-6) var(--s-4);
  text-align:center;color:var(--dim);font-size:var(--fs-sm)}
.empty b{color:var(--text);font-size:var(--fs);font-weight:600}
.skeleton{background:linear-gradient(90deg,var(--surface-2),var(--surface),var(--surface-2));
  background-size:200% 100%;animation:shimmer 1.4s linear infinite;border-radius:var(--r-sm);height:14px}
@keyframes shimmer{from{background-position:200% 0}to{background-position:-200% 0}}

.toast{position:fixed;left:50%;bottom:24px;transform:translateX(-50%) translateY(12px);
  background:var(--surface);border:1px solid var(--line);color:var(--text);padding:10px 16px;
  border-radius:var(--r);box-shadow:var(--shadow);font-size:var(--fs-sm);z-index:80;
  opacity:0;pointer-events:none;transition:opacity .18s,transform .18s;max-width:520px;max-width:min(92vw,520px)}
.toast.show{opacity:1;transform:translateX(-50%) translateY(0)}
.toast.bad{border-color:color-mix(in srgb,var(--bad) 50%,var(--line));color:var(--bad)}

.drawer-backdrop{touch-action:none;position:fixed;top:0;right:0;bottom:0;left:0;background:rgba(6,8,11,.55);z-index:40;display:none}
@media(max-width:1024px){body[data-drawer="open"] .drawer-backdrop{display:block}}

/* ------------------------------------------------------------ responsive */
@media (max-width:1180px){ :root{--main-max:920px} }
@media (max-width:1024px){
  .shell{grid-template-columns:minmax(0,1fr)}
  .side{position:fixed;left:0;top:0;bottom:0;width:var(--side-w);z-index:50;
    transform:translateX(-100%);visibility:hidden;pointer-events:none;transition:transform .15s ease;
    box-shadow:var(--shadow)}
  body[data-drawer="open"] .side{transform:none;visibility:visible;pointer-events:auto}
  #drawerBtn{display:inline-grid}
  .side-toggle{display:none}
  .top{padding:8px var(--s-4)}
  .main{padding:var(--s-4)}
}
@media (max-width:640px){
  :root{--fs:14px;--fs-xl:19px;--fs-lg:16px}
  .top{padding:6px var(--s-3);min-height:52px}
  .main{padding:var(--s-3) var(--s-3) var(--s-6)}
  .grid,.grid.two{grid-template-columns:minmax(0,1fr)}
  .toast{left:12px;right:12px;transform:none;bottom:12px;max-width:none}
  .toast.show{transform:none}
}
/* 侧栏折叠：只留图标，提示用 title；窄屏不折叠（改用抽屉） */
@media(min-width:1025px){
html[data-side="collapsed"] .shell{grid-template-columns:var(--side-w-min) minmax(0,1fr)}
html[data-side="collapsed"] .brand-t,
html[data-side="collapsed"] .nav-h,
html[data-side="collapsed"] .nav-t,
html[data-side="collapsed"] .new span,
html[data-side="collapsed"] .side-foot .dev span{display:none}
html[data-side="collapsed"] .new{min-height:40px;padding:0}
html[data-side="collapsed"] .side-inner{padding:var(--s-4) 8px;align-items:stretch}
html[data-side="collapsed"] .nav-link{justify-content:center;padding:0}
html[data-side="collapsed"] .side-foot{flex-direction:column;gap:6px}
}
html[data-embedded] .shell{display:block}
html[data-embedded] .shell>.side,html[data-embedded] .shell>.body>.top{display:none}
html[data-embedded] .shell>.body>.main{max-width:none}
html[data-embedded] .agwrap{height:calc(100vh - 48px);height:calc(100dvh - 48px);min-height:0}

@media(max-height:640px){
  .shell .body>.top{min-height:40px;padding:0 12px}
  .top .icon-btn{width:40px;height:40px}
  .shell .main{padding:10px 14px;min-height:0}
  .shell .card{padding:12px;box-shadow:none}
  .shell .btn,.shell .nav-link{min-height:40px}
  .shell .stack{gap:10px}
  .shell .grid{gap:12px}
  html[data-embedded] .agwrap{height:calc(var(--view,100vh) - 20px)}
}
@media (prefers-reduced-motion:reduce){
  *,*::before,*::after{animation-duration:.01ms!important;animation-iteration-count:1!important;
    transition-duration:.01ms!important}
}
html.pad-gap .brand > *:not(:last-child),html.pad-gap .top > *:not(:last-child),html.pad-gap .top-actions > *:not(:last-child),html.pad-gap .row > *:not(:last-child),html.pad-gap .btn > *:not(:last-child),html.pad-gap .crumb > *:not(:last-child),html.pad-gap .card-h > *:not(:last-child),html.pad-gap .new > *:not(:last-child),html.pad-gap .kb .kb-search > *:not(:last-child),html.pad-gap .wf .acts > *:not(:last-child),html.pad-gap #mon .k > *:not(:last-child),html.pad-gap #cl .cfrow > *:not(:last-child),html.pad-gap #cl .ops > *:not(:last-child),html.pad-gap .bar > *:not(:last-child),html.pad-gap .wrap .f > *:not(:last-child),html.pad-gap .ver > *:not(:last-child),html.pad-gap .toolbar > *:not(:last-child),html.pad-gap .chips > *:not(:last-child){margin-right:8px}
html.pad-gap .brand-link > *:not(:last-child),html.pad-gap .nav-link > *:not(:last-child),html.pad-gap .skill > *:not(:last-child),html.pad-gap .app .head > *:not(:last-child),html.pad-gap .wf .head > *:not(:last-child){margin-right:10px}
html.pad-gap .badge > *:not(:last-child),html.pad-gap .dev > *:not(:last-child),html.pad-gap .chip > *:not(:last-child),html.pad-gap .tabs > *:not(:last-child),html.pad-gap label.chk > *:not(:last-child){margin-right:6px}
html.pad-gap .side-inner > *:not(:last-child),html.pad-gap .stack > *:not(:last-child),html.pad-gap .nav > *:not(:last-child),html.pad-gap #cl > *:not(:last-child),html.pad-gap .otawrap > *:not(:last-child){margin-bottom:12px}
html.pad-gap .field > *:not(:last-child),html.pad-gap .empty > *:not(:last-child),html.pad-gap ol.audit > *:not(:last-child){margin-bottom:6px}
html.pad-gap .nav-group > *:not(:last-child),html.pad-gap .kpi > *:not(:last-child),html.pad-gap .files > *:not(:last-child){margin-bottom:2px}
@supports not (color:color-mix(in srgb,red,blue)){
  .btn.danger,.badge.ok,.badge.warn,.badge.bad,.badge.accent,.toast.bad{border-color:currentColor}
  :focus{outline:2px solid var(--accent);outline-offset:2px}
}
)CSS";

// ------------------------------------------------------------ shell script
//
// 只做三件属于"壳"的事：主题（自动/深/浅，存 localStorage）、侧栏折叠、窄屏抽屉；
// 外加侧栏底部那一个设备状态点。页面自己的逻辑不在这里——壳坏了整站都难看，
// 所以这段代码尽量少、且任何一步失败都不抛。
const char kScript[] = R"JS((function(){
'use strict';
var root=document.documentElement, KEY_THEME='ui-theme', KEY_SIDE='ui-side';
function store(k,v){try{localStorage.setItem(k,v);}catch(e){}}

// 主题：auto / dark / light 三档，auto 跟随系统。按钮上是"下一档"。
var THEMES=['auto','dark','light'];
function theme(){var t=root.dataset.theme; return THEMES.indexOf(t)>=0?t:'auto';}
function setTheme(t){root.dataset.theme=t; store(KEY_THEME,t); paintThemeBtn();}
function paintThemeBtn(){
  var btn=document.getElementById('themeBtn'); if(!btn) return;
  var t=theme();
  btn.title='主题：'+(t==='auto'?'跟随系统':t==='dark'?'深色':'浅色')+'（点击切换）';
  btn.setAttribute('aria-label',btn.title);
  var dark=document.getElementById('icoMoon'), light=document.getElementById('icoSun');
  if(dark&&light){var wantDark=t!=='light'; dark.style.display=wantDark?'':'none';
    light.style.display=wantDark?'none':'';}
}

// 侧栏折叠：宽屏才有意义；窄屏收起抽屉。
function setSide(v){root.dataset.side=v; store(KEY_SIDE,v); paintSideBtn();}
function paintSideBtn(){
  var btn=document.getElementById('sideToggle'); if(!btn) return;
  var collapsed=root.dataset.side==='collapsed';
  btn.setAttribute('aria-expanded',collapsed?'false':'true');
  btn.title=collapsed?'展开侧栏':'收起侧栏';
}
function setDrawer(open,returnFocus){
  if(open){document.body.dataset.drawer='open';}
  else{delete document.body.dataset.drawer;}
  var btn=document.getElementById('drawerBtn');
  if(btn) btn.setAttribute('aria-expanded',open?'true':'false');
  if(open){var entry=document.querySelector('.nav-link[aria-current]')||document.querySelector('.nav-link');if(entry)entry.focus();}
  else if(returnFocus&&btn)btn.focus();
}

function on(id,ev,fn){var el=document.getElementById(id); if(el) el.addEventListener(ev,fn);}

function init(){
  function viewport(){
    var h=window.visualViewport?window.visualViewport.height:window.innerHeight;
    if(h>0)root.style.setProperty('--view',Math.round(h)+'px');
    if(window.innerWidth>1024)setDrawer(false);
  }
  viewport();
  window.addEventListener('resize',viewport);
  window.addEventListener('pageshow',viewport);
  if(window.visualViewport)window.visualViewport.addEventListener('resize',viewport);
  ['workspace:suspend','workspace:destroy','pagehide','pageshow','blur'].forEach(function(type){
    window.addEventListener(type,function(){setDrawer(false);});
  });
  setTheme(theme()); paintSideBtn(); setDrawer(false);
  on('themeBtn','click',function(){var i=THEMES.indexOf(theme()); setTheme(THEMES[(i+1)%THEMES.length]);});
  window.addEventListener('storage',function(e){
    if(e.key===KEY_THEME&&THEMES.indexOf(e.newValue)>=0){root.dataset.theme=e.newValue;paintThemeBtn();}
  });
  on('sideToggle','click',function(){setSide(root.dataset.side==='collapsed'?'':'collapsed');});
  on('drawerBtn','click',function(){setDrawer(document.body.dataset.drawer!=='open');});
  on('side','click',function(e){
    if(document.body.dataset.drawer==='open'&&e.target.closest('a')) setDrawer(false);
  });
  document.addEventListener('keydown',function(e){
    if(e.key==='Escape'&&document.body.dataset.drawer==='open'){setDrawer(false,true);}
  });
  var bd=document.querySelector('.drawer-backdrop');
  if(bd){
    // Chromium 80 can suppress the click that stops a drawer fling.
    // Consume the touch before hiding the backdrop to avoid click-through.
    bd.addEventListener('touchend',function(e){
      if(e.touches.length||!e.cancelable)return;
      e.preventDefault();
      setDrawer(false,true);
    },{passive:false});
    bd.addEventListener('click',function(){setDrawer(false,true);});
  }
}

// 侧栏底部那一个状态点：一次 /api/status，之后页面可见时每 60 s 一次。
// 详细指标在 /monitor，这里只要"在线 / 掉线 / 内存紧"三种。
var last=0, pending=false, misses=0, retry;
function paint(){
  var dev=document.getElementById('dev'), txt=document.getElementById('devTxt');
  if(!dev||!txt||pending) return;
  var peer=document.getElementById('devicePeer');
  clearTimeout(retry);
  pending=true;
  var controller=new AbortController();
  var timeout=setTimeout(function(){controller.abort();},10000);
  fetch('/api/status?brief=1',{cache:'no-store',signal:controller.signal}).then(function(r){
    if(r.status===401||r.status===403||r.redirected){
      misses=0;
      dev.dataset.state='bad'; txt.textContent='未登录';
      if(peer)peer.textContent='ESP32-C5 状态未知';
      return null;
    }
    if(!r.ok) throw new Error('HTTP '+r.status);
    return r.json();
  }).then(function(st){
    if(!st) return;
    misses=0;last=Date.now();
    var free=(st.heap&&st.heap.free)||0, min=(st.heap&&st.heap.min)||0;
    var tight=free>0&&free<16*1024;
    dev.dataset.state=tight?'warn':'ok';
    txt.textContent=tight?'ESP32-S3 内存偏低':'ESP32-S3 在线';
    dev.title='空闲 '+free+' B，历史最低 '+min+' B';
    if(peer)peer.textContent=st.c5link&&st.c5link.ready?'ESP32-C5 已连接':'ESP32-C5 未连接';
  }).catch(function(){
    misses++;
    dev.dataset.state=misses<3?'warn':'bad';
    txt.textContent=misses<3?'正在重连…':(last?'失去连接':'无法连接');
    retry=setTimeout(tick,Math.min(15000,1000*Math.pow(2,Math.min(misses-1,4))));
    if(peer)peer.textContent='ESP32-C5 状态未知';
  }).then(function(){clearTimeout(timeout);pending=false;});
}
function tick(){ if(!document.hidden) paint(); }
function start(){
  if(root.dataset.embedded||!document.getElementById('dev')) return;
  tick();
  setInterval(tick,60000);
  document.addEventListener('visibilitychange',function(){ if(!document.hidden) tick(); });
}

if(document.readyState==='loading') document.addEventListener('DOMContentLoaded',init);
else init();
start();
})();
)JS";

// ---------------------------------------------------------------- nav model
//
// 导航只列"真的能打开"的页面：UI-DESIGN 要求接口没实现时标注不可用，而不是画一个
// 点不动的入口。文件与笔记暂时由应用工作台与知识库承载。
struct NavItem {
  const char* href;
  const char* label;
  const char* icon;
  bool admin;
};

struct NavGroup {
  const char* title;
  const NavItem* items;
  size_t count;
};

const NavItem kWorkbench[] = {
    {"/", "桌面", "home", false},
    {"/ai", "AI 对话", "ai", false},
    {"/agent", "Agent", "agent", false},
    {"/studio", "应用创作", "studio", false},
    {"/workflows", "任务中心", "tasks", true},
};
const NavItem kLibrary[] = {
    {"/knowledge", "知识库", "book", true},
    {"/p", "网页", "page", false},
    {"/skills", "Skills", "skill", true},
    {"/apps", "应用库", "apps", false},
    {"/cloud", "云端仓库", "cloud", false},
};
const NavItem kLocal[] = {
    {"/music", "音乐", "music", false},
    {"/chat", "聊天室", "room", false},
    {"/play", "街机厅", "play", false},
};
const NavItem kAdmin[] = {
    {"/config", "模型与设备", "config", true},
    {"/accounts", "账户", "user", true},
    {"/backup", "存储与同步", "db", true},
    {"/monitor", "系统监控", "pulse", false},
};

const NavGroup kGroups[] = {
    {"工作台", kWorkbench, sizeof(kWorkbench) / sizeof(kWorkbench[0])},
    {"资料", kLibrary, sizeof(kLibrary) / sizeof(kLibrary[0])},
    {"本地", kLocal, sizeof(kLocal) / sizeof(kLocal[0])},
    {"管理", kAdmin, sizeof(kAdmin) / sizeof(kAdmin[0])},
};

// 16–20 个线性图标，stroke 用 currentColor，尺寸交给 CSS。
const char* iconPath(const char* name) {
  if (!strcmp(name, "chip")) return "M6 6h12v12H6z M9 9h6v6H9z M9 3v3 M15 3v3 M9 18v3 M15 18v3 M3 9h3 M3 15h3 M18 9h3 M18 15h3";
  if (!strcmp(name, "book")) return "M12 6c-2-2-5-2-8-1v13c3-1 6-1 8 1 2-2 5-2 8-1V5c-3-1-6-1-8 1z M12 6v13";
  if (!strcmp(name, "home")) return "M4 11l8-6 8 6v8a1 1 0 0 1-1 1h-5v-6H10v6H5a1 1 0 0 1-1-1z";
  if (!strcmp(name, "ai")) return "M5 6h14v9H10l-5 4z M9 10h6";
  if (!strcmp(name, "agent")) return "M8 5h8v3H8z M6 8h12v11H6z M10 13h1 M13 13h1";
  if (!strcmp(name, "studio")) return "M4 5h16v5H4z M4 13h7v6H4z M13 13h7v6h-7z";
  if (!strcmp(name, "tasks")) return "M5 7h14 M5 12h9 M5 17h11";
  if (!strcmp(name, "page")) return "M7 4h7l4 4v12H7z M14 4v4h4 M10 13h4 M10 16h4";
  if (!strcmp(name, "skill")) return "M13 4l-6 9h4l-1 7 6-9h-4z";
  if (!strcmp(name, "archers")) return "M4 6Q17 7 18 20H4V6 M4 20 20 4l-5 1m5-1-1 5";
  if (!strcmp(name, "blackmi")) return "M5 18V6l7 8 7-8v12 M9 18h6";
  if (!strcmp(name, "apps")) return "M4 4h7v7H4z M13 4h7v7h-7z M4 13h7v7H4z M13 13h7v7h-7z";
  if (!strcmp(name, "cloud")) return "M7 18h10a3.5 3.5 0 0 0 .3-7 5 5 0 0 0-9.6-1.4A3.8 3.8 0 0 0 7 18z";
  if (!strcmp(name, "room")) return "M9 11a2.6 2.6 0 1 0 0-5.2 2.6 2.6 0 0 0 0 5.2z M4 19c0-2.6 2.2-4.2 5-4.2s5 1.6 5 4.2 M16 11a2 2 0 1 0 0-4 M15 19c0-2 1-3.4 3-3.4 1.8 0 3 1.2 3 3.4";
  if (!strcmp(name, "play")) return "M8 6h8q4 0 5 10 .3 5-5 0l-1-1H9l-1 1q-5.3 5-5 0Q4 6 8 6z M6.5 11h4 M8.5 9v4 M15 12h.1 M17 10h.1";
  if (!strcmp(name, "music")) return "M9 18V6l9-2v11 M9 18a2 2 0 1 1-4 0 2 2 0 0 1 4 0z M18 15a2 2 0 1 1-4 0 2 2 0 0 1 4 0z";
  if (!strcmp(name, "config")) return "M5 7h9 M18 7h1 M5 12h3 M12 12h7 M5 17h7 M16 17h3 M14 5v4 M8 10v4 M12 15v4";
  if (!strcmp(name, "user")) return "M12 11a3.4 3.4 0 1 0 0-6.8 3.4 3.4 0 0 0 0 6.8z M5 20c0-3.2 3.1-5.3 7-5.3s7 2.1 7 5.3";
  if (!strcmp(name, "db")) return "M12 4c4 0 7 1.3 7 3s-3 3-7 3-7-1.3-7-3 3-3 7-3z M5 7v10c0 1.7 3 3 7 3s7-1.3 7-3V7";
  if (!strcmp(name, "pulse")) return "M3 12h4l2-5 3 10 2-5h5";
  if (!strcmp(name, "download")) return "M12 4v9 M12 13l4-4 M12 13l-4-4 M5 19h14";
  return "M5 12h14";
}

void appendIcon(String& out, const char* name) {
  out += F("<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.7\" "
           "stroke-linecap=\"round\" stroke-linejoin=\"round\" aria-hidden=\"true\"><path d=\"");
  out += iconPath(name);
  out += F("\"/></svg>");
}

const char* groupOf(const String& active) {
  for (size_t g = 0; g < sizeof(kGroups) / sizeof(kGroups[0]); ++g) {
    for (size_t i = 0; i < kGroups[g].count; ++i) {
      const char* href = kGroups[g].items[i].href;
      if (active == href) return kGroups[g].title;
      // /p/<名字> 与 /a/<项目> 都算"网页"那一组。
      if (!strcmp(href, "/p") && active.startsWith("/p/")) return kGroups[g].title;
    }
  }
  return "工作台";
}

}  // namespace

namespace UiKit {

const char* css() { return kCss; }
size_t cssLength() { return sizeof(kCss) - 1; }

const char* script() { return kScript; }
size_t scriptLength() { return sizeof(kScript) - 1; }
void icon(String& out, const char* name) { appendIcon(out, name); }

String themeHead() {
  // 视口与主题都写在这里：套壳的页面不必各写一份（2026-12-11 之前 /cloud 的
  // head 是它自己拼的，换成壳之后漏了 viewport，手机视口巡检当场报
  // `[] no <meta name=viewport>`）。
  return String(F("<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                  R"PAD(<script>
(function(){
  if(!Element.prototype.replaceChildren)Element.prototype.replaceChildren=function(){
    var frag=document.createDocumentFragment();
    for(var i=0;i<arguments.length;i++){
      var n=arguments[i];
      frag.appendChild(n&&n.nodeType?n:document.createTextNode(String(n)));
    }
    while(this.firstChild)this.removeChild(this.firstChild);
    this.appendChild(frag);
  };
  // CSS.supports("gap") also matches browsers with grid-only gap.
  var root=document.documentElement,p=document.createElement('div');
  p.style.cssText='position:absolute;visibility:hidden;display:flex;flex-direction:column;row-gap:1px';
  p.appendChild(document.createElement('div'));
  p.appendChild(document.createElement('div'));
  root.appendChild(p);
  if(p.scrollHeight!==1)root.classList.add('pad-gap');
  root.removeChild(p);
  if(window===window.top && /Android.*;\s*wv\b/i.test(navigator.userAgent)){
    root.classList.add('wv-scroll');
    function centerViewport(){
      if(root.scrollHeight>root.clientHeight+2 && root.scrollTop!==3)root.scrollTop=3;
    }
    document.addEventListener('DOMContentLoaded',centerViewport);
    window.addEventListener('pageshow',centerViewport);
    window.addEventListener('scroll',centerViewport,{passive:true});
  }
})();
</script>)PAD"
                  "<script>try{var t=localStorage.getItem('ui-theme');"
                  "if(t)document.documentElement.dataset.theme=t;"
                  "var s=localStorage.getItem('ui-side');if(s)document.documentElement.dataset.side=s;}"
                  "catch(e){}if(!document.documentElement.dataset.theme)"
                  "document.documentElement.dataset.theme='light';"
                  "try{if(window.frameElement&&window.frameElement.hasAttribute('data-desktop-app'))"
                  "document.documentElement.dataset.embedded='true'}catch(e){}</script>"));
}

String head() {
  String out = themeHead();
  out += F("<link rel=\"stylesheet\" href=\"/ui.css?v=5\">");
  return out;
}

String shell(const String& active, const String& title, const String& actions) {
  const int user = UserService::currentUser();
  const bool admin = user >= 0 && UserService::role(user) == AUTH_ROLE_ADMIN;
  String out;
  out.reserve(3600);
  out += F("<a class=\"skip\" href=\"#main\">跳到内容</a>\n<div class=\"drawer-backdrop\"></div>\n"
           "<div class=\"shell\">\n<aside class=\"side\" id=\"side\">\n<div class=\"side-inner\">\n"
           "<div class=\"brand\"><a class=\"brand-link\" href=\"/\"><span class=\"mark\">");
  appendIcon(out, "chip");
  out += F("</span><span class=\"brand-t\">ESP32 <em>工作空间</em></span></a>"
           "<button class=\"icon-btn side-toggle\" id=\"sideToggle\" type=\"button\" aria-expanded=\"true\" "
           "aria-controls=\"side\" title=\"收起侧栏\"><svg viewBox=\"0 0 24 24\" fill=\"none\" "
           "stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\"><path d=\"M15 6l-6 6 6 6\"/>"
           "</svg></button></div>\n"
           "<a class=\"new\" href=\"/ai\"><svg viewBox=\"0 0 24 24\" width=\"16\" height=\"16\" fill=\"none\" "
           "stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\"><path d=\"M12 5v14M5 12h14\"/>"
           "</svg><span>新建对话</span></a>\n<nav class=\"nav\" aria-label=\"主导航\">\n");

  for (size_t g = 0; g < sizeof(kGroups) / sizeof(kGroups[0]); ++g) {
    out += F("<div class=\"nav-group\"><div class=\"nav-h\">");
    out += kGroups[g].title;
    out += F("</div>\n");
    for (size_t i = 0; i < kGroups[g].count; ++i) {
      const NavItem& item = kGroups[g].items[i];
      if (item.admin && !admin) continue;
      const bool here = active == item.href ||
                        (!strcmp(item.href, "/p") && active.startsWith("/p/"));
      out += F("<a class=\"nav-link\" href=\"");
      out += item.href;
      out += '"';
      if (here) out += F(" aria-current=\"page\"");
      out += F(" title=\"");
      out += item.label;
      out += F("\">");
      appendIcon(out, item.icon);
      out += F("<span class=\"nav-t\">");
      out += item.label;
      out += F("</span></a>\n");
    }
    out += F("</div>\n");
  }

  out += F("</nav>\n<div class=\"side-foot\">"
           "<span class=\"dev\" id=\"dev\" data-state=\"warn\"><i></i><span id=\"devTxt\">检查中…</span></span>"
           "<button class=\"icon-btn right\" id=\"themeBtn\" type=\"button\" title=\"主题\">"
           "<svg id=\"icoMoon\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" "
           "stroke-width=\"1.7\" stroke-linecap=\"round\"><path d=\"M20 14.5A8.5 8.5 0 0 1 9.5 4a7 7 0 1 0 "
           "10.5 10.5z\"/></svg>"
           "<svg id=\"icoSun\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" "
           "stroke-width=\"1.7\" stroke-linecap=\"round\" style=\"display:none\">"
           "<circle cx=\"12\" cy=\"12\" r=\"4\"/><path d=\"M12 3v2M12 19v2M3 12h2M19 12h2"
           "M5.6 5.6l1.4 1.4M17 17l1.4 1.4M18.4 5.6L17 7M7 17l-1.4 1.4\"/></svg>"
           "</button></div>\n</div>\n</aside>\n<div class=\"body\">\n<header class=\"top\">"
           "<button class=\"icon-btn\" id=\"drawerBtn\" type=\"button\" aria-expanded=\"false\" "
           "aria-controls=\"side\" title=\"打开导航\"><svg viewBox=\"0 0 24 24\" fill=\"none\" "
           "stroke=\"currentColor\" stroke-width=\"1.7\" stroke-linecap=\"round\"><path d=\"M4 7h16M4 12h16"
           "M4 17h16\"/></svg></button>\n<div class=\"crumb\"><span>");
  out += groupOf(active);
  out += F("</span><span class=\"sep\" aria-hidden=\"true\">/</span><strong>");
  out += title;
  out += F("</strong></div>\n<div class=\"top-actions\">");
  if (actions.length() > 0) {
    out += actions;
    out += ' ';
  }
  out += F("<a class=\"btn ghost sm\" href=\"/api/logout\">退出</a></div>\n</header>\n<main class=\"main\" "
           "id=\"main\">\n");
  return out;
}

}  // namespace UiKit
