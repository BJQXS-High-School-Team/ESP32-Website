// The browser half of the declarative UI (Phase 4.2).
//
// Design rules this file keeps, because each one is a defect avoided:
//   * No innerHTML with model text. Every string goes through textContent, so a
//     document cannot inject markup no matter what the validator let through.
//   * The same caps as protocol/ui_core.c, enforced again here: the board's
//     answer is a promise about a document it validated, not about a document it
//     received, and a page can be reloaded with a stale cached answer.
//   * Rendering happens into a detached node and is appended only on success, so
//     a failure leaves the caller free to fall back to plain text instead of
//     showing half a card.
//   * Interactive parts work locally (a tab switches, a slider moves) but send
//     their state to the page as CustomEvents; wiring those to the Agent is
//     Phase 4.4 and pretending otherwise would be worse than being inert.
#include "UiRuntime.h"

namespace {

// Kept in flash: the route points the HTTP layer straight at this array, so
// serving /ui.js costs no heap at all.
const char kScript[] = R"JS((function(){
'use strict';
var CAP_NODES=128, CAP_DEPTH=6;
var CSS=[
'.desk{--desk-edge:color-mix(in srgb,currentColor 45%,transparent);--desk-surf:color-mix(in srgb,currentColor 8%,transparent);--desk-line:color-mix(in srgb,currentColor 22%,transparent);color:var(--fg,CanvasText);background:var(--surface,Canvas);border:1px solid var(--desk-edge);border-radius:18px;padding:0;width:520px;max-width:94vw;max-height:90vh;max-height:90dvh;box-shadow:0 22px 90px #0004;font:14px/1.55 system-ui}.desk::backdrop{background:#09112588}.desk-wide{width:920px;max-width:96vw}.desk-full{width:100vw;height:100vh;height:100dvh;max-width:100vw;max-height:100vh;max-height:100dvh;border-radius:0}.desk-body{padding:16px}.desk-bar,.desk-row,.desk-actions,.desk-tabs{display:flex;align-items:center;gap:8px;flex-wrap:wrap}.desk-bar{position:sticky;top:0;z-index:1;padding:12px 16px;background:var(--surface,Canvas);border-bottom:1px solid var(--desk-line)}.desk-bar strong,.desk-row label,.desk-row input:not([type=checkbox]){flex:1;min-width:0;overflow-wrap:anywhere}.desk-row{margin:8px 0}.desk-row small{margin-left:auto}.desk-actions{justify-content:flex-end;margin:6px 0 12px}.desk-plan{padding:12px;border-left:3px solid #528dff;background:var(--desk-surf);line-height:1.9}.desk .desk-btn,.desk-actions .desk-btn,.desk-plan .desk-btn{background:var(--desk-surf);color:inherit;border:1px solid var(--desk-edge);font:13px/1.5 system-ui;cursor:pointer;border-radius:9px;padding:7px 11px;max-width:100%;white-space:normal;overflow-wrap:anywhere}.desk-btn:hover{border-color:#2563eb}.desk-btn[aria-pressed=true]{background:#2563eb;color:#fff;border-color:#2563eb}.desk-pane input:not([type=checkbox]),.desk-pane textarea,.desk-pane select{font:inherit;border:1px solid var(--desk-edge);border-radius:8px;background:var(--desk-surf);color:inherit;padding:9px;box-sizing:border-box}.desk-pane input::placeholder,.desk-pane textarea::placeholder{color:color-mix(in srgb,currentColor 62%,transparent)}.desk-pane :is(input,textarea,select):focus-visible,.desk-btn:focus-visible{outline:2px solid #2563eb;outline-offset:2px}.desk-pane textarea,.desk-pane select{display:block;width:100%;margin:12px 0}.desk-pane option{background:Canvas;color:CanvasText}.desk-pane pre{white-space:pre-wrap;overflow-wrap:anywhere;max-height:36vh;overflow:auto}.desk-pane small{display:block;margin-top:8px}.desk-pane input[type=checkbox]{accent-color:#2563eb}',
'.uir{--uir-acc:color-mix(in srgb,var(--accent,#4c8dff) 82%,currentColor);--uir-ok:color-mix(in srgb,#1f8f6b 62%,currentColor);--uir-warn:color-mix(in srgb,#9a6d15 62%,currentColor);--uir-bad:color-mix(in srgb,#c0454a 62%,currentColor);--uir-bg:color-mix(in srgb,currentColor 7%,transparent);--uir-surf:color-mix(in srgb,currentColor 11%,transparent);--uir-surf2:color-mix(in srgb,currentColor 17%,transparent);--uir-line:color-mix(in srgb,currentColor 20%,transparent);--uir-edge:color-mix(in srgb,currentColor 55%,transparent);--uir-dim:color-mix(in srgb,currentColor 76%,transparent);--uir-ring:color-mix(in srgb,var(--accent,#4c8dff) 90%,currentColor);color:inherit;margin:10px 0;font:14px/1.6 system-ui,-apple-system,"Segoe UI",sans-serif}',
'html.pad-gap .desk-row > *:not(:last-child),html.pad-gap .desk-actions > *:not(:last-child),html.pad-gap .desk-tabs > *:not(:last-child),html.pad-gap .uir-legend > *:not(:last-child),html.pad-gap .uir-step > *:not(:last-child),html.pad-gap .uir-gauge > *:not(:last-child),html.pad-gap .uir-row > *:not(:last-child),html.pad-gap .uir-tabs > *:not(:last-child){margin-right:8px}html.pad-gap .uir-col > *:not(:last-child){margin-bottom:8px}html.pad-gap .uir-field > *:not(:last-child),html.pad-gap .uir-metric > *:not(:last-child){margin-bottom:4px}@supports not (color:color-mix(in srgb,red,blue)){.desk{--desk-edge:var(--dim);--desk-surf:var(--side);--desk-line:var(--line)}.uir{--uir-acc:var(--accent);--uir-ok:var(--ok);--uir-warn:var(--warn);--uir-bad:var(--bad);--uir-bg:rgba(128,128,128,.08);--uir-surf:rgba(128,128,128,.12);--uir-surf2:rgba(128,128,128,.2);--uir-line:var(--line);--uir-edge:var(--dim);--uir-dim:var(--dim);--uir-ring:var(--accent)}.uir .uir-tab[aria-selected=true],.uir .uir-seg button[aria-pressed=true]{background:var(--uir-surf2);border-color:var(--uir-acc)}}@media(max-width:420px){.uir-grid{grid-template-columns:1fr!important}}',
'.uir *{box-sizing:border-box;min-width:0}',
'.uir-plot{padding:12px;background:var(--uir-bg);border:1px solid var(--uir-line);border-radius:14px;max-width:100%}.uir-plot svg{display:block;overflow:visible;max-height:55vh}.uir-plot output{display:block;margin-top:8px;font-size:12px;color:var(--uir-dim);font-variant-numeric:tabular-nums}.uir-legend{display:flex;gap:8px 16px;flex-wrap:wrap;font-size:12px}.uir-legend span{padding-left:6px}',
'.uir{container-type:inline-size;overflow-wrap:anywhere}',
'.uir .uir-in,.uir .uir-btn,.uir .uir-tab,.uir .uir-seg button{min-height:38px;background:var(--uir-surf)}',
'.uir .uir-seg{flex-wrap:wrap}.uir [hidden]{display:none!important}.uir canvas{max-width:100%}',
'.uir :focus-visible{outline:2px solid var(--uir-ring);outline-offset:2px}',
'.uir :is(.uir-tab[aria-selected=true],.uir-seg button[aria-pressed=true]){background:color-mix(in srgb,var(--uir-acc) 26%,var(--uir-bg));border-color:var(--uir-acc);font-weight:600}',
'.uir .uir-grid>*{min-width:0}@container (max-width:340px){.uir-grid{grid-template-columns:1fr!important}}',
'.uir-callout{border-left:3px solid var(--uir-acc);background:var(--uir-bg);padding:10px 12px;border-radius:4px 10px 10px 4px}.uir-callout.warn{border-color:var(--uir-warn)}.uir-callout.ok{border-color:var(--uir-ok)}.uir-callout.bad{border-color:var(--uir-bad)}',
'.uir-divider{display:flex;align-items:center;gap:10px;color:var(--uir-dim);font-size:12px}.uir-divider:after{content:"";flex:1;border-top:1px solid var(--uir-line)}',
'.uir-step,.uir-gauge{display:flex;align-items:center;gap:10px;flex-wrap:wrap;font-variant-numeric:tabular-nums}.uir-step span{margin-right:auto}.uir-step output{min-width:3ch;text-align:center}',
'.uir-ring{width:52px;height:52px;border-radius:50%;mask:radial-gradient(transparent 50%,black 52%);flex:none}',
'.uir-switch{appearance:none;width:42px;height:24px;border-radius:24px;background:color-mix(in srgb,var(--uir-edge) 55%,transparent);border:1px solid var(--uir-edge);cursor:pointer;flex:none}.uir-switch:checked{background:var(--uir-acc);border-color:var(--uir-acc)}.uir-switch:before{content:"";display:block;margin:2px;width:18px;height:18px;border-radius:50%;background:#fff;box-shadow:0 1px 2px #0003}.uir-switch:checked:before{transform:translateX(18px)}',
'.md-scroll{overflow-x:auto;max-width:100%;margin:10px 0}.md-scroll table{width:100%;border-collapse:collapse}.md-scroll td,.md-scroll th{padding:7px 10px;text-align:left;border-bottom:1px solid var(--uir-line)}.md-scroll th{background:var(--uir-bg);color:var(--uir-dim)}',
'.md-copy,.md-pending,.md-source{font:12px/1.6 system-ui;color:inherit}.md-copy{float:right;cursor:pointer;padding:4px 10px;border:1px solid var(--uir-edge);background:transparent;border-radius:8px}.md-pending{color:var(--uir-dim);padding:12px}.md-source summary{cursor:pointer}',
'.md-math{max-width:100%;white-space:normal}.md-block{display:block;overflow:auto;padding:10px 0;text-align:center}.md-math math{font-size:1.12em}',

'.uir-card{background:var(--uir-bg);border:1px solid var(--uir-line);border-radius:12px;padding:14px 16px;margin:8px 0}',
'.uir-card>.uir-cap{color:var(--uir-dim);font-size:12px;margin-bottom:6px}',
'.uir-row{display:flex;gap:10px;flex-wrap:wrap}',
'.uir-row>.uir-cell{flex:1 1 160px;min-width:0}',
'.uir-col{display:flex;flex-direction:column;gap:8px}',
'.uir-grid{display:grid;gap:10px}',
'.uir-title{font-weight:600;font-size:15px;margin:10px 0 4px}',
'.uir-text{margin:5px 0;white-space:pre-wrap;overflow-wrap:anywhere}',
'.uir-md p{margin:6px 0}','.uir-md ul,.uir-md ol{margin:6px 0;padding-left:18px}',
'.uir-md code{background:color-mix(in srgb,currentColor 12%,transparent);border-radius:4px;padding:1px 4px;font-size:12.5px}',
'.uir-pre{background:color-mix(in srgb,currentColor 8%,transparent);border:1px solid var(--uir-line);border-radius:8px;padding:10px;overflow:auto;margin:8px 0}',
'.uir-pre code{font:12.5px/1.5 ui-monospace,SFMono-Regular,Consolas,monospace;background:none;padding:0}',
'.uir-metric{display:flex;flex-direction:column;gap:2px;padding:10px 12px;border:1px solid var(--uir-line);border-radius:10px}',
'.uir-metric b{font-size:22px;font-weight:600;line-height:1.15}',
'.uir-metric span{color:var(--uir-dim);font-size:12px}',
'.uir-bar{height:7px;border-radius:99px;background:color-mix(in srgb,currentColor 14%,transparent);overflow:hidden;margin-top:8px}',
'.uir-bar>i{display:block;height:100%;background:var(--uir-acc);border-radius:99px}',
'.uir-badge{display:inline-flex;align-items:center;gap:5px;border-radius:99px;padding:2px 9px;font-size:12px;border:1px solid var(--uir-line)}',
'.uir-badge.ok{border-color:color-mix(in srgb,var(--uir-ok) 55%,transparent);color:var(--uir-ok)}',
'.uir-badge.warn{border-color:color-mix(in srgb,var(--uir-warn) 55%,transparent);color:var(--uir-warn)}',
'.uir-badge.bad{border-color:color-mix(in srgb,var(--uir-bad) 55%,transparent);color:var(--uir-bad)}',
'.uir-table{width:100%;border-collapse:collapse;font-size:13px}',
'.uir-table th,.uir-table td{border-bottom:1px solid var(--uir-line);padding:6px 8px;text-align:left;vertical-align:top}',
'.uir-table th{color:var(--uir-dim);font-weight:500;font-size:12px}',
'.uir-tabs{display:flex;gap:6px;flex-wrap:wrap;margin-bottom:8px}',
'.uir-tab{border:1px solid var(--uir-line);background:none;color:inherit;border-radius:99px;padding:3px 11px;font:inherit;font-size:12.5px;cursor:pointer}',
'.uir-tab[aria-selected="true"]{font-weight:600}',
'.uir-details{border:1px solid var(--uir-line);border-radius:10px;padding:8px 12px;margin:6px 0}',
'.uir-details>summary{cursor:pointer;font-weight:500}',
'.uir-timeline{list-style:none;margin:6px 0;padding:0 0 0 14px;border-left:1px solid var(--uir-line)}',
'.uir-timeline li{position:relative;margin:0 0 10px}',
'.uir-timeline li:before{content:"";position:absolute;left:-19px;top:6px;width:7px;height:7px;border-radius:99px;background:var(--uir-acc)}',
'.uir-timeline time{display:block;color:var(--uir-dim);font-size:11.5px}',
'.uir-field{display:flex;flex-direction:column;gap:4px;margin:6px 0}',
'.uir-field>label{font-size:12px;color:var(--uir-dim)}',
'.uir-in{background:var(--uir-surf);border:1px solid var(--uir-edge);border-radius:8px;color:inherit;padding:6px 9px;font:inherit;font-size:13px;width:100%}',
'.uir-btn{background:var(--uir-surf2);border:1px solid var(--uir-edge);border-radius:9px;color:inherit;font:inherit;font-size:13px;padding:6px 14px;cursor:pointer}',
'.uir-btn:hover{background:color-mix(in srgb,currentColor 26%,transparent)}',
'.uir-seg{display:flex;border:1px solid var(--uir-edge);border-radius:9px;overflow:hidden;width:max-content;max-width:100%}',
'.uir-seg button{background:none;border:0;border-right:1px solid var(--uir-line);color:inherit;font:inherit;font-size:12.5px;padding:5px 12px;cursor:pointer}',
'.uir-seg button:last-child{border-right:0}',
'.uir-seg button[aria-pressed="true"]{font-weight:600}',
'.uir-unknown{border:1px dashed color-mix(in srgb,var(--uir-bad) 60%,transparent);border-radius:8px;padding:8px 10px;color:var(--uir-bad);font-size:12.5px;margin:6px 0}',
'.uir ::placeholder{color:var(--uir-dim);opacity:1}','.uir input[type=range],.uir input[type=checkbox],.uir input[type=radio],.uir progress{accent-color:var(--uir-acc)}','.uir input[type=range].uir-in{background:none;border:0;padding:0}','.uir :is(.uir-in,.uir-btn,.uir-tab,.uir-seg button):is(:disabled,[aria-disabled=true]){color:var(--uir-dim);cursor:not-allowed}','.uir ::selection{background:color-mix(in srgb,var(--uir-acc) 35%,transparent)}','.uir-empty{color:var(--uir-dim);font-size:12.5px}'
].join('');

var KINDS={card:'c',column:'c',row:'c',grid:'c',tabs:'c',accordion:'c',timeline:'c',form:'c',
  title:'t',text:'t',markdown:'t',codeblock:'t',math:'t',callout:'t',divider:'t',gauge:'d',stepper:'i','switch':'i',
  table:'d',metric:'d',progress:'d',badge:'d',chart:'d',
  button:'i',slider:'i',input:'i',textarea:'i',select:'i',checkbox:'i',radiogroup:'i',segmented:'i',datepicker:'i'};

function key(s){return String(s==null?'':s).toLowerCase().replace(/[-_\s]/g,'');}
function mk(tag,cls){var e=document.createElement(tag);if(cls)e.className=cls;return e;}
function put(e,t){e.textContent=t==null?'':String(t);return e;}
function num(v,d){var n=Number(v);return isFinite(n)?n:d;}
function arr(v){return Object.prototype.toString.call(v)==='[object Array]'?v:null;}
function say(v){if(v==null)return '';if(typeof v==='object'){try{return JSON.stringify(v);}catch(e){return '';}}return String(v);}
function fail(why){return {uir:why};}
function styles(){if(document.getElementById('uir-css'))return;var s=mk('style');s.id='uir-css';s.textContent=CSS;(document.head||document.documentElement).appendChild(s);}
function signal(host,name,detail){
  try{host.dispatchEvent(new CustomEvent(name,{detail:detail,bubbles:true}));}
  catch(e){var ev=document.createEvent('CustomEvent');ev.initCustomEvent(name,true,false,detail);host.dispatchEvent(ev);}
}
function props(node){
  var p=node.props;
  return (p&&typeof p==='object'&&!arr(p))?p:{};
}

// 4.4 bindings. A prop written as {"bind":"tab"} is a reference to state, not a
// value: it is detected once (so the document keeps its own text) and resolved
// on every paint (so a re-render shows the new value). Anything that is not
// exactly that shape stays a plain value — a model that writes {"bnd":...} gets
// the object rendered verbatim, which is visible, instead of a silent nothing.
var BIND_NAME=/^[a-z][a-z0-9_]*$/;
function bindName(v){
  if(!v||typeof v!=='object'||arr(v))return null;
  if(!Object.prototype.hasOwnProperty.call(v,'bind'))return null;
  return (typeof v.bind==='string'&&BIND_NAME.test(v.bind))?v.bind:null;
}

function detectBinds(node){
  var p=props(node),keys=Object.keys(p);
  for(var i=0;i<keys.length;i++){
    var name=bindName(p[keys[i]]);
    if(!name)continue;
    if(!node.__uirBind)node.__uirBind={};
    node.__uirBind[keys[i]]=name;
  }
}

// Writes state into the props of every bound node. A name the state does not
// have resolves to null rather than to the literal string "${name}": null is
// what "no value" looks like in every component here.
function resolveBinds(node,ctx){
  if(!node||typeof node!=='object'||arr(node))return;
  if(node.__uirBind){
    var p=props(node);
    for(var k in node.__uirBind){
      if(!Object.prototype.hasOwnProperty.call(node.__uirBind,k))continue;
      var v=ctx.hasState?exprState(ctx.state,node.__uirBind[k]):undefined;
      p[k]=(v===undefined?null:v);
    }
  }
  var list=arr(node.children);
  if(list)for(var i=0;i<list.length;i++)resolveBinds(list[i],ctx);
}

// What a component does when a bound control moves: the state is the truth, so
// write it first and let the caller re-render; the event still fires for pages
// that would rather listen than re-render.
function writeBind(node,ctx,value){
  var name=node.__uirBind&&node.__uirBind.value;
  if(!name||!ctx||!ctx.set)return false;
  ctx.set(name,value);
  return true;
}

// Load the offline TeX parser once, only for answers containing math.
var mathLoader;
function formula(src,block,box){
  box=box||mk('span');
  box.className+=' md-math'+(block?' md-block':'');
  if(!box.childNodes.length)put(box,src);
  if(src.length>4096||!document.createElementNS)return box;
  if(!window.MathMLElement){box.textContent='';mathSeq(src,0,box,0);return box;}
  function draw(){
    if(box.isConnected===false)return;
    var tmp=mk('span');
    try{
      window.temml.render(src,tmp,{displayMode:block,trust:false,throwOnError:true,maxExpand:200,maxSize:[20,20]});
      if(tmp.querySelector('math'))box.replaceChildren.apply(box,Array.from(tmp.childNodes));
    }catch(e){put(box,src);box.title='公式解析失败，显示原文';}
  }
  if(!mathLoader)mathLoader=new Promise(function(resolve){
    if(window.temml)return resolve(true);
    var s=mk('script');s.src='/temml-0.14.1.js';
    s.onload=function(){resolve(!!window.temml);};
    s.onerror=function(){resolve(false);};
    document.head.appendChild(s);
  });
  mathLoader.then(function(ok){if(ok)draw();});
  return box;
}

function inline(text,parent){
  var re=/`[^`\n]+`|\\\$|\$\$[\s\S]+?\$\$|\\\[[\s\S]+?\\\]|\\\(.+?\\\)|\$(?![\s$])[^$\n]*?[^\s$\n]\$(?!\d)|\*\*[^*]+\*\*|\[[^\]\n]+\]\([^\s)]+\)/g,last=0,m;
  function plain(t){parent.appendChild(document.createTextNode(t));}
  while((m=re.exec(text))){
    if(m.index>last)plain(text.slice(last,m.index));
    var tok=m[0];
    if(tok[0]==='`')parent.appendChild(put(mk('code'),tok.slice(1,-1)));
    else if(tok==='\\$')plain('$');
    else if(tok[0]==='*'){
      var bold=mk('strong');inline(tok.slice(2,-2),bold);parent.appendChild(bold);
    }else if(tok[0]==='['){
      var mid=tok.indexOf(']('),url=tok.slice(mid+2,-1);
      if(/^(https?:\/\/|\/(?![\/\\])|#)/i.test(url)){
        var link=put(mk('a'),tok.slice(1,mid));link.href=url;link.target='_blank';link.rel='noopener noreferrer';
        parent.appendChild(link);
      }else plain(tok);
    }else{
      var block=tok.slice(0,2)==='$$'||tok.slice(0,2)==='\\[';
      var n=block||tok[0]==='\\'?2:1;
      parent.appendChild(formula(tok.slice(n,-n),block));
    }
    last=re.lastIndex;
  }
  if(last<text.length)plain(text.slice(last));
}

function codeBlock(body,lang){
  var wrap=mk('div'),pre=mk('pre'),code=put(mk('code'),body);
  var copy=put(mk('button','md-copy'),'复制代码');copy.type='button';
  copy.addEventListener('click',function(){
    function report(ok){put(copy,ok?'已复制':'已选中，请手动复制');setTimeout(function(){put(copy,'复制代码');},1800);}
    function select(){
      var range=document.createRange(),sel=window.getSelection();
      range.selectNodeContents(code);sel.removeAllRanges();sel.addRange(range);
      try{report(document.execCommand('copy'));}catch(e){report(false);}
    }
    try{
      if(navigator.clipboard&&navigator.clipboard.writeText){
        navigator.clipboard.writeText(body).then(function(){report(true);},select);return;
      }
    }catch(e){}
    select();
  });
  if(lang)code.className='language-'+lang;
  wrap.appendChild(copy);pre.appendChild(code);wrap.appendChild(pre);return wrap;
}

function prose(part,frag){
  function cells(line){return line.trim().replace(/^\||\|$/g,'').split('|');}
  function separator(line){return line&&line.indexOf('|')>=0&&cells(line).every(function(v){return /^\s*:?-{3,}:?\s*$/.test(v);});}
  var lines=part.split('\n'),buf=[],list=null,mathEnd='';
  function flush(){
    if(buf.length){var p=mk('p');inline(buf.join('\n'),p);frag.appendChild(p);buf=[];}
    list=null;
  }
  for(var i=0;i<lines.length;i++){
    var line=lines[i],h=/^(#{1,4})\s+/.exec(line),li=/^\s*([-*+]|\d+\.)\s+/.exec(line);
    if(mathEnd){buf.push(line);if(line.indexOf(mathEnd)>=0)mathEnd='';continue;}
    if(!line.trim()){flush();continue;}
    if(line.indexOf('|')>=0&&separator(lines[i+1])){
      flush();var scroll=mk('div','md-scroll'),table=mk('table');
      var addRow=function(l,tag){
        var row=mk('tr');cells(l).forEach(function(c){var td=mk(tag);inline(c.trim(),td);row.appendChild(td);});table.appendChild(row);
      };
      addRow(line,'th');i++;
      while(lines[i+1]&&lines[i+1].indexOf('|')>=0)addRow(lines[++i],'td');
      scroll.appendChild(table);frag.appendChild(scroll);continue;
    }
    if(h){flush();var hd=mk('div','h'+h[1].length);inline(line.slice(h[0].length),hd);frag.appendChild(hd);continue;}
    if(li){
      var tag=/^\d/.test(li[1])?'ol':'ul';
      if(!list||list.tagName.toLowerCase()!==tag){flush();list=mk(tag);frag.appendChild(list);}
      var item=mk('li');inline(line.slice(li[0].length),item);list.appendChild(item);continue;
    }
    list=null;buf.push(line);
    if(/^\s*\$\$\s*$/.test(line))mathEnd='$$';
    if(/^\s*\\\[\s*$/.test(line))mathEnd='\\]';
  }
  flush();
}
// Upstream renderers live in opaque origins. Never insert model markup into the portal.
var assets=Object.create(null);
function rendererDocument(bundle){
  // One immutable document per page. Never put model text in the Blob:
  // programs still enter each isolated frame solely via postMessage.
  var policy="default-src 'none'; base-uri 'none'; form-action 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; worker-src blob:; font-src data:; img-src https: data: blob:; frame-src https://www.youtube-nocookie.com https://www.youtube.com about:; connect-src https://en.wikipedia.org https://commons.wikimedia.org";
  var head='<!doctype html><meta charset=utf-8><meta http-equiv="Content-Security-Policy" content="'+policy+'"><body><script>';
  var blob=new Blob([head,bundle,'<\/script>'],{type:'text/html'}),url='';
  try{url=URL.createObjectURL(blob);}catch(e){}
  return {blob:blob,url:url};
}
function loadRenderer(name){
  if(!assets[name]){
    var url='/'+name+'.js?v='+(name==='openui'?'6':'3');
    var request=name==='copilot'?new Promise(function(resolve,reject){
      var tag=mk('script');tag.src=url;tag.onload=resolve;tag.onerror=reject;document.head.appendChild(tag);
    }):fetch(url,{cache:'force-cache'}).then(function(r){
      if(r.redirected&&new URL(r.url).pathname==='/login')throw Error('登录已过期，请重新登录');
      if(!r.ok)throw Error('HTTP '+r.status);
      if(!/^(application|text)\/javascript/i.test(r.headers.get('content-type')||''))throw Error('板子未返回 JavaScript');
      return r.blob().then(rendererDocument);
    });
    assets[name]=request.catch(function(e){delete assets[name];throw e;});
  }
  return assets[name];
}
function nativeDoc(text){
  var s=text.trim();
  if(s[0]==='{'){
    try{
      var activity=JSON.parse(s),content=activity.content||activity;
      if(Array.isArray(content.html)&&(!activity.content||activity.activityType==='open-generative-ui'||activity.type==='open-generative-ui'))
        return {format:'open-generative-ui',source:s};
    }catch(e){}
  }
  if(/^(?:\$?\w+\s*=.*\n\s*)*root\s*=\s*[A-Z]\w*\s*\(/.test(s))return {format:'openui',source:s};
  var m=/^```(openui(?:-lang)?|open-generative-ui|copilotkit|svg|ui)\s*\r?\n([\s\S]*)$/i.exec(s);
  if(!m)return null;
  var src=m[2].replace(/\n?```\s*$/,'').trim();
  if(src.includes('```')||(m[1]==='ui'&&!/^(?:root|\$[\w]+)\s*=/.test(src)))return null;
  return {format:/^(?:openui|ui)/i.test(m[1])?'openui':'open-generative-ui',source:src};
}
function upstreamBody(doc){
  var label=/(?:Title|Caption)\(\s*"([^"\n]{1,60})"/.exec(doc.source);
  return JSON.stringify({format:doc.format,source:doc.source,title:label?label[1]:doc.format==='openui'?'OpenUI 面板':'CopilotKit 预览'});
}
if(window.addEventListener)window.addEventListener('message',function(e){
  if(!e.data||typeof e.data!=='object')return;
  var list=document.querySelectorAll('iframe.uir-native');
  for(var f of list)if(f.contentWindow===e.source&&f.__receive){f.__receive(e.data);break;}
});
// Repair Markdown-escaped multiplication and flattened top-level assignments.
// Keep quoted examples, TeX, nested expressions and escaped quotes intact.
function normalizeOpenUI(src){
  var depth=0,quoted=false,markdownArg=false,out='',start=0;
  for(var i=0;i<src.length;i++){
    var c=src[i];
    if(quoted){
      if(c==='\\'){
        if(markdownArg&&src.startsWith('\\*\\*',i)){
          out+=src.slice(start,i)+'**';i+=3;start=i+1;
        }else i++;
      }else if(c==='"')quoted=false;
      continue;
    }
    if(c==='"'){
      quoted=true;
      markdownArg=/\bMarkdown\s*\(\s*$/.test(src.slice(Math.max(0,i-32),i));
      continue;
    }
    if(c==='\\'&&src[i+1]==='*'){
      out+=src.slice(start,i);start=i+1;continue;
    }
    if('([{'.includes(c))depth++;
    else if(')]}'.includes(c))depth--;
    else if(depth===0&&(c===' '||c==='\t')&&/[\w$]/.test(src[i+1]||'')){
      if(/^\$?[a-zA-Z_]\w*[ \t]*=(?!=)/.test(src.slice(i+1))){
        out+=src.slice(start,i)+'\n';start=i+1;
      }
    }
  }
  return out+src.slice(start);
}
// A sandbox cannot inherit the portal's variables. Resolve the visible surface
// here: a chat bubble, the page itself, or a workspace preview dialog.
function panelPalette(box){
  var root=document.documentElement,style=getComputedStyle(root);
  var dark=root.dataset.theme==='dark'||(root.dataset.theme!=='light'&&
    (style.colorScheme==='dark'||(style.colorScheme==='normal'&&matchMedia('(prefers-color-scheme: dark)').matches)));
  function token(name,fallback){return style.getPropertyValue(name).trim()||fallback;}
  var canvas=token('--bg',dark?'#111a20':'#edf3f2');
  for(var el=box;el;el=el.parentElement){
    var bg=getComputedStyle(el).backgroundColor;
    if(bg&&bg!=='transparent'&&bg!=='rgba(0, 0, 0, 0)'){canvas=bg;break;}
  }
  return {dark:dark,canvas:canvas,foreground:token('--surface',dark?'#17232b':'#fff'),
    textNeutralPrimary:token('--text',dark?'#eaf3f4':'#173037'),
    textNeutralSecondary:token('--dim',dark?'#a7bac2':'#465f65'),
    borderDefault:token('--line',dark?'#2e424e':'#c8d9d7')};
}
function refreshPanelThemes(){
  for(var frame of document.querySelectorAll('iframe.uir-native')){
    if(frame.__theme)frame.__theme();
  }
}
if(window.MutationObserver){
  new MutationObserver(refreshPanelThemes).observe(document.documentElement,{attributes:true,attributeFilter:['data-theme']});
  var scheme=matchMedia('(prefers-color-scheme: dark)');
  if(scheme.addEventListener)scheme.addEventListener('change',refreshPanelThemes);
  else if(scheme.addListener)scheme.addListener(refreshPanelThemes);
}
function upstreamPanel(box,doc,opts,streaming){
  var frame=mk('iframe','uir-native'),status=put(mk('div','md-pending'),'加载交互面板…');
  var details=mk('details','md-source'),summary=put(mk('summary'),'查看声明'),code=mk('pre');
  details.append(summary,code);
  var ck=doc.format==='open-generative-ui',ready=false,timer,latest=doc.source,partial=streaming;
  var startup,paintTimer,shown=false;
  var key=function(){return 'openui:'+box.__uirSession+':'+pageHash(latest);};
  frame.setAttribute('sandbox','allow-scripts');
  frame.setAttribute('referrerpolicy','no-referrer');
  frame.title=ck?'CopilotKit':'OpenUI';
  frame.style.cssText='display:block;border:0;width:100%;height:1px;min-width:0';
  box.append(status,frame,details);
  function failed(reason){
    clearTimeout(paintTimer);
    status.dataset.error='1';status.hidden=false;
    put(status,reason+'。可展开查看声明。');
  }
  function loadFailed(error){
    failed(frame.title+' 渲染器加载失败（'+(error.message||'网络中断')+'）');
    status.appendChild(button('重新加载',function(){
      delete status.dataset.error;put(status,'正在重新加载…');boot();
    }));
  }
  frame.__receive=function(d){
    if(!ck&&d.openui==='ready'){
      clearTimeout(startup);
      ready=true;send();return;
    }
    if(d.openui==='height'||d.type==='__ogui_resize'){
      if(Number.isFinite(d.height)&&d.height>0){
        shown=true;clearTimeout(paintTimer);
        frame.style.height=Math.min(2800,Math.ceil(d.height)+2)+'px';
        if(!status.dataset.error&&!status.querySelector('button'))status.hidden=true;
      }
    }else if(!ck&&!partial){
      if(d.openui==='error')failed('OpenUI 声明错误：'+String(d.message||'请检查组件和参数').slice(0,240));
      if(d.openui==='state'&&d.value&&typeof d.value==='object'&&JSON.stringify(d.value).length<=8192)localSet(key(),d.value);
      if(d.openui==='suggest'&&typeof d.text==='string'&&opts.send){
        var text=d.text.slice(0,800);
        status.replaceChildren(button('发送：'+text,function(){opts.send(text);status.hidden=true;}));
        status.hidden=false;
      }
    }
  };
  var palette;
  function readPalette(){
    palette=panelPalette(box);
    frame.style.colorScheme=palette.dark?'dark':'light';
  }
  frame.__theme=function(){
    readPalette();
    if(ready&&frame.contentWindow)frame.contentWindow.postMessage({palette:palette},'*');
  };
  function send(){
    if(!frame.isConnected||latest.length>32768)return;
    if(!palette)readPalette();
    if(ck){
      if(partial)return;
      frame.onload=frame.__theme;
      try{frame.srcdoc=window.copilotDocument(latest,false);}catch(e){failed('CopilotKit 声明错误：'+e.message);}
    }else if(ready){
      if(!partial&&!shown){
        clearTimeout(paintTimer);
        paintTimer=setTimeout(function(){
          if(frame.isConnected&&!shown)loadFailed(Error('面板未产生可见内容'));
        },12000);
      }
      frame.contentWindow.postMessage({program:latest,streaming:partial,state:localGet(key(),{}),palette:palette},'*');
    }
  }
  function boot(){
    if(ck){loadRenderer('copilot').then(function(){ready=true;send();}).catch(loadFailed);return;}
    ready=false;
    shown=false;
    loadRenderer('openui').then(function(doc){
      if(!frame.isConnected)return;
      // Some embedded browsers reject blob: navigation, even when onload fires.
      // Retry the same trusted bytes via srcdoc, with identical CSP and sandbox.
      function inline(){
        if(ready||!frame.isConnected)return;
        var reader=new FileReader();
        reader.onerror=function(){loadFailed(Error('无法读取渲染器'));};
        reader.onload=function(){
          if(ready||!frame.isConnected)return;
          startup=setTimeout(function(){
            if(!ready&&frame.isConnected)loadFailed(Error('渲染器启动超时'));
          },12000);
          frame.srcdoc=reader.result;
        };
        reader.readAsText(doc.blob);
      }
      if(!doc.url){inline();return;}
      frame.removeAttribute('srcdoc');
      startup=setTimeout(inline,6000);
      frame.src=doc.url;
    }).catch(loadFailed);
  }
  box.__update=function(source,progress){
    latest=source;partial=progress;code.textContent=source;
    if(source.length>32768){failed('面板声明超过 32768 字符');return;}
    if(!ck){
      latest=normalizeOpenUI(source);
      if(latest!==source)summary.textContent='查看修正后的声明';
      else summary.textContent='查看声明';
      code.textContent=latest;
    }
    if(!ready)return;
    if(!partial){clearTimeout(timer);timer=null;send();}
    else if(!timer)timer=setTimeout(function(){timer=null;send();},90);
  };
  box.__update(latest,partial);
  if(latest.length<=32768)boot();
}
// Preserve the same upstream React root while a native program streams.
function paintAnswer(host,text,streaming,render,mountUi,desk){
  styles();
  if(!mountUi){host.__streamPanel=null;host.replaceChildren(render(text,streaming));return;}
  var doc=nativeDoc(text),prefix='',suffix='',closed=false;
  // Begin downloading and drawing as soon as the OpenUI fence arrives.
  // Keep the iframe attached when later prose arrives, including the final flush.
  if(!doc&&text.includes('```')){
    var parts=text.split('```');
    for(var i=1;i<parts.length;i+=2){
      var part=nativeDoc('```'+parts[i]);
      if(!part||part.format!=='openui')continue;
      doc=part;prefix=parts.slice(0,i).join('```');
      closed=i+1<parts.length;
      suffix=parts.slice(i+1).join('```');
      break;
    }
  }
  if(!doc){host.__streamPanel=null;host.replaceChildren(render(text,streaming));return;}
  var panel=host.__streamPanel,partial=streaming&&!closed;
  if(!panel||panel.parentNode!==host||panel.__format!==doc.format||panel.__prefix!==prefix){
    panel=mk('div','ui-doc');panel.__format=doc.format;panel.__prefix=prefix;
    host.__streamPanel=panel;
    host.replaceChildren();
    if(prefix)host.appendChild(render(prefix,false));
    host.appendChild(panel);
    mountUi(panel,upstreamBody(doc),partial);
  }else if(panel.__update&&(panel.__source!==doc.source||panel.__partial!==partial)){
    panel.__update(doc.source,partial);
  }
  panel.__source=doc.source;panel.__partial=partial;
  if(!streaming&&desk&&!panel.querySelector('.desk-actions'))desk.decorate(panel,upstreamBody(doc));
  if(suffix||panel.nextSibling){
    while(panel.nextSibling)panel.nextSibling.remove();
    if(suffix)host.appendChild(render(suffix,streaming));
  }
}
function markdown(text,mountUi,streaming,desk){
  styles();
  var frag=document.createDocumentFragment(),parts=String(text||'').replace(/\r\n/g,'\n').split(/```/);
  var whole=mountUi&&nativeDoc(String(text||''));
  if(whole){
    var box=mk('div','ui-doc'),src=upstreamBody(whole);
    mountUi(box,src,streaming);
    if(desk&&!streaming)desk.decorate(box,src);
    frag.appendChild(box);return frag;
  }
  parts.forEach(function(part,i){
    if(i%2===0){prose(part,frag);return;}
    var fence=/^[ \t]*([\w-]*)[ \t]*\n/.exec(part);
    var lang=fence?fence[1].toLowerCase():'',body=fence?part.slice(fence[0].length):part;
    if(lang==='plan'&&desk){frag.appendChild(desk.plan(body));return;}
    var program=mountUi&&nativeDoc('```'+lang+'\n'+body);
    if(program){
      // Avoid reloading a React frame for each trailing Markdown token.
      if(streaming){frag.appendChild(put(mk('div','md-pending'),'正在生成交互面板…'));return;}
      var elem=mk('div','ui-doc'),content=upstreamBody(program);
      mountUi(elem,content,false);
      if(desk&&!streaming)desk.decorate(elem,content);
      frag.appendChild(elem);return;
    }
    if(lang==='ui'&&mountUi){
      if(streaming&&i===parts.length-1){frag.appendChild(put(mk('div','md-pending'),'正在生成交互面板…'));return;}
      var panel=mk('div','ui-doc'),why=mountUi(panel,body);
      if(!why){if(desk)desk.decorate(panel,body);frag.appendChild(panel);return;}
      var src=mk('details','md-source');
      src.appendChild(put(mk('summary'),'面板未能显示 · 查看源码（'+why+'）'));
      src.appendChild(codeBlock(body,'json'));frag.appendChild(src);return;
    }
    if(lang==='math'||lang==='latex'){frag.appendChild(formula(body.trim(),true));return;}
    if(!streaming&&(lang==='html'||lang==='htm')){
      var edit=put(mk('button','btn'),'在工作台编辑 HTML');
      edit.type='button';
      edit.onclick=function(){
        if(window.frameElement&&window.frameElement.hasAttribute('data-desktop-app')){
          parent.postMessage({type:'esp32:edit-html',text:body},location.origin);return;
        }
        try{
          sessionStorage.setItem('esp-transfer',JSON.stringify({text:body,at:Date.now()}));
          location.assign('/studio#from-ai');
        }catch(e){put(edit,'传递失败，请复制代码')}
      };
      frag.appendChild(edit);
    }
    frag.appendChild(codeBlock(body,lang));
  });
  return frag;
}
function md(text,host,cls){
  var box=mk('div',cls||'uir-md');
  box.appendChild(markdown(text,null,false));return box;
}
function kids(node,ctx,depth,host){
  var out=[],children=arr(node.children);
  if(!children)return out;
  for(var i=0;i<children.length;i++){var k=build(children[i],ctx,depth+1,host);if(k)out.push(k);}
  return out;
}

// ---- 受限表达式（4.3）----------------------------------------------------
// The grammar is fixed and tiny: `state.<name>[.<field>]`, compared with
// == != < > <= >= against a string, a number, true or false, joined by && / ||.
// It is parsed into a tree of our own and evaluated by walking it — there is no
// eval, no Function and no property lookup by computed key anywhere below, so a
// document cannot reach the page's scope no matter what it writes. Refusing is
// the default: an unknown character, an unknown identifier or one node too many
// is an error, not something to skip.
var EXPR_MAX=96,EXPR_NODES=32,EXPR_DEPTH=8;
// Refused by name rather than left to hasOwnProperty: these are exactly the
// spellings a hostile document reaches for, and saying no is easier to read
// than an undefined that happens to be harmless. A list, not an object: writing
// {'__proto__':1} in a literal sets the prototype instead of a key, so the
// lookup would never find it. Identifiers are lowercase (the lexer stops at an
// uppercase letter), so the list is lowercase too.
var EXPR_DENY=['__proto__','constructor','prototype','__definegetter__',
  '__definesetter__','__lookupgetter__','hasownproperty','tostring','valueof'];

function exprFail(why){return {uir:why};}

function exprLex(src){
  var s=String(src==null?'':src),i=0,out=[];
  if(s.length>EXPR_MAX)throw exprFail('表达式超过 '+EXPR_MAX+' 个字符');
  function isLower(c){return c>='a'&&c<='z';}
  function isDigit(c){return c>='0'&&c<='9';}
  while(i<s.length){
    var c=s.charAt(i);
    if(c===' '||c==='\t'||c==='\n'||c==='\r'){i++;continue;}
    if(c==='&'&&s.charAt(i+1)==='&'){out.push({k:'op',v:'&&'});i+=2;continue;}
    if(c==='|'&&s.charAt(i+1)==='|'){out.push({k:'op',v:'||'});i+=2;continue;}
    if(c==='='&&s.charAt(i+1)==='='){out.push({k:'op',v:'=='});i+=2;continue;}
    if(c==='!'&&s.charAt(i+1)==='='){out.push({k:'op',v:'!='});i+=2;continue;}
    if(c==='<'||c==='>'||c==='='){var two=s.charAt(i+1)==='=';out.push({k:'op',v:c+(two?'=':'')});i+=two?2:1;continue;}
    if(c==='!'||c==='('||c===')'){out.push({k:'op',v:c});i++;continue;}
    if(c==='"'||c==="'"){
      var q=c,j=i+1,buf='';
      while(j<s.length&&s.charAt(j)!==q){if(s.charAt(j)==='\\'&&j+1<s.length)j++;buf+=s.charAt(j);j++;}
      if(j>=s.length)throw exprFail('字符串没有收尾的引号');
      out.push({k:'str',v:buf});i=j+1;continue;
    }
    if(isDigit(c)||(c==='-'&&isDigit(s.charAt(i+1)))){
      var k=i;if(c==='-')k++;
      while(k<s.length&&isDigit(s.charAt(k)))k++;
      if(s.charAt(k)==='.'){k++;while(k<s.length&&isDigit(s.charAt(k)))k++;}
      out.push({k:'num',v:Number(s.slice(i,k))});i=k;continue;
    }
    if(isLower(c)||c==='_'){
      var e=i;
      while(e<s.length){var d=s.charAt(e);if(isLower(d)||isDigit(d)||d==='_'||d==='.')e++;else break;}
      out.push({k:'id',v:s.slice(i,e)});i=e;continue;
    }
    throw exprFail('表达式里有不认识的字符：'+c);
  }
  return out;
}

function exprParse(tokens){
  var pos=0,nodes=0;
  function peek(){return pos<tokens.length?tokens[pos]:null;}
  function take(){return tokens[pos++];}
  function node(n){
    if(++nodes>EXPR_NODES)throw exprFail('表达式节点超过 '+EXPR_NODES+' 个');
    return n;
  }
  function depthGuard(d){if(d>EXPR_DEPTH)throw exprFail('表达式层级超过 '+EXPR_DEPTH+' 层');}
  // An identifier is only ever state.<name>[.<field>] — nothing else resolves.
  function ref(){
    var t=peek();
    if(!t||t.k!=='id')throw exprFail('表达式缺少状态名');
    var parts=t.v.split('.');
    if(parts.length<2||parts.length>3)throw exprFail('只认 state.<名字>[.<字段>]：'+t.v);
    if(parts[0]!=='state')throw exprFail('只认 state.<名字>：'+t.v);
    for(var i=1;i<parts.length;i++){
      var p=parts[i];
      if(EXPR_DENY.indexOf(p)>=0)throw exprFail('状态名不能用 '+p);
      // The lexer already narrowed identifiers to [a-z0-9_.], so this only has
      // to reject a part that is empty or starts with a digit.
      if(!/^[a-z][a-z0-9_]*$/.test(p))throw exprFail('状态名要以小写字母开头：'+t.v);
    }
    take();
    return node({k:'ref',name:parts[1],field:parts.length===3?parts[2]:null,src:t.v});
  }
  function literal(){
    var t=peek();
    if(!t)throw exprFail('表达式结尾缺少值');
    if(t.k==='str'){take();return node({k:'lit',v:t.v});}
    if(t.k==='num'){take();return node({k:'lit',v:t.v});}
    if(t.k==='id'&&(t.v==='true'||t.v==='false')){take();return node({k:'lit',v:t.v==='true'});}
    if(t.k==='op'&&t.v==='!'){take();return node({k:'not',a:literal()});}
    return ref();
  }
  function compare(){
    var left=literal(),t=peek();
    if(t&&t.k==='op'&&/^(==|!=|<=|>=|<|>)$/.test(t.v)){take();return node({k:'cmp',op:t.v,a:left,b:literal()});}
    return left;
  }
  function andChain(d){
    depthGuard(d);
    var left=compare();
    while(peek()&&peek().k==='op'&&peek().v==='&&'){take();left=node({k:'and',a:left,b:andChain(d+1)});}
    return left;
  }
  function orChain(d){
    depthGuard(d);
    var left=andChain(d);
    while(peek()&&peek().k==='op'&&peek().v==='||'){take();left=node({k:'or',a:left,b:orChain(d+1)});}
    return left;
  }
  var ast=orChain(1);
  if(pos!==tokens.length)throw exprFail('表达式多出了内容：'+tokens[pos].v);
  return ast;
}

function exprCompile(src){
  return exprParse(exprLex(src));
}

// Reads state.<name>. Own properties only: __proto__, constructor and anything
// else inherited is simply "not set", so no expression can climb out.
function exprState(state,name,field){
  if(!state||typeof state!=='object')return undefined;
  if(!Object.prototype.hasOwnProperty.call(state,name))return undefined;
  var v=state[name];
  if(field==null)return v;
  if(!v||typeof v!=='object')return undefined;
  if(!Object.prototype.hasOwnProperty.call(v,field))return undefined;
  return v[field];
}

function exprTruthy(v){return !(v===undefined||v===null||v===false||v===''||v===0);}

function exprWalk(ast,state){
  switch(ast.k){
    case 'lit':return ast.v;
    case 'ref':return exprState(state,ast.name,ast.field);
    case 'not':return !exprTruthy(exprWalk(ast.a,state));
    case 'and':return exprTruthy(exprWalk(ast.a,state))?exprWalk(ast.b,state):false;
    case 'or':return exprTruthy(exprWalk(ast.a,state))?exprWalk(ast.a,state):exprWalk(ast.b,state);
  }
  // cmp
  var a=exprWalk(ast.a,state),b=exprWalk(ast.b,state);
  if(ast.op==='==')return a===b||String(a)===String(b);
  if(ast.op==='!=')return !(a===b||String(a)===String(b));
  var na=Number(a),nb=Number(b),comparable=isFinite(na)&&isFinite(nb);
  if(ast.op==='<')return comparable?na<nb:String(a)<String(b);
  if(ast.op==='>')return comparable?na>nb:String(a)>String(b);
  if(ast.op==='<=')return comparable?na<=nb:String(a)<=String(b);
  return comparable?na>=nb:String(a)>=String(b);
}

// Public form: never throws, because a page must not die on a typo in a when.
function evalExpr(src,state){
  try{return {ok:true,value:exprWalk(exprCompile(src),state||{})};}
  catch(e){return {ok:false,why:(e&&e.uir)?e.uir:'表达式不合法'};}
}

function unknown(node,t,p){
  var box=mk('div','uir-unknown');
  box.appendChild(put(mk('b'),'未支持的组件 '+(t||'(没有 t)')));
  var detail=say(p);
  if(detail&&detail!=='{}')box.appendChild(put(mk('div'),detail));
  return box;
}

// Compile a bounded arithmetic grammar once per expression. No JS source execution.
function arithmetic(source){
  var s=String(source).trim(),at=0,count=0;
  if(!s||s.length>192)throw fail('算式长度应在 1–192 个字符之间');
  var funcs={sin:Math.sin,cos:Math.cos,tan:Math.tan,sqrt:Math.sqrt,abs:Math.abs,
    log:Math.log,exp:Math.exp,round:Math.round,floor:Math.floor,ceil:Math.ceil};
  function take(re){
    var m=re.exec(s.slice(at).trimLeft());
    if(!m)return '';
    at=s.length-s.slice(at).trimLeft().length+m[0].length;
    return m[0];
  }
  function parse(min,depth){
    if(depth>16||++count>64)throw fail('算式过于复杂');
    var fn,num=take(/^(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d+)?/),sign,name;
    if(num)fn=function(){return Number(num);};
    else if((sign=take(/^[+-]/))){
      var child=parse(3,depth+1);fn=function(st,x){return (sign==='-'?-1:1)*child(st,x);};
    }else if(take(/^\(/)){
      fn=parse(0,depth+1);if(!take(/^\)/))throw fail('缺少右括号');
    }else{
      name=take(/^(?:state\.)?[a-z][a-z0-9_]*/);
      if(name==='pi'||name==='e'||name==='x')fn=function(st,x){return name==='pi'?Math.PI:name==='e'?Math.E:x;};
      else if(name.indexOf('state.')===0){
        var keyName=name.slice(6);
        if(EXPR_DENY.indexOf(keyName)>=0)throw fail('无效变量');
        fn=function(st){var v=exprState(st,keyName);return v==null||v===''?NaN:Number(v);};
      }else if(Object.prototype.hasOwnProperty.call(funcs,name)&&take(/^\(/)){
        var arg=parse(0,depth+1);
        if(!take(/^\)/))throw fail('函数缺少右括号');
        fn=function(st,x){return funcs[name](arg(st,x));};
      }else throw fail('不支持的变量或函数');
    }
    for(;;){
      var op=s.slice(at).trimLeft()[0],rank=op==='^'?3:op==='*'||op==='/'?2:op==='+'||op==='-'?1:0;
      if(!rank||rank<min)break;
      take(/^[+\-*/^]/);
      fn=combine(fn,op,parse(rank+(op==='^'?0:1),depth+1));
    }
    return fn;
  }
  function combine(left,op,right){
    return function(st,x){
      var a=left(st,x),b=right(st,x);
      if(!isFinite(a)||!isFinite(b))return NaN;
      return op==='+'?a+b:op==='-'?a-b:op==='*'?a*b:op==='/'?a/b:Math.pow(a,b);
    };
  }
  var result=parse(0,0);
  if(at!==s.length)throw fail('算式包含多余字符');
  return result;
}
function shortNum(n){return isFinite(n)?String(Number(n.toPrecision(7))):'—';}

// Extended charts use native SVG. The streaming line/bar canvas stays independent.
function plot(p,state){
  var kind=key(p.type),pie=kind==='pie',scatter=kind==='scatter';
  // Series colours are mixed toward the text colour: the same six hues stay
  // separable in both themes, and the 28% of currentColor drags each one up to
  // a legible contrast instead of a fixed palette that only works on dark.
  var colors=['color-mix(in srgb,#2f6fe0 72%,currentColor)',
              'color-mix(in srgb,#0f7a63 72%,currentColor)',
              'color-mix(in srgb,#a35a12 72%,currentColor)',
              'color-mix(in srgb,#7a4fd0 72%,currentColor)',
              'color-mix(in srgb,#c23a55 72%,currentColor)',
              'color-mix(in srgb,#11708a 72%,currentColor)'];
  if(!window.CSS||!window.CSS.supports('color',colors[0]))colors=['#397cec','#149776','#c97726','#936ce6','#d94e68','#168da9'];
  var box=mk('div','uir-plot'),legend=mk('div','uir-legend'),tip=mk('output');
  var labels=arr(p.labels)||String(p.labels||'').split(',');
  function svg(tag,attrs,parent){
    var el=document.createElementNS('http://www.w3.org/2000/svg',tag);
    Object.keys(attrs).forEach(function(k){el.setAttribute(k,attrs[k]);});
    (parent||canvas).appendChild(el);return el;
  }
  var canvas=svg('svg',{viewBox:'0 0 360 196',width:'100%',role:'img','aria-label':p.label||'数据图表'},box);
  function note(label,color){
    var n=put(mk('span'),label);n.style.borderLeft='3px solid '+color;legend.appendChild(n);
  }
  function hover(el,label){
    el.setAttribute('aria-label',label);
    el.addEventListener('pointerdown',function(){put(tip,label);});
    el.addEventListener('pointerenter',function(){put(tip,label);});
    el.addEventListener('focus',function(){put(tip,label);});
    put(svg('title',{},el),label);
  }
  if(p.label)box.insertBefore(put(mk('b'),p.label),canvas);
  box.appendChild(legend);box.appendChild(tip);
  if(pie){
    var vals=parseSeries(p.series).slice(0,32);
    var total=vals.reduce(function(a,b){return a+b;},0),offset=0;
    if(!isFinite(total)||total<=0||vals.some(function(v){return v<0;}))throw fail('饼图需要非负数据且总数大于零');
    vals.forEach(function(v,i){
      var share=100*v/total,col=colors[i%6],name=(labels[i]||String(i+1))+' · '+v+' ('+shortNum(share)+'%)';
      if(v>0){
        var arc=svg('circle',{cx:180,cy:97,r:61,fill:'none',stroke:col,'stroke-width':48,pathLength:100,
          'stroke-dasharray':share+' '+(100-share),'stroke-dashoffset':-offset,transform:'rotate(-90 180 97)',tabindex:0,class:'uir-series'});
        hover(arc,name);offset+=share;
      }
      note(name,col);
    });
    put(svg('text',{x:180,y:102,'text-anchor':'middle',fill:'currentColor'}),shortNum(total));
    return box;
  }
  var groups=[],points=[],xmin=num(p.xmin,-5),xmax=num(p.xmax,5);
  if(p.fn==='')throw fail('请输入函数');
  var sources=p.fn?String(p.fn).split(';'):arr(p.series)||String(p.series||'').split(';');
  if(sources.length>6)throw fail('最多显示 6 组数据');
  sources.forEach(function(src,g){
    var data=[],add=function(x,y){
      if(!isFinite(x)||!isFinite(y)){data.push(null);return;}
      var pt={x:x,y:y,g:g};data.push(pt);points.push(pt);
    };
    if(p.fn){
      if(xmax<=xmin)throw fail('xmax 必须大于 xmin');
      var f=arithmetic(src);
      for(var i=0;i<=120;i++){var x=xmin+(xmax-xmin)*i/120;add(x,f(state,x));}
    }else if(scatter){
      String(src).split(',').slice(0,256).forEach(function(pair){
        var xy=pair.split(':');if(xy.length===2)add(Number(xy[0]),Number(xy[1]));
      });
    }else parseSeries(src).slice(0,256).forEach(function(y,x){add(x,y);});
    groups.push(data);
    note(labels[g]||(p.fn?src:'系列 '+(g+1)),colors[g]);
  });
  if(!points.length)throw fail('没有可绘制的数据');
  var xs=points.map(function(v){return v.x;}),ys=points.map(function(v){return v.y;});
  var a=Math.min.apply(null,xs),b=Math.max.apply(null,xs),c=Math.min.apply(null,ys),d=Math.max.apply(null,ys);
  if(a===b){a--;b++;}if(c===d){c--;d++;}
  function X(x){return 49+296*(x-a)/(b-a);}
  function Y(y){return 164-144*(y-c)/(d-c);}
  for(var j=0;j<=4;j++){
    var y=c+(d-c)*j/4;
    svg('line',{x1:49,x2:345,y1:Y(y),y2:Y(y),stroke:'currentColor',opacity:.16});
    put(svg('text',{x:44,y:Y(y)+4,'text-anchor':'end',fill:'currentColor','font-size':10}),shortNum(y));
    put(svg('text',{x:49+74*j,y:182,'text-anchor':'middle',fill:'currentColor','font-size':10}),shortNum(a+(b-a)*j/4));
  }
  if(a<0&&b>0)svg('line',{x1:X(0),x2:X(0),y1:20,y2:164,stroke:'currentColor',opacity:.4});
  if(c<0&&d>0)svg('line',{x1:49,x2:345,y1:Y(0),y2:Y(0),stroke:'currentColor',opacity:.4});
  groups.forEach(function(data,g){
    var path='',move=true;
    data.forEach(function(pt){
      if(!pt){move=true;return;}
      pt.px=X(pt.x);pt.py=Y(pt.y);
      path+=(move?'M':'L')+pt.px.toFixed(2)+' '+pt.py.toFixed(2);move=false;
      if(scatter||data.length===1)svg('circle',{cx:pt.px,cy:pt.py,r:3.2,fill:colors[g],class:'uir-series'});
    });
    if(!scatter)svg('path',{d:path,fill:'none',stroke:colors[g],'stroke-width':2,class:'uir-series'});
  });
  var dot=svg('circle',{r:4,stroke:'currentColor',visibility:'hidden'});
  function inspect(i){
    var pt=points[i];dot.setAttribute('visibility','visible');dot.setAttribute('cx',pt.px);dot.setAttribute('cy',pt.py);
    dot.setAttribute('fill',colors[pt.g]);
    put(tip,(labels[pt.g]||'系列 '+(pt.g+1))+' · x = '+shortNum(pt.x)+' · y = '+shortNum(pt.y));
  }
  function point(ev){
    var pos=canvas.createSVGPoint();pos.x=ev.clientX;pos.y=ev.clientY;
    var cur=pos.matrixTransform(canvas.getScreenCTM().inverse()),best=Infinity;
    points.forEach(function(pt,i){var dist=Math.hypot(pt.px-cur.x,pt.py-cur.y);if(dist<best){best=dist;selected=i;}});
    inspect(selected);
  }
  var selected=0;
  canvas.setAttribute('tabindex',0);
  canvas.addEventListener('pointermove',point);canvas.addEventListener('pointerdown',point);
  canvas.addEventListener('keydown',function(e){
    if(e.key!=='ArrowRight'&&e.key!=='ArrowLeft')return;
    e.preventDefault();selected=Math.max(0,Math.min(points.length-1,selected+(e.key==='ArrowRight'?1:-1)));inspect(selected);
  });
  put(tip,'轻触或移动指针查看数值');
  return box;
}

function metric(p){
  var box=mk('div','uir-metric');
  box.appendChild(put(mk('span'),p.label==null?'':p.label));
  var big=mk('b');
  big.appendChild(document.createTextNode(say(p.value)));
  if(p.unit)big.appendChild(put(mk('span'),' '+p.unit));
  box.appendChild(big);
  if(p.delta!=null)box.appendChild(put(mk('span'),'较上次 '+say(p.delta)));
  return box;
}

function progress(p){
  var box=mk('div','uir-metric');
  if(p.label)box.appendChild(put(mk('span'),p.label));
  var max=num(p.max,100),val=num(p.value,0);
  var pct=max>0?Math.max(0,Math.min(100,val/max*100)):0;
  box.appendChild(put(mk('b'),Math.round(pct)+'%'));
  var bar=mk('div','uir-bar'),fill=mk('i');
  fill.style.width=pct.toFixed(1)+'%';
  bar.appendChild(fill);
  box.appendChild(bar);
  if(p.text)box.appendChild(put(mk('span'),p.text));
  return box;
}

function badge(p){
  var tone=key(p.tone||p.kind||'');
  var box=mk('span','uir-badge'+(tone?' '+tone:''));
  box.appendChild(document.createTextNode(say(p.text==null?p.label:p.text)));
  return box;
}

function table(p){
  var cols=arr(p.columns),rows=arr(p.rows);
  if(!cols&&!rows)return put(mk('div','uir-empty'),'（表格缺少 columns / rows）');
  var t=mk('table','uir-table');
  if(cols){
    var thead=mk('thead'),tr=mk('tr');
    cols.forEach(function(c){
      tr.appendChild(put(mk('th'),(c&&typeof c==='object')?say(c.title):say(c)));
    });
    thead.appendChild(tr);t.appendChild(thead);
  }
  if(rows){
    var tb=mk('tbody');
    rows.forEach(function(row){
      var tr2=mk('tr'),cells=arr(row)?row:[row];
      cells.forEach(function(c){
        var cell=mk('td');
        if(c&&typeof c==='object'&&!arr(c))cell.textContent=say(c.value==null?c:c.value);
        else cell.textContent=say(c);
        tr2.appendChild(cell);
      });
      tb.appendChild(tr2);
    });
    t.appendChild(tb);
  }
  return t;
}

function options(p){
  var list=arr(p.options)||arr(p.items)||[];
  return list.map(function(o){
    if(o&&typeof o==='object'&&!arr(o))return {value:say(o.value==null?o.label:o.value),label:say(o.label==null?o.value:o.label)};
    return {value:say(o),label:say(o)};
  });
}

function fieldIn(t,node,p,ctx,host){
  var box=mk('div','uir-field');
  if(p.label)box.appendChild(put(mk('label'),p.label));
  var ctl;
  if(t==='textarea'){
    ctl=mk('textarea','uir-in');
    ctl.rows=num(p.rows,3);
  }else{
    ctl=mk('input','uir-in');
    ctl.type='text';
  }
  if(p.placeholder)ctl.placeholder=p.placeholder;
  if(p.value!=null)ctl.value=say(p.value);
  ctl.addEventListener('input',function(){writeBind(node,ctx,ctl.value);signal(host,'uir-change',{id:node.id||'',value:ctl.value});});
  markFocus(ctl,node,host);
  box.appendChild(ctl);
  return box;
}

function field(t,node,p,ctx,host){
  if(t==='button'){
    var b=put(mk('button','uir-btn'),p.text==null?p.label:p.text);
    b.type='button';
    b.addEventListener('click',function(){signal(host,'uir-action',{id:node.id||'',value:p.value,action:p.action});});
    return b;
  }
  if(t==='slider'){
    var box=mk('div','uir-field');
    if(p.label)box.appendChild(put(mk('label'),p.label));
    var r=mk('input','uir-in');
    r.type='range';
    r.min=num(p.min,0);r.max=num(p.max,100);r.step=num(p.step,1);r.value=num(p.value,r.min);
    var out=put(mk('span'),'');
    out.style.cssText='font-size:12px;color:var(--uir-dim)';
    function show(){out.textContent=r.value+(p.unit?' '+p.unit:'');}
    show();
    var dragging=false;
    r.addEventListener('pointerdown',function(){dragging=true;});
    function commit(){if(dragging){dragging=false;writeBind(node,ctx,Number(r.value));}}
    ['change','pointerup','pointercancel','blur'].forEach(function(ev){r.addEventListener(ev,commit);});
    r.addEventListener('input',function(){show();if(!dragging)writeBind(node,ctx,Number(r.value));signal(host,'uir-change',{id:node.id||'',value:Number(r.value)});});
    markFocus(r,node,host);
    box.appendChild(r);box.appendChild(out);
    return box;
  }
  if(t==='select'){
    var sbox=mk('div','uir-field');
    if(p.label)sbox.appendChild(put(mk('label'),p.label));
    var sel=mk('select','uir-in');
    options(p).forEach(function(o){
      var opt=mk('option');opt.value=o.value;opt.textContent=o.label;sel.appendChild(opt);
    });
    if(p.value!=null)sel.value=say(p.value);
    sel.addEventListener('change',function(){writeBind(node,ctx,sel.value);signal(host,'uir-change',{id:node.id||'',value:sel.value});});
    markFocus(sel,node,host);
    sbox.appendChild(sel);
    return sbox;
  }
  if(t==='stepper'){
    var group=mk('div','uir-step'),lo=num(p.min,0),hi=Math.max(lo,num(p.max,100));
    var step=Math.max(0.000001,num(p.step,1)),value=Math.min(hi,Math.max(lo,num(p.value,lo)));
    var display=mk('output'),less=put(mk('button','uir-btn'),'−'),more=put(mk('button','uir-btn'),'+');
    group.appendChild(put(mk('span'),p.label));
    group.appendChild(less);group.appendChild(display);group.appendChild(more);
    function refresh(){display.textContent=value+(p.unit||'');less.disabled=value<=lo;more.disabled=value>=hi;}
    [less,more].forEach(function(btn,i){
      btn.type='button';btn.setAttribute('aria-label',(i?'增加':'减少')+say(p.label));
      btn.addEventListener('click',function(){
        value=Math.min(hi,Math.max(lo,Number((value+(i?step:-step)).toFixed(6))));
        refresh();writeBind(node,ctx,value);signal(host,'uir-change',{id:node.id||'',value:value});
      });
    });
    refresh();return group;
  }
  if(t==='checkbox'||t==='switch'){
    var lab=mk('label','uir-field');
    lab.style.flexDirection='row';
    lab.style.alignItems='center';
    lab.style.gap='7px';
    var cb=mk('input');
    cb.type='checkbox';if(t==='switch'){cb.className='uir-switch';cb.setAttribute('role','switch');}
    if(p.value===true||p.value==='true')cb.checked=true;
    cb.addEventListener('change',function(){writeBind(node,ctx,cb.checked);signal(host,'uir-change',{id:node.id||'',value:cb.checked});});
    markFocus(cb,node,host);
    lab.appendChild(cb);
    lab.appendChild(put(mk('span'),p.label==null?p.text:p.label));
    return lab;
  }
  if(t==='radiogroup'){
    var rbox=mk('div','uir-field');
    if(p.label)rbox.appendChild(put(mk('label'),p.label));
    var name='uir-'+(node.id||Math.random().toString(36).slice(2));
    options(p).forEach(function(o,i){
      var line=mk('label');
      line.style.cssText='display:flex;gap:7px;align-items:center;font-size:13px';
      var radio=mk('input');
      radio.type='radio';radio.name=name;radio.value=o.value;
      if(p.value!=null?say(p.value)===o.value:(i===0))radio.checked=true;
      radio.addEventListener('change',function(){writeBind(node,ctx,radio.value);signal(host,'uir-change',{id:node.id||'',value:radio.value});});
      line.appendChild(radio);
      line.appendChild(put(mk('span'),o.label));
      rbox.appendChild(line);
    });
    return rbox;
  }
  if(t==='segmented'){
    var seg=mk('div','uir-seg');
    var opts=options(p);
    opts.forEach(function(o,i){
      var btn=put(mk('button'),o.label);
      btn.type='button';
      btn.setAttribute('aria-pressed',(p.value!=null?say(p.value)===o.value:i===0)?'true':'false');
      btn.addEventListener('click',function(){
        var all=seg.querySelectorAll('button');
        for(var k=0;k<all.length;k++)all[k].setAttribute('aria-pressed','false');
        btn.setAttribute('aria-pressed','true');
        writeBind(node,ctx,o.value);
        signal(host,'uir-change',{id:node.id||'',value:o.value});
      });
      seg.appendChild(btn);
    });
    return seg;
  }
  if(t==='datepicker'){
    var dbox=mk('div','uir-field');
    if(p.label)dbox.appendChild(put(mk('label'),p.label));
    var d=mk('input','uir-in');
    d.type='date';
    if(p.value!=null)d.value=say(p.value);
    d.addEventListener('change',function(){writeBind(node,ctx,d.value);signal(host,'uir-change',{id:node.id||'',value:d.value});});
    markFocus(d,node,host);
    dbox.appendChild(d);
    return dbox;
  }
  return fieldIn(t,node,p,ctx,host);
}

// Re-rendering a panel throws away whatever had the caret. The page already
// redraws for a state change, so a slider that loses focus mid-drag is not a
// theoretical problem: the key is recorded on focus and restored after paint.
function markFocus(el,node,host){
  var k=node.id||('k'+(host.__uirSeq=(host.__uirSeq||0)+1));
  el.__uirKey=k;
  el.setAttribute('data-uir-key',k);
  el.addEventListener('focus',function(){host.__uirFocusKey=k;});
  return el;
}

function findByKey(root,key){
  if(!root||!root.children)return null;
  for(var i=0;i<root.children.length;i++){
    var el=root.children[i];
    if(el&&el.__uirKey===key)return el;
    var hit=findByKey(el,key);
    if(hit)return hit;
  }
  return null;
}

function container(t,node,p,ctx,depth,host){
  if(t==='card'){
    var c=mk('div','uir-card');
    if(p.title)c.appendChild(put(mk('div','uir-cap'),p.title));
    kids(node,ctx,depth,host).forEach(function(k){c.appendChild(k);});
    return c;
  }
  if(t==='column'){
    var col=mk('div','uir-col');
    kids(node,ctx,depth,host).forEach(function(k){col.appendChild(k);});
    return col;
  }
  if(t==='row'){
    var row=mk('div','uir-row');
    kids(node,ctx,depth,host).forEach(function(k){
      var cell=mk('div','uir-cell');
      cell.appendChild(k);
      row.appendChild(cell);
    });
    return row;
  }
  if(t==='grid'){
    var grid=mk('div','uir-grid');
    var cols=Math.max(1,Math.min(6,num(p.cols,2)));
    grid.style.gridTemplateColumns='repeat(auto-fit,minmax(min(100%,max(132px,calc((100% - '+((cols-1)*10)+'px) / '+cols+'))),1fr))';
    kids(node,ctx,depth,host).forEach(function(k){grid.appendChild(k);});
    return grid;
  }
  if(t==='tabs'){
    var wrap=mk('div'),bar=mk('div','uir-tabs'),panes=kids(node,ctx,depth,host);
    var labels=arr(p.tabs);
    if(!panes.length)return put(mk('div','uir-empty'),'（tabs 没有内容）');
    panes.forEach(function(pane,i){
      var btn=put(mk('button','uir-tab'),labels?say(labels[i]==null?'':labels[i]):('选项 '+(i+1)));
      btn.type='button';
      btn.setAttribute('aria-selected',i===(node.__uirTab||0)?'true':'false');
      btn.addEventListener('click',function(){
        node.__uirTab=i;var all=bar.querySelectorAll('button');
        for(var k=0;k<all.length;k++)all[k].setAttribute('aria-selected','false');
        btn.setAttribute('aria-selected','true');
        panes.forEach(function(pane2,j){pane2.hidden=(j!==i);});
        signal(host,'uir-change',{id:node.id||'',tab:i});
      });
      bar.appendChild(btn);
      pane.hidden=(i!==(node.__uirTab||0));
    });
    wrap.appendChild(bar);
    panes.forEach(function(pane){wrap.appendChild(pane);});
    return wrap;
  }
  if(t==='accordion'){
    // Children are built one at a time against their NODE, not the element they
    // produced: the summary comes from the node's own title, and the element no
    // longer knows its source.
    var acc=mk('div'), items=arr(node.children)||[],opened=0;
    for(var ai=0;ai<items.length;ai++){
      var childNode=items[ai];
      var childEl=build(childNode,ctx,depth+1,host);
      // build() returns null for a child whose when is false — it should leave
      // no empty fold behind.
      if(!childEl)continue;
      var det=mk('details','uir-details');
      if(opened++===0)det.open=true;
      det.appendChild(put(mk('summary'),childNode.__uirTitle||('第 '+(ai+1)+' 项')));
      // A title child already said it; printing the heading again inside the
      // body reads as a duplicated paragraph.
      if(!childNode.__uirIsTitle)det.appendChild(childEl);
      acc.appendChild(det);
    }
    return acc;
  }
  if(t==='timeline'){
    var ul=mk('ul','uir-timeline'), entries=arr(node.children)||[];
    for(var ti=0;ti<entries.length;ti++){
      var entryNode=entries[ti];
      var entryEl=build(entryNode,ctx,depth+1,host);
      if(!entryEl)continue;
      var li=mk('li');
      if(entryNode.__uirTime)li.appendChild(put(mk('time'),entryNode.__uirTime));
      li.appendChild(entryEl);
      ul.appendChild(li);
    }
    return ul;
  }
  // form
  var form=mk('div','uir-col');
  kids(node,ctx,depth,host).forEach(function(k){form.appendChild(k);});
  if(p.submit){
    var sb=put(mk('button','uir-btn'),p.submit===true?'提交':say(p.submit));
    sb.type='button';
    sb.addEventListener('click',function(){signal(host,'uir-submit',{id:node.id||''});});
    form.appendChild(sb);
  }
  return form;
}

// <details> needs a summary string, and a title child already says it.

// ---------------------------------------------------------------------------
// 4.5 charts and formulas.
//
// A chart is the one component whose cost is not paid once per document but once
// per POINT, and a live panel that rebuilds two thousand line segments every
// frame is a slideshow. So the curve lives on an offscreen bitmap: pushing a
// point shifts that bitmap one column left and strokes one segment, which costs
// the same whether the window holds 20 points or 2000. A full repaint happens
// only when something a bitmap cannot survive changes -- size, range, chart
// type, or a replace instead of an append.
//
// A formula has no canvas at all: it is parsed into elements (sup/sub/fraction
// boxes), so nothing the model writes is ever executed or assigned as HTML.
// ---------------------------------------------------------------------------

var CHART_POINTS=2000;   // hard cap per series, the same number the board allows
var CHART_WINDOW=200;    // points a push() keeps on screen by default

function parseSeries(v){
  var out=[];
  if(typeof v==='number')return isFinite(v)?[v]:out;
  var parts=typeof v==='string'?v.split(/[,\s]+/):arr(v);
  if(!parts&&typeof ArrayBuffer!=='undefined'&&ArrayBuffer.isView(v))parts=v;
  if(!parts)return out;
  for(var i=0;i<parts.length&&i<CHART_POINTS;i++){
    if(parts[i]==='')continue;
    var n=Number(parts[i]);
    if(!isFinite(n))break;   // junk ends the series, exactly as on the board
    out.push(n);
  }
  return out;
}

function chartCss(){
  styles();
  if(document.getElementById('uir-chart-css'))return;
  var s=mk('style');
  s.id='uir-chart-css';
  s.textContent=[
    '.uir-chart{position:relative;margin:8px 0;background:var(--uir-bg);border:1px solid var(--uir-line);border-radius:10px;padding:6px;box-sizing:border-box}',
    '.uir-chart canvas{display:block;width:100%;height:100%}',
    '.uir-chart .uir-cap{position:absolute;left:10px;top:6px;font-size:11.5px;color:var(--uir-dim)}',
    '.uir-math{font-family:Georgia,"Times New Roman",serif;font-size:15px;line-height:1.6;padding:4px 0}',
    '.uir-math .uir-frac{display:inline-flex;flex-direction:column;vertical-align:middle;text-align:center;margin:0 2px}',
    '.uir-math .uir-num{border-bottom:1px solid currentColor;padding:0 3px}',
    '.uir-math .uir-den{padding:0 3px}',
    '.uir-math .uir-sqrt-t{border-top:1px solid currentColor;padding-left:2px}',
    '.uir-math .uir-big{font-size:1.35em;vertical-align:-.1em}'
  ].join('');
  (document.head||document.documentElement).appendChild(s);
}

// A canvas cannot use CSS colours, so the two it needs are resolved once from
// the theme it was dropped into: currentColor for the grid and the axis
// numbers, --uir-acc for the series. Hardcoded values made the chart blank on
// the light palette (white labels on a light card).
function chartInk(c){
  var s=String(c),m=s.match(/rgba?\(([^)]+)\)/);
  if(m){
    var p=m[1].split(/[,\s/]+/).filter(Boolean);
    return [p[0],p[1],p[2]].map(function(v){return Math.round(parseFloat(v));}).join(',');
  }
  // color-mix() computes to color(srgb r g b[ / a]) with 0..1 channels; before
  // this branch existed the series fell back to blue on every palette.
  m=s.match(/color\(srgb ([^)]+)\)/);
  if(m){
    var q=m[1].split(/[\s/]+/).filter(Boolean);
    return [q[0],q[1],q[2]].map(function(v){return Math.round(parseFloat(v)*255);}).join(',');
  }
  return '128,128,128';
}

function chartLayout(st){
  var wrap=st.wrap,cv=st.cv;
  var cssW=Math.max(120,(wrap.clientWidth||st.fallbackW||320));
  var cssH=Math.max(60,(wrap.clientHeight||st.fallbackH||160));
  var dpr=Math.max(1,Math.min(3,(window.devicePixelRatio||1)));
  var wantW=Math.round(cssW*dpr),wantH=Math.round(cssH*dpr);
  if(cv.width!==wantW||cv.height!==wantH){
    cv.width=wantW;cv.height=wantH;
    st.painted=0;                       // a resized bitmap has nothing left to keep
  }
  st.w=cv.width;st.h=cv.height;st.dpr=dpr;
  st.padL=Math.round(32*dpr);st.padR=Math.round(6*dpr);
  st.padT=Math.round(8*dpr);st.padB=Math.round(16*dpr);
  var win=st.win||CHART_WINDOW;
  var avail=Math.max(2,st.w-st.padL-st.padR);
  var step=avail/Math.max(1,win-1);
  st.col=step<1?step:Math.floor(step);
  st.plotW=st.col*(win-1);
  if(!st.plot){st.plot=document.createElement('canvas');st.p2=st.plot.getContext('2d');}
  if(!st.scratch){st.scratch=document.createElement('canvas');st.s2=st.scratch.getContext('2d');}
  if(!st.colors)st.colors=chartPalette(st);
  // The first layout can happen while the panel is still detached (the runtime
  // builds the tree off-document and only then attaches it). getComputedStyle
  // sees no palette there, the probe colour falls back and the series would
  // stay blue for the life of the element -- so re-read it once it is connected.
  else if(st.paletteOk===false&&st.wrap.isConnected)st.colors=chartPalette(st);
  if(st.plot.width!==st.w||st.plot.height!==st.h){
    st.plot.width=st.w;st.plot.height=st.h;
    st.scratch.width=st.w;st.scratch.height=st.h;
    st.painted=0;
  }
}

// A host without getComputedStyle (the test DOM) still has to paint: the colours
// are a nicety, the picture is not.
function paletteRefresh(root){
  if(!root||!root.querySelectorAll)return;
  var list=root.querySelectorAll('.uir-chart');
  for(var i=0;i<list.length;i++){
    var st=list[i].__uir;
    if(!st||st.paletteOk!==false)continue;
    chartLayout(st);
    chartDraw(st);
  }
}

function chartPalette(st){
  var ink='234,243,244',acc='76,141,255';
  st.paletteOk=false;
  try{
    ink=chartInk(getComputedStyle(st.wrap).color);
    var probe=mk('span');
    probe.style.cssText='position:absolute;visibility:hidden;color:var(--uir-acc)';
    st.wrap.appendChild(probe);
    acc=chartInk(getComputedStyle(probe).color);
    st.wrap.removeChild(probe);
    if(acc==='128,128,128'){acc='76,141,255';}else{st.paletteOk=true;}
    if(ink==='128,128,128')ink='234,243,244';
  }catch(e){}
  return {grid:'rgba('+ink+',.12)',label:'rgba('+ink+',.72)',line:'rgba('+acc+',.95)',fill:'rgba('+acc+',.18)',bar:'rgba('+acc+',.85)'};
}

function chartX(st,i){return st.padL+i*st.col;}
function chartY(st,v){
  var span=st.hi-st.lo;
  if(!isFinite(span)||span===0)span=1;
  var t=(v-st.lo)/span;
  return st.padT+(1-t)*(st.h-st.padT-st.padB);
}

function chartGrid(st,p){
  p.strokeStyle=(st.colors&&st.colors.grid)||'rgba(128,128,128,.14)';
  p.lineWidth=Math.max(1,Math.round(st.dpr*0.6));
  for(var k=0;k<=3;k++){
    var y=st.padT+(st.h-st.padT-st.padB)*k/3;
    p.beginPath();p.moveTo(st.padL,y);p.lineTo(st.padL+st.plotW,y);p.stroke();
  }
}

function chartStroke(st,from,to){
  var p=st.p2,d=st.data;
  if(to<=from)return;
  from=Math.max(0,from);
  if(st.type==='bar'){
    var bw=Math.max(1,Math.floor(st.col*0.62));
    var zero=chartY(st,Math.max(st.lo,Math.min(st.hi,0)));
    for(var i=from;i<to;i++){
      var x=chartX(st,i),y=chartY(st,d[i]);
      p.fillStyle=(st.colors&&st.colors.bar)||'rgba(76,141,255,.85)';
      p.fillRect(x-Math.floor(bw/2),Math.min(y,zero),bw,Math.max(1,Math.abs(zero-y)));
    }
    return;
  }
  p.strokeStyle=(st.colors&&st.colors.line)||'rgba(76,141,255,.95)';
  p.lineWidth=Math.max(1,Math.round(st.dpr*1.4));
  p.lineJoin='round';p.lineCap='round';
  if(st.type==='scatter'){
    for(var j=from;j<to;j++){
      p.beginPath();
      p.arc(chartX(st,j),chartY(st,d[j]),Math.max(1.2,st.dpr*1.3),0,Math.PI*2);
      p.fillStyle=(st.colors&&st.colors.line)||'rgba(76,141,255,.95)';p.fill();
    }
    return;
  }
  var start=Math.max(0,from-1);
  p.beginPath();
  for(var k=start;k<to;k++){
    var xx=chartX(st,k),yy=chartY(st,d[k]);
    if(k===start)p.moveTo(xx,yy);else p.lineTo(xx,yy);
  }
  if(st.type==='area'&&to>start){
    var base=st.h-st.padB;
    p.lineTo(chartX(st,to-1),base);
    p.lineTo(chartX(st,start),base);
    p.closePath();
    p.fillStyle=(st.colors&&st.colors.fill)||'rgba(76,141,255,.18)';
    p.fill();
    p.beginPath();
    for(var m=start;m<to;m++){
      var mx=chartX(st,m),my=chartY(st,d[m]);
      if(m===start)p.moveTo(mx,my);else p.lineTo(mx,my);
    }
  }
  p.stroke();
}

function chartBlit(st){
  var c2=st.c2;
  c2.clearRect(0,0,st.w,st.h);
  chartGrid(st,c2);
  c2.drawImage(st.plot,0,0);
  c2.fillStyle=(st.colors&&st.colors.label)||'rgba(128,128,128,.72)';
  c2.font=Math.round(st.dpr*10)+'px system-ui,sans-serif';
  c2.textAlign='right';c2.textBaseline='middle';
  c2.fillText(String(st.hi),st.padL-Math.round(st.dpr*3),st.padT);
  c2.fillText(String(st.lo),st.padL-Math.round(st.dpr*3),st.h-st.padB);
  c2.textAlign='left';
}

// Full repaint: the price is one pass over the window, and it is only paid when
// the shape of the picture changed, not when a number arrived.
function chartDraw(st){
  var win=st.win||CHART_WINDOW;
  if(st.data.length>win)st.data=st.data.slice(st.data.length-win);
  st.win=win;
  var r=chartRangeOf(st);
  st.lo=r[0];st.hi=r[1];
  st.p2.clearRect(0,0,st.w,st.h);
  chartStroke(st,0,st.data.length);
  st.painted=st.data.length;
  st.draws=(st.draws||0)+1;
  chartBlit(st);
}

function chartRangeOf(st){
  var a=Infinity,b=-Infinity;
  for(var i=0;i<st.data.length;i++){if(st.data[i]<a)a=st.data[i];if(st.data[i]>b)b=st.data[i];}
  if(st.fixedLo!=null&&isFinite(st.fixedLo))a=st.fixedLo;
  if(st.fixedHi!=null&&isFinite(st.fixedHi))b=st.fixedHi;
  if(!isFinite(a)||!isFinite(b)){a=0;b=1;}
  if(a===b){a=a-1;b=b+1;}
  return [a,b];
}

function chartSet(st,list,type){
  if(type)st.type=type;
  st.data=list.slice(0,st.win||CHART_WINDOW);
  st.painted=0;
  chartDraw(st);
}

// One point. Shifts the bitmap one column and strokes one segment: the work does
// not grow with the window size, which is the whole reason a 2000-point monitor
// stays fluid.
function chartPush(st,v){
  if(!st||!st.p2||!isFinite(v))return false;
  var win=st.win||CHART_WINDOW;
  st.data.push(v);
  var rolling=st.data.length>win;
  var dropped=rolling?st.data.shift():null;
  // The bitmap holds `painted` points. After an append it holds one fewer than the
  // data (the window full case: same count), and both are exactly what shifting by
  // one column fixes. Anything else means the picture changed shape.
  var fresh=(st.painted===st.data.length||st.painted===st.data.length-1);
  if(!fresh||st.data.length<2||v<st.lo||v>st.hi||
     (rolling&&(st.col<1||(st.fixedLo==null&&dropped===st.lo)||(st.fixedHi==null&&dropped===st.hi)))){
    chartDraw(st);
    return true;
  }
  if(!rolling){
    chartStroke(st,st.data.length-1,st.data.length);
    st.painted=st.data.length;
    chartBlit(st);
    return true;
  }
  var p=st.p2;
  st.s2.clearRect(0,0,st.w,st.h);
  st.s2.drawImage(st.plot,0,0);
  p.clearRect(0,0,st.w,st.h);
  p.save();
  p.beginPath();
  p.rect(st.padL,0,st.plotW+st.padR,st.h);
  p.clip();
  p.drawImage(st.scratch,-st.col,0);
  chartStroke(st,st.data.length-1,st.data.length);
  p.restore();
  chartBlit(st);
  return true;
}

function chartEl(node,ctx,host){
  chartCss();
  var p=props(node);
  var type=key(p.type||'line');
  var cssH=Math.max(60,Math.min(480,num(p.height,160)));
  var win=Math.floor(Math.max(2,Math.min(CHART_POINTS,num(p.window,CHART_WINDOW))));
  var lo=isFinite(Number(p.min))&&p.min!=null?Number(p.min):null;
  var hi=isFinite(Number(p.max))&&p.max!=null?Number(p.max):null;
  var st=node.__uirChart;
  if(!st){
    var wrap=mk('div','uir-chart');
    var cv=mk('canvas');
    wrap.appendChild(cv);
    st=node.__uirChart={cv:cv,wrap:wrap,c2:null,p2:null,s2:null,type:'',data:[],painted:0,
      draws:0,lo:0,hi:0,w:0,h:0,col:1,plotW:1,label:null};
  }
  st.wrap.style.height=cssH+'px';
  st.wrap.__uir=st;   // paletteRefresh() looks a chart up from the element, not the tree
  var c2=st.cv.getContext?st.cv.getContext('2d'):null;
  if(!c2){
    // No canvas at all (a text browser, or a test double): say how many points
    // there are instead of showing an empty box.
    var d0=parseSeries(p.series);
    return put(mk('div','uir-text'),'图表（'+d0.length+' 点）');
  }
  st.c2=c2;
  if(!st.label){
    st.label=mk('div','uir-cap');
    st.wrap.appendChild(st.label);
  }
  put(st.label,p.label||'');
  var reset=!st.initialized||st.series!==p.series;
  var reshape=st.type!==type||st.win!==win||st.fixedLo!==lo||st.fixedHi!==hi;
  st.fallbackW=Math.min(1536,num(p.width,320));
  st.fallbackH=cssH;
  st.type=type;
  st.win=win;
  st.fixedLo=lo;
  st.fixedHi=hi;
  chartLayout(st);
  if(reset){
    st.initialized=true;
    st.series=p.series;
    chartSet(st,parseSeries(p.series),type);
  }else if(reshape||st.painted===0){
    chartDraw(st);
  }else {
    chartBlit(st);
  }
  return st.wrap;
}

function chartHandle(st){
  return {
    push:function(v){chartPush(st,Number(v));return st.data.slice();},
    set:function(list){chartSet(st,parseSeries(list),st.type);return st.data.slice();},
    data:function(){return st.data.slice();},
    type:function(){return st.type;},
    size:function(){return {w:st.w,h:st.h,col:st.col,points:st.data.length,lo:st.lo,hi:st.hi,draws:st.draws||0};}
  };
}

// --- formulas -------------------------------------------------------------
var MATH_SYM={alpha:'\u03b1',beta:'\u03b2',gamma:'\u03b3',delta:'\u03b4',epsilon:'\u03b5',
  zeta:'\u03b6',eta:'\u03b7',theta:'\u03b8',iota:'\u03b9',kappa:'\u03ba',lambda:'\u03bb',
  mu:'\u03bc',nu:'\u03bd',xi:'\u03be',pi:'\u03c0',rho:'\u03c1',sigma:'\u03c3',tau:'\u03c4',
  phi:'\u03c6',chi:'\u03c7',psi:'\u03c8',omega:'\u03c9',Gamma:'\u0393',Delta:'\u0394',
  Theta:'\u0398',Lambda:'\u039b',Pi:'\u03a0',Sigma:'\u03a3',Phi:'\u03a6',Psi:'\u03a8',
  Omega:'\u03a9',infty:'\u221e',times:'\u00d7',cdot:'\u00b7',pm:'\u00b1',mp:'\u2213',
  le:'\u2264',leq:'\u2264',ge:'\u2265',geq:'\u2265',ne:'\u2260',neq:'\u2260',
  approx:'\u2248',equiv:'\u2261',to:'\u2192',rightarrow:'\u2192',leftarrow:'\u2190',
  sum:'\u2211',prod:'\u220f',int:'\u222b',partial:'\u2202',nabla:'\u2207',deg:'\u00b0',
  quad:'\u2003',qquad:'\u2003\u2003',space:' '};

function mathText(parent,txt){
  if(txt==='')return null;
  var node=document.createTextNode(txt);
  parent.appendChild(node);
  return node;
}

// Reads one argument: a {...} group, a \command, or a single character.
function mathArg(src,i,depth){
  if(i>=src.length)return {frag:null,next:i};
  if(src[i]==='{'){
    var frag=document.createDocumentFragment();
    var j=mathSeq(src,i+1,frag,depth+1);
    return {frag:frag,next:src[j]==='}'?j+1:j};
  }
  if(src[i]==='\\'){
    var frag2=document.createDocumentFragment();
    var k=mathSeq(src,i,frag2,depth+1);
    return {frag:frag2,next:k};
  }
  var f3=document.createDocumentFragment();
  mathText(f3,src[i]);
  return {frag:f3,next:i+1};
}

function mathSeq(src,i,parent,depth){
  if(depth>12)return src.length;          // a deep nest is a typo, not a formula
  while(i<src.length){
    var ch=src[i];
    if(ch==='}')return i;
    if(ch==='{'){
      i=mathSeq(src,i+1,parent,depth+1);
      if(src[i]==='}')i++;
      continue;
    }
    if(ch==='^'||ch==='_'){
      var tag=ch==='^'?'sup':'sub';
      var arg=mathArg(src,i+1,depth+1);
      var holder=document.createElement(tag);
      if(arg.frag)holder.appendChild(arg.frag);
      var last=parent.lastChild;
      if(last&&last.nodeType===3){
        var box=document.createElement('span');
        parent.replaceChild(box,last);
        box.appendChild(last);
        box.appendChild(holder);
      }else if(last){
        last.appendChild(holder);
      }else{
        parent.appendChild(holder);
      }
      i=arg.next;
      continue;
    }
    if(ch!=='\\'){
      mathText(parent,ch);
      i++;
      continue;
    }
    // A command.
    var j=i+1,name='';
    while(j<src.length&&/[A-Za-z]/.test(src[j])){name+=src[j];j++;}
    if(!name){
      var esc=src[j]||'';
      mathText(parent,esc==='\\'?' ':(esc||'\\'));
      i=j+(esc?1:0);
      continue;
    }
    if(name==='frac'){
      var a=mathArg(src,j,depth+1);
      var b=mathArg(src,a.next,depth+1);
      var frac=document.createElement('span');
      frac.className='uir-frac';
      var numBox=document.createElement('span');
      numBox.className='uir-num';
      if(a.frag)numBox.appendChild(a.frag);
      var denBox=document.createElement('span');
      denBox.className='uir-den';
      if(b.frag)denBox.appendChild(b.frag);
      frac.appendChild(numBox);frac.appendChild(denBox);
      parent.appendChild(frac);
      i=b.next;
      continue;
    }
    if(name==='sqrt'){
      var s=mathArg(src,j,depth+1);
      var root=document.createElement('span');
      root.appendChild(document.createTextNode('\u221a'));
      var under=document.createElement('span');
      under.className='uir-sqrt-t';
      if(s.frag)under.appendChild(s.frag);
      root.appendChild(under);
      parent.appendChild(root);
      i=s.next;
      continue;
    }
    if(name==='text'||name==='mathrm'||name==='mathbf'||name==='operatorname'){
      var t=mathArg(src,j,depth+1);
      var plain=document.createElement('span');
      if(t.frag){
        plain.appendChild(t.frag);
        plain.textContent=plain.textContent;   // flatten: these are not math
      }
      parent.appendChild(plain);
      i=t.next;
      continue;
    }
    if(name==='left'||name==='right'){
      mathText(parent,src[j]||'');
      i=j+(src[j]?1:0);
      continue;
    }
    if(MATH_SYM[name]!==undefined){
      var big=(name==='sum'||name==='prod'||name==='int');
      if(big){
        var span=document.createElement('span');
        span.className='uir-big';
        span.textContent=MATH_SYM[name];
        parent.appendChild(span);
      }else{
        mathText(parent,MATH_SYM[name]);
      }
      i=j;
      continue;
    }
    // Unknown command: show it. Dropping it would turn a formula the model got
    // slightly wrong into a formula that silently means something else.
    mathText(parent,'\\'+name);
    i=j;
  }
  return i;
}

function mathEl(p){
  chartCss();
  var src=String(p.expr!=null?p.expr:(p.text!=null?p.text:(p.value!=null?p.value:'')));
  var box=mk('div','uir-math');
  if(!src){
    return put(box,'(空公式)');
  }
  // Keep the tiny renderer for older embedded WebViews without MathML.
  if(!document.createElementNS||!window.MathMLElement){mathSeq(src,0,box,0);return box;}
  return formula(src,true,box);
}

function build(node,ctx,depth,host){
  if(!node||typeof node!=='object'||arr(node))throw fail('节点不是对象');
  if(depth>CAP_DEPTH)throw fail('层级超过 '+CAP_DEPTH+' 层');
  if(++ctx.nodes>CAP_NODES)throw fail('节点超过 '+CAP_NODES+' 个');
  // A `when` that evaluates false removes the node entirely — no empty box, no
  // placeholder. It is decided here, before anything is created, so a hidden
  // node cannot leave half a component behind. When the caller supplied no
  // state at all, `when` is inert: state arrives in 4.4, and until a caller
  // says what the state IS, hiding content nobody could have set would look
  // like a broken page rather than an unmet condition.
  if(node.__uirWhen&&ctx.hasState&&!exprTruthy(exprWalk(node.__uirWhen,ctx.state)))return null;
var t=key(node.t),p=props(node);
  // Models shorten "column" ("col", "cols", "stack"); the validator folds the
  // same spellings, so fold them here before the kind table and the dispatch.
  if(t==='col'||t==='cols'||t==='stack')t='column';
  var kind=KINDS[t];
  if(!kind)return unknown(node,t,p);
  if(kind==='c'){
    var el=container(t,node,p,ctx,depth,host);
    return el;
  }
  if(kind==='t'){
    if(t==='callout')return put(mk('div','uir-callout '+(['ok','warn','bad'].indexOf(p.tone)>=0?p.tone:'')),p.text||p.label);
    if(t==='divider')return put(mk('div','uir-divider'),p.text);
    if(t==='math')return mathEl(p);
    if(t==='title'){var h=put(mk('div','uir-title'),p.text);node.__uirTitle=say(p.text);node.__uirIsTitle=true;return h;}
    if(t==='text')return put(mk('div','uir-text'),p.text);
    if(t==='markdown')return md(p.text,host);
    var pre=mk('pre','uir-pre');
    var code=put(mk('code'),p.code==null?p.text:p.code);
    if(p.lang)code.className='language-'+key(p.lang);
    pre.appendChild(code);
    return pre;
  }
  if(kind==='d'){
    if(t==='chart'){
      if(p.fn!=null||['pie','multi'].indexOf(key(p.type))>=0||(key(p.type)==='scatter'&&String(p.series).indexOf(':')>=0)){
        try{return plot(p,ctx.state);}catch(e){return put(mk('div','uir-callout warn'),e.uir||'图表数据无效');}
      }
      return chartEl(node,ctx,host);
    }
    if(p.calc!=null&&['metric','gauge','progress'].indexOf(t)>=0){
      try{
        var result=arithmetic(p.calc)(ctx.state);
        if(!isFinite(result))return put(mk('div','uir-callout warn'),(p.label||'结果')+' · 请检查输入或定义域');
        p=Object.assign({},p,{value:Number(shortNum(result))});
      }catch(e){return put(mk('div','uir-callout warn'),e.uir||'算式无效');}
    }
    if(t==='gauge'){
      var gauge=mk('div','uir-gauge'),ring=mk('div','uir-ring'),lo=num(p.min,0),max=num(p.max,100);
      var value=num(p.value,lo),pct=max>lo?Math.min(100,Math.max(0,(value-lo)*100/(max-lo))):0;
      ring.style.background='conic-gradient(var(--uir-acc) '+pct+'%,var(--uir-line) 0)';
      gauge.appendChild(ring);gauge.appendChild(put(mk('b'),say(p.label)+' '+value+say(p.unit)));
      return gauge;
    }
    if(t==='metric')return metric(p);
    if(t==='progress')return progress(p);
    if(t==='badge')return badge(p);
    var sc=mk('div','md-scroll');sc.appendChild(table(p));return sc;
  }
  return field(t,node,p,ctx,host);
}

// Fills the title/time bookkeeping used by accordion and timeline without a
// second pass: both need to look at a child before it is built.
function annotate(node,state,depth,budget){
  if(!node||typeof node!=='object'||arr(node))return;
  if(depth>CAP_DEPTH)throw fail('层级超过 '+CAP_DEPTH+' 层');
  if(++budget.n>CAP_NODES)throw fail('节点超过 '+CAP_NODES+' 个');
  if((node.t!=null&&node.type!=null)||(node.p!=null&&node.props!=null)||(node.c!=null&&node.children!=null))
    throw fail('组件同时使用了简写和完整字段');
  if(!node.t&&node.type){node.t=node.type;delete node.type;}
  if(!node.props&&node.p){node.props=node.p;delete node.p;}
  if(!node.children&&node.c){node.children=node.c;delete node.c;}
  var p=props(node);
  if(typeof p.bind==='string'&&BIND_NAME.test(p.bind)&&EXPR_DENY.indexOf(p.bind)<0){
    if(!Object.prototype.hasOwnProperty.call(state,p.bind)&&p.value!=null&&typeof p.value!=='object')state[p.bind]=p.value;
    node.__uirBind={value:p.bind};
    if(!node.id&&KINDS[key(node.t)]==='i')node.id=p.bind;
  }
  if(key(node.t)==='title'&&p.text!=null)node.__uirTitle=say(p.text);
  if(p.time!=null)node.__uirTime=say(p.time);
  // Compiled once, in a pre-pass, so a syntax error is a document-level refusal
  // (the page falls back to the code block) instead of a half-rendered page
  // discovered halfway down. False is decided later, per render, from state.
  if(typeof node.when==='string'){
    try{node.__uirWhen=exprCompile(node.when);}
    catch(e){throw fail('when 表达式不合法：'+((e&&e.uir)||'看不懂'));}
  }
  // Bindings are detected here, once: `resolveBinds` overwrites the prop with
  // the current value on every paint, so re-detecting afterwards would only ever
  // see a plain value and quietly drop the reference.
  detectBinds(node);
  var list=arr(node.children);
  if(list)for(var i=0;i<list.length;i++)annotate(list[i],state,depth+1,budget);
}

// One paint: a detached panel, or the reason there is none. Nothing is touched
// on the page until the whole document has built, so a refusal leaves the code
// block the page is already showing in place.
function paint(doc,host,state,setState){
  var wrap=mk('div','uir');
  wrap.setAttribute('data-uir','1');
  try{
    if(!doc||typeof doc!=='object'||arr(doc))throw fail('文档不是对象');
    // ui_render 的参数是 {"document":{...}}，模型常把那一层原样抄进 ui 围栏。
    // 两种形状是同一份文档：认掉外壳，省一轮"多包了一层"的返工。
    if(!doc.root&&doc.document&&typeof doc.document==='object'&&!arr(doc.document))doc=doc.document;
    if(num(doc.v,0)!==1)throw fail('这张页面不认识 schema v'+say(doc.v));
    if(!doc.root)throw fail('文档缺少 root');
    // setState is how a control reaches the controller: the paint context is the
    // only thing a component sees, so the writer has to travel in it.
    var ctx={nodes:0,state:state||{},hasState:state!==undefined,set:setState};
    resolveBinds(doc.root,ctx);
    var built=build(doc.root,ctx,1,host);
    if(doc.title)wrap.appendChild(put(mk('div','uir-title'),doc.title));
    if(built)wrap.appendChild(built);
  }catch(e){
    return {why:(e&&e.uir)?e.uir:'渲染失败'};
  }
  return {wrap:wrap};
}

// The state-aware handle. `render` stays what it was — a one-shot that cannot
// react — and mount is what 4.4 needs: a panel whose controls write into state,
// whose `when` follows state, and which repaints from the document it was given
// rather than from the DOM it produced.
function mount(doc,host,state){
  if(doc&&!doc.root&&doc.document)doc=doc.document;
  styles();
  var ctl={doc:doc,state:state||{},hasState:state!==undefined,host:host,wrap:null,error:''};
  ctl.get=function(name){return exprState(ctl.state,name);};
  ctl.set=function(name,value){
    if(typeof name!=='string'||!BIND_NAME.test(name))return ctl;
    ctl.state[name]=value;
    ctl.paint();
    // The page owns persistence, not the runtime: this is the only hook it needs
    // to save state after a control moves.
    if(ctl.onSet)ctl.onSet(ctl.state,name,value);
    return ctl;
  };
  ctl.unmount=function(){
    if(ctl.wrap&&ctl.wrap.parentNode)ctl.wrap.parentNode.removeChild(ctl.wrap);
    ctl.wrap=null;
    return ctl;
  };
  // A live chart is reachable from the page: `ctl.chart('cpu').push(42)` costs one
  // column of pixels, not one document repaint. Selection is by id, by index, or
  // by nothing at all (the first chart in the document).
  ctl.chart=function(sel){
    var list=[];
    (function walk(node){
      if(!node||typeof node!=='object'||arr(node))return;
      if(key(node.t)==='chart')list.push(node);
      var kids=arr(node.children);
      if(kids)for(var i=0;i<kids.length;i++)walk(kids[i]);
    })(doc&&doc.root);
    var pick=null;
    if(sel===undefined||sel===null||sel==='')pick=list[0]||null;
    else if(typeof sel==='number')pick=list[sel]||null;
    else for(var i=0;i<list.length;i++){if(String(list[i].id||'')===String(sel)){pick=list[i];break;}}
    if(!pick||!pick.__uirChart||!pick.__uirChart.c2)return null;
    return chartHandle(pick.__uirChart);
  };
  ctl.paint=function(){
    var focusKey=host.__uirFocusKey,active=document.activeElement;
    var cursor=active&&active.__uirKey===focusKey&&typeof active.selectionStart==='number'?
      [active.selectionStart,active.selectionEnd]:null;
    var out=paint(doc,host,ctl.hasState?ctl.state:undefined,function(name,value){ctl.set(name,value);});
    if(out.why){
      // A state value the document cannot survive (a when that now refers to a
      // missing name, say) keeps the last good panel rather than blanking the
      // page: the error is reported, the reader keeps something to look at.
      ctl.error=out.why;
      return ctl;
    }
    ctl.unmount();
    ctl.error='';
    ctl.wrap=out.wrap;
    host.appendChild(ctl.wrap);
    // paint() builds the tree detached, so a chart reads its colours before the
    // panel has a computed style. One frame after attach the palette exists.
    if(typeof requestAnimationFrame==='function'){
      requestAnimationFrame(function(){paletteRefresh(ctl.wrap);});
    }
    if(focusKey){
      var back=findByKey(ctl.wrap,focusKey);
      if(back&&back.focus){
        back.focus({preventScroll:true});
        if(cursor&&back.setSelectionRange)back.setSelectionRange(cursor[0],cursor[1]);
      }
    }
    return ctl;
  };
  // Annotations (when compilation, binding detection) run once per mount: they
  // are properties of the document, not of the state.
  try{
    if(doc&&typeof doc==='object'&&doc.root)annotate(doc.root,ctl.state,1,{n:0});
  }catch(e){
    ctl.error=(e&&e.uir)?e.uir:'渲染失败';
    return ctl;
  }
  return ctl.paint();
}

function render(doc,host,state){
  var ctl=mount(doc,host,state);
  return ctl.error||null;
}

function fromText(text,host,state){
  var doc;
  try{doc=JSON.parse(text);}
  catch(e){return '这段 UI 不是合法 JSON：'+(e&&e.message?e.message:'解析失败');}
  return render(doc,host,state);
}

// ---- page-level glue -------------------------------------------------------
// A ```ui block inside an answer is a live panel: it keeps its own state in
// localStorage under a key built from the conversation and the document, and a
// button press or a form submit becomes the next message. Both chat pages did
// this themselves, with two copies of the same thirty lines - and the copies had
// already drifted (the /ai one used `sessionId||sid`, the /agent one only `sid`).
// One implementation, here, next to the runtime it drives.
function pageHash(text){
  var h=5381;
  for(var i=0;i<text.length;i++)h=((h*33)^text.charCodeAt(i))>>>0;
  return h.toString(36);
}

// Returns null when the panel is live, or a sentence explaining why it is not -
// the caller prints the JSON and that sentence instead of a blank box.
function mountPage(box,body,opts){
  opts=opts||{};
  var doc;
  try{doc=JSON.parse(body);}
  catch(e){return '这段 UI 不是合法 JSON：'+((e&&e.message)||'解析失败');}
  box.__uirSession=opts.session||'';
  if(doc&&(doc.format==='openui'||doc.format==='open-generative-ui')&&typeof doc.source==='string'){
    upstreamPanel(box,doc,opts,!!opts.streaming);return null;
  }
  var key='uir:'+box.__uirSession+':'+pageHash(body);
  var saved={};
  try{saved=JSON.parse(localStorage.getItem(key)||'{}')||{};}catch(e){saved={};}
  var ctl=mount(doc,box,saved);
  if(ctl.error)return ctl.error;
  ctl.onSet=function(state){
    try{localStorage.setItem(key,JSON.stringify(state));}catch(e){}
  };
  var send=typeof opts.send==='function'?opts.send:function(){};
  box.addEventListener('uir-action',function(ev){
    var d=(ev&&ev.detail)||{};
    if(d.action)send(String(d.action));
  });
  box.addEventListener('uir-submit',function(ev){
    var d=(ev&&ev.detail)||{};
    var state={};
    for(var k in ctl.state){
      if(Object.prototype.hasOwnProperty.call(ctl.state,k))state[k]=ctl.state[k];
    }
    send((d.action?String(d.action):'表单提交')+'：'+JSON.stringify(state));
  });
  return null;
}

window.UIRender={arithmetic:arithmetic,render:render,fromText:fromText,mount:mount,evalExpr:evalExpr,version:1,
  caps:function(){return {nodes:CAP_NODES,depth:CAP_DEPTH,expr:EXPR_MAX,points:CHART_POINTS};}};
// Local workspace. Only user-approved notes and the current plan travel with requests.
function button(text,click){
  var b=put(mk('button','desk-btn'),text);b.type='button';b.onclick=click;return b;
}
function dialog(title){
  styles();
  var d=mk('dialog','desk'),bar=mk('div','desk-bar'),body=mk('div','desk-body');
  bar.append(put(mk('strong'),title),button('关闭',function(){d.close();}));
  d.append(bar,body);document.body.appendChild(d);
  d.addEventListener('close',function(){d.remove();});
  d.showModal();return {root:d,body:body,bar:bar};
}
function localGet(k,fallback){
  try{var raw=localStorage.getItem(k);if(raw)return JSON.parse(raw);}catch(e){}
  return fallback;
}
function storageMessage(){
  return window.origin==='null'||location.origin==='null'?'已暂存，退出后可能丢失':'已保存';
}
function localSet(k,v){
  try{if(v==null||v==='')localStorage.removeItem(k);else localStorage.setItem(k,JSON.stringify(v));return true;}
  catch(e){return false;}
}
function getJSON(url){
  return fetch(url,{cache:'no-store'}).then(function(r){if(!r.ok)throw Error('HTTP '+r.status);return r.json();})
    .then(function(d){if(d.ok===false)throw Error(d.message||'读取失败');return d;});
}
function workspace(trigger,session,send){
  styles();
  var prefix='',owner='',admin=false,notes='',project='',instructions='',skill='',draft=[],lastId=session();
  var ready=getJSON('/api/session').then(function(d){
    if(!d.user||!d.user.name)return;
    owner=d.user.name;prefix='desk:v1:'+encodeURIComponent(d.user.name)+':';admin=d.user.role==='admin';
    notes=localGet(prefix+'notes','');refresh();
  }).catch(function(){});
  function taskKey(){return prefix+'tasks:'+session();}
  function tasks(){return prefix&&session()?localGet(taskKey(),[]):draft;}
  function saveTasks(items){
    if(prefix&&session()){if(!localSet(taskKey(),items.length?items:null))return false;}
    else draft=items;
    refresh();return true;
  }
  function refresh(){
    var items=tasks(),left=items.filter(function(t){return !t.done;}).length;
    trigger.title=project?'当前项目 '+project:'';
    put(trigger,'工作区'+(project?' · '+project.slice(0,10):'')+(left?' · '+left+' 待办':'')+(notes?' · 记忆':''));
  }
  function switched(created){
    if(created&&!lastId&&session()&&draft.length&&prefix&&saveTasks(draft))draft=[];
    if(lastId&&lastId!==session()){
      project='';instructions='';skill='';
    }
    lastId=session();refresh();
  }
  function context(){
    if(prefix)notes=localGet(prefix+'notes','');
    var items=tasks(),out=[];
    if(notes)out.push('用户保存的偏好\n'+notes);
    if(project)out.push('当前项目 '+project+'\n'+instructions);
    if(skill)out.push('选用的项目技能\n'+skill);
    if(items.length)out.push('任务进展\n'+items.map(function(t){return (t.done?'[x] ':'[ ] ')+t.text;}).join('\n'));
    return out.join('\n\n');
  }
  function saved(){return prefix?localGet(prefix+'art',[]):[];}
  function preview(item){
    var panel=dialog(item.title),host=mk('div','ui-doc');
    panel.root.classList.add('desk-wide');
    panel.bar.prepend(button('全屏',function(){panel.root.classList.toggle('desk-full');}));
    panel.body.appendChild(host);
    var err=mountPage(host,item.body,{session:item.session,send:function(t){panel.root.close();send(t);}});
    if(err)put(host,err);
  }
  function decorate(panel,body){
    var doc=JSON.parse(body);doc=doc.document||doc;
    var item={body:body,title:String(doc.title||'交互面板').slice(0,60),session:panel.__uirSession,date:Date.now()};
    var bar=mk('div','desk-actions');
    bar.append(button('独立预览',function(){preview(item);}),button('保存到工作区',function(){
      var btn=this;
      ready.then(function(){
        if(!prefix){put(btn,'请先登录');return;}
        var list=saved().filter(function(v){return v.body!==body||v.session!==item.session;});
        if(list.length>=16){put(btn,'已满，请先删除旧面板');return;}
        put(btn,localSet(prefix+'art',[item].concat(list))?storageMessage():'浏览器存储不可用或已满');
      });
    }));
    panel.appendChild(bar);
  }
  function planBlock(body){
    var items=body.split('\n').map(function(s){return s.trim();}).filter(Boolean).slice(0,12).map(function(s){
      return {text:s.replace(/^[-*]?\s*(?:\[[ xX]\]\s*)?/,'').slice(0,96),done:/^[-*]?\s*\[[xX]\]/.test(s)};
    });
    var box=mk('div','desk-plan');
    items.forEach(function(t){box.appendChild(put(mk('div'),(t.done?'✓ ':'○ ')+t.text));});
    box.appendChild(button('加入计划',function(){
      var all=tasks();
      items.forEach(function(t){if(!all.some(function(v){return v.text===t.text;}))all.push(t);});
      put(this,all.length>12?'超出 12 项，请先整理':saveTasks(all)?'已加入':'保存失败');
    }));
    return box;
  }
  function openDesk(){
    var d=dialog('工作区'),tabs=mk('div','desk-tabs'),content=mk('div');
    d.body.append(tabs,content);
    function tab(title,paint){
      var b=button(title,function(){
        Array.from(tabs.children).forEach(function(t){t.setAttribute('aria-pressed',String(t===b));});
        content.replaceChildren();var pane=mk('div','desk-pane');content.appendChild(pane);paint(pane);
      });
      tabs.appendChild(b);return b;
    }
    var first=tab('面板',function library(pane){
      var demos=mk('div','desk-row');
      function demo(title,source){
        demos.appendChild(button(title,function(){
          var spec=typeof source==='string'?{format:'openui',source:source}:
            {format:'open-generative-ui',source:JSON.stringify(source)};
          d.root.close();preview({title:title,session:prefix+'demo',body:upstreamBody(spec)});
        }));
      }
      function level(measured){
        var title=measured?'你的实测状态':'正常空闲状态',red=measured?86:208;
        var shapes=[
          'SvgText("'+title+'",150,31,20,"ink","middle","semibold")',
          'SvgText("3.3V",21,82,15,"ink","middle")','SvgText("0V",28,214,15,"ink","middle")',
          'Line(51,77,278,77,"#10a452",4)','SvgText("D+",165,64,18,"#10a452","middle")',
          'Line(51,'+red+',278,'+red+',"#e32c32",4)',
          'SvgText("D−",165,'+(measured?111:195)+',18,"#e32c32","middle")',
          'SvgText('+(measured?'"异常",150,258,19,"#e32c32"':'"正常",150,258,19,"#10a452"')+',"middle")'
        ];
        if(measured)for(var x=51;x<278;x+=12)shapes.push('Line('+x+',208,'+(x+6)+',208,"muted",1.5,0.5)');
        return 'Svg(['+shapes.join(',')+'],"0 0 300 280","'+title+'")';
      }
      demo('电平对比','root = Col([Card([Grid([left,right],2,238,4)])])\nleft = '+level(false)+'\nright = '+level(true));
      // The same bounded arithmetic grammar runs inside each CopilotKit example.
      function mathDemo(graph){
        var html='<label>'+(graph?'函数 · 多条曲线用英文分号分隔':'算式')+
          '<input id="expr" value="'+(graph?'state.a*sin(x);cos(x)':'sqrt(3^2 + 4^2)')+'"></label>';
        if(graph)html+='<label>参数 a <span></span><input type="range" min="-3" max="3" step="0.1" value="1"></label><svg viewBox="0 0 400 220"><line x1="0" x2="400" y1="110" y2="110" stroke="gray"/><line x1="200" x2="200" y1="0" y2="220" stroke="gray"/></svg>';
        function update(){
          var out=document.querySelector('output'),svg=document.querySelector('svg');
          var input=document.querySelector('#expr').value;
          out.className='';out.textContent='';
          try{
            if(!svg){
              var result=arithmetic(input)({});
              if(!Number.isFinite(result))throw fail('结果无定义');
              out.textContent=shortNum(result);return;
            }
            var a=Number(document.querySelector('[type=range]').value);
            document.querySelector('span').textContent=a;
            svg.querySelectorAll('path').forEach(function(p){p.remove();});
            input.split(';').slice(0,6).map(arithmetic).forEach(function(fn,i){
              var path=document.createElementNS(svg.namespaceURI,'path'),d='',move=true;
              for(var n=0;n<=400;n++){
                var y=110-32*fn({a:a},(n-200)*Math.PI/100);
                if(!isFinite(y)||Math.abs(y)>1000){move=true;continue;}
                d+=(move?'M':'L')+n+' '+y;move=false;
              }
              path.setAttribute('d',d);path.setAttribute('fill','none');path.setAttribute('stroke-width','2');
              path.setAttribute('stroke','hsl('+(215+i*137)+',75%,52%)');svg.appendChild(path);
            });
          }catch(e){out.className='warn';out.textContent=e.uir||'请检查输入';}
        }
        return {html:[html+'<output></output><small>支持 + − * / ^、pi、sin、cos、tan、sqrt、abs、log、exp 等，角度用弧度。</small>'],
          css:'body{margin:12px;font:16px/1.6 system-ui}input,svg,output{display:block;width:100%;box-sizing:border-box;margin:8px 0}input{padding:8px;font:inherit}output{font-size:24px}.warn{color:#db3535;font-size:16px}',
          jsFunctions:'var EXPR_DENY='+JSON.stringify(EXPR_DENY)+';\n'+[fail,arithmetic,exprState,shortNum,update].join('\n'),
          jsExpressions:['document.addEventListener("input", update)','update()']};
      }
      demo('科学计算器',mathDemo(false));
      demo('函数绘图',mathDemo(true));
      pane.appendChild(demos);
      var list=saved();
      pane.appendChild(put(mk('p'),list.length?'保存在当前浏览器，最多 16 个。':'在回答的交互面板下点「保存到工作区」，就能从这里重新打开。'));
      list.forEach(function(item,i){
        var row=mk('div','desk-row');
        row.append(button(item.title,function(){d.root.close();preview(item);}),
          put(mk('small'),new Date(item.date).toLocaleDateString()),
          button('删除',function(){
            if(!confirm('从工作区删除该面板？'))return;
            list.splice(i,1);if(localSet(prefix+'art',list)){pane.replaceChildren();library(pane);}
          }));
        pane.appendChild(row);
      });
    });
    tab('计划',function plan(pane){
      var items=tasks(),entry=mk('input'),msg=mk('small');
      entry.placeholder='添加一个步骤';entry.maxLength=96;
      function apply(){if(saveTasks(items)){pane.replaceChildren();plan(pane);}else put(msg,'保存失败');}
      function add(){
        if(!entry.value.trim()||items.length>=12)return;
        items.push({text:entry.value.trim(),done:false});apply();
      }
      entry.onkeydown=function(e){if(e.key==='Enter'&&!e.isComposing&&e.keyCode!==229)add();};
      var row=mk('div','desk-row');row.append(entry,button('添加',add));
      pane.append(put(mk('p'),'当前会话 · '+items.filter(function(t){return t.done;}).length+'/'+items.length+' 已完成。计划随下次提问发送。'),row,msg);
      items.forEach(function(item,i){
        var line=mk('div','desk-row'),check=mk('input'),label=mk('label');
        check.type='checkbox';check.checked=item.done;
        check.onchange=function(){item.done=check.checked;apply();};
        label.append(check,document.createTextNode(' '+item.text));
        line.append(label,button('移除',function(){items.splice(i,1);apply();}));pane.appendChild(line);
      });
    });
    tab('记忆',function(pane){
      var text=mk('textarea'),msg=mk('small');text.maxLength=600;text.value=notes;text.rows=6;
      text.placeholder='例如：默认用中文，用公制单位，解释时给一个例子。';
      pane.append(put(mk('p'),'仅保存在此浏览器，按登录名区分。保存后会随两页后续问题发给模型。请勿填写密码或密钥。'),text,
        button('保存记忆',function(){
          var value=text.value.trim();
          if(!prefix||!localSet(prefix+'notes',value)){put(msg,'未保存，请检查登录和浏览器存储');return;}
          notes=value;refresh();put(msg,notes?storageMessage():'已清空');
        }),button('清空',function(){if(prefix&&localSet(prefix+'notes',null)){text.value=notes='';refresh();put(msg,'已清空');}}),msg);
    });
    if(admin)tab('项目',function(pane){
      var pick=mk('select'),choose=mk('select'),info=mk('pre'),msg=mk('small'),ticket=0,guide='',selected='';
      function option(parent,text,value){var o=put(mk('option'),text);o.value=value;parent.appendChild(o);}
      option(pick,'不关联项目','');
      var apply=button('应用到本页',function(){
        project=pick.value;instructions=guide;skill=selected;
        refresh();put(msg,project?'已应用，重新载入页面后解除关联':'已解除');
      });
      apply.disabled=true;choose.disabled=true;
      pane.append(put(mk('p'),'从工作台项目加载 AGENTS.md，按需选择 SKILL.md。确认下方内容后才会随提问发送。'),pick,choose,info,apply,msg);
      function load(){
        var n=++ticket,base='?name='+encodeURIComponent(pick.value);
        guide=selected='';choose.disabled=true;choose.replaceChildren();option(choose,'不加载项目技能','');apply.disabled=true;
        put(info,'');put(msg,'');
        if(!pick.value){apply.disabled=false;return;}
        function read(path,limit){
          return getJSON('/api/workspace/file'+base+'&path='+encodeURIComponent(path)).then(function(d){
            if(typeof d.text!=='string'||d.text.length>limit)throw Error(path+' 内容过长或不可读，上限 '+limit+' 字符');
            return d.text;
          });
        }
        function error(e){if(n===ticket)put(msg,e.message);}
        choose.onchange=function(){
          var path=choose.value;apply.disabled=true;selected='';put(info,guide);put(msg,'');
          if(!path){apply.disabled=false;return;}
          read(path,1800).then(function(t){
            if(n!==ticket||path!==choose.value)return;
            selected=path+'\n'+t;put(info,guide+'\n'+selected);apply.disabled=false;
          }).catch(error);
        };
        getJSON('/api/workspace/files'+base).then(function(d){
          if(n!==ticket)return;
          var paths=d.files.map(function(f){return f.path;});
          paths.filter(function(p){return /^(?:skills\/[\w.-]+\/)?SKILL\.md$/i.test(p);}).forEach(function(p){option(choose,p,p);});
          var path=paths.find(function(p){return /^AGENTS\.md$/i.test(p);});
          return (path?read(path,1200):Promise.resolve('')).then(function(t){
            if(n!==ticket)return;
            choose.disabled=false;guide=t?'AGENTS.md\n'+t:'';put(info,guide||'未找到 AGENTS.md');apply.disabled=false;
            if(pick.value===project&&skill){choose.value=skill.split('\n')[0];if(choose.value)choose.onchange();}
          });
        }).catch(error);
      }
      pick.onchange=load;
      getJSON('/api/workspace').then(function(d){
        d.projects.forEach(function(p){option(pick,p.name,p.name);});pick.value=project;load();
      }).catch(function(e){put(msg,e.message);});
    });
    first.click();
  }
  trigger.onclick=function(){ready.then(openDesk);};
  return {owner:function(){return owner;},context:context,decorate:decorate,plan:planBlock,switched:switched};
}

window.UIPage={paintAnswer:paintAnswer,workspace:workspace,markdown:markdown,mount:mountPage,hash:pageHash};
})();
)JS";

}  // namespace

namespace UiRuntime {

const char* script() { return kScript; }

size_t scriptLength() { return sizeof(kScript) - 1; }

}  // namespace UiRuntime
