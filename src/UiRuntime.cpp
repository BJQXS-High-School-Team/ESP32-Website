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
'.uir{--uir-bg:rgba(255,255,255,.04);--uir-line:rgba(255,255,255,.12);--uir-dim:rgba(230,237,243,.62);color:inherit;margin:10px 0;font:14px/1.6 system-ui,-apple-system,"Segoe UI",sans-serif}',
'.uir *{box-sizing:border-box}',
'.uir-card{background:var(--uir-bg);border:1px solid var(--uir-line);border-radius:12px;padding:14px 16px;margin:8px 0}',
'.uir-card>.uir-cap{color:var(--uir-dim);font-size:12px;margin-bottom:6px}',
'.uir-row{display:flex;gap:10px;flex-wrap:wrap}',
'.uir-row>.uir-cell{flex:1 1 160px;min-width:0}',
'.uir-col{display:flex;flex-direction:column;gap:8px}',
'.uir-grid{display:grid;gap:10px}',
'.uir-title{font-weight:600;font-size:15px;margin:10px 0 4px}',
'.uir-text{margin:5px 0;white-space:pre-wrap;overflow-wrap:anywhere}',
'.uir-md p{margin:6px 0}','.uir-md ul,.uir-md ol{margin:6px 0;padding-left:18px}',
'.uir-md code{background:rgba(255,255,255,.09);border-radius:4px;padding:1px 4px;font-size:12.5px}',
'.uir-pre{background:rgba(0,0,0,.28);border:1px solid var(--uir-line);border-radius:8px;padding:10px;overflow:auto;margin:8px 0}',
'.uir-pre code{font:12.5px/1.5 ui-monospace,SFMono-Regular,Consolas,monospace;background:none;padding:0}',
'.uir-metric{display:flex;flex-direction:column;gap:2px;padding:10px 12px;border:1px solid var(--uir-line);border-radius:10px}',
'.uir-metric b{font-size:22px;font-weight:600;line-height:1.15}',
'.uir-metric span{color:var(--uir-dim);font-size:12px}',
'.uir-bar{height:7px;border-radius:99px;background:rgba(255,255,255,.1);overflow:hidden;margin-top:8px}',
'.uir-bar>i{display:block;height:100%;background:#4c8dff;border-radius:99px}',
'.uir-badge{display:inline-flex;align-items:center;gap:5px;border-radius:99px;padding:2px 9px;font-size:12px;border:1px solid var(--uir-line)}',
'.uir-badge.ok{border-color:rgba(63,185,80,.5);color:#3fb950}',
'.uir-badge.warn{border-color:rgba(210,153,34,.5);color:#d29922}',
'.uir-badge.bad{border-color:rgba(248,81,73,.5);color:#f85149}',
'.uir-table{width:100%;border-collapse:collapse;font-size:13px}',
'.uir-table th,.uir-table td{border-bottom:1px solid var(--uir-line);padding:6px 8px;text-align:left;vertical-align:top}',
'.uir-table th{color:var(--uir-dim);font-weight:500;font-size:12px}',
'.uir-tabs{display:flex;gap:6px;flex-wrap:wrap;margin-bottom:8px}',
'.uir-tab{border:1px solid var(--uir-line);background:none;color:inherit;border-radius:99px;padding:3px 11px;font:inherit;font-size:12.5px;cursor:pointer}',
'.uir-tab[aria-selected="true"]{background:rgba(255,255,255,.12);border-color:rgba(255,255,255,.3)}',
'.uir-details{border:1px solid var(--uir-line);border-radius:10px;padding:8px 12px;margin:6px 0}',
'.uir-details>summary{cursor:pointer;font-weight:500}',
'.uir-timeline{list-style:none;margin:6px 0;padding:0 0 0 14px;border-left:1px solid var(--uir-line)}',
'.uir-timeline li{position:relative;margin:0 0 10px}',
'.uir-timeline li:before{content:"";position:absolute;left:-19px;top:6px;width:7px;height:7px;border-radius:99px;background:#4c8dff}',
'.uir-timeline time{display:block;color:var(--uir-dim);font-size:11.5px}',
'.uir-field{display:flex;flex-direction:column;gap:4px;margin:6px 0}',
'.uir-field>label{font-size:12px;color:var(--uir-dim)}',
'.uir-in{background:rgba(0,0,0,.25);border:1px solid var(--uir-line);border-radius:8px;color:inherit;padding:6px 9px;font:inherit;font-size:13px;width:100%}',
'.uir-btn{background:rgba(255,255,255,.1);border:1px solid var(--uir-line);border-radius:9px;color:inherit;font:inherit;font-size:13px;padding:6px 14px;cursor:pointer}',
'.uir-btn:hover{background:rgba(255,255,255,.16)}',
'.uir-seg{display:flex;border:1px solid var(--uir-line);border-radius:9px;overflow:hidden;width:max-content;max-width:100%}',
'.uir-seg button{background:none;border:0;border-right:1px solid var(--uir-line);color:inherit;font:inherit;font-size:12.5px;padding:5px 12px;cursor:pointer}',
'.uir-seg button:last-child{border-right:0}',
'.uir-seg button[aria-pressed="true"]{background:rgba(255,255,255,.14)}',
'.uir-unknown{border:1px dashed rgba(248,81,73,.5);border-radius:8px;padding:8px 10px;color:#f85149;font-size:12.5px;margin:6px 0}',
'.uir-empty{color:var(--uir-dim);font-size:12.5px}'
].join('');

var KINDS={card:'c',column:'c',row:'c',grid:'c',tabs:'c',accordion:'c',timeline:'c',form:'c',
  title:'t',text:'t',markdown:'t',codeblock:'t',
  table:'d',metric:'d',progress:'d',badge:'d',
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

// A deliberately tiny markdown: paragraphs, lists, **bold**, `code`. The page
// already has a fuller renderer for answers; this one only ever sees the inside
// of a markdown component, where anything fancier would be a second dialect.
function md(text,host,cls){
  var box=mk('div',cls||'uir-md');
  String(text==null?'':text).split(/\n{2,}/).forEach(function(block){
    if(!block.trim())return;
    var lines=block.split('\n');
    var isList=lines.every(function(l){return /^\s*([-*+]|\d+\.)\s+/.test(l);});
    var el;
    if(isList){
      el=mk(/^\s*\d+\./.test(lines[0])?'ol':'ul');
      lines.forEach(function(l){
        var li=mk('li');
        inline(l.replace(/^\s*([-*+]|\d+\.)\s+/,''),li,host);
        el.appendChild(li);
      });
    }else{
      el=mk('p');
      inline(lines.join('\n'),el,host);
    }
    box.appendChild(el);
  });
  return box;
}
function inline(text,parent,host){
  var re=/(\*\*[^*]+\*\*|`[^`]+`)/g,last=0,m;
  while((m=re.exec(text))){
    if(m.index>last)parent.appendChild(document.createTextNode(text.slice(last,m.index)));
    var tok=m[0];
    if(tok.charAt(0)==='*')parent.appendChild(put(mk('strong'),tok.slice(2,-2)));
    else parent.appendChild(put(mk('code'),tok.slice(1,-1)));
    last=re.lastIndex;
  }
  if(last<text.length)parent.appendChild(document.createTextNode(text.slice(last)));
}

function kids(node,ctx,depth,host){
  var out=[],children=arr(node.children);
  if(!children)return out;
  for(var i=0;i<children.length;i++)out.push(build(children[i],ctx,depth+1,host));
  return out;
}

function unknown(node,t,p){
  var box=mk('div','uir-unknown');
  box.appendChild(put(mk('b'),'未支持的组件 '+(t||'(没有 t)')));
  var detail=say(p);
  if(detail&&detail!=='{}')box.appendChild(put(mk('div'),detail));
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

function fieldIn(t,node,p,host){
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
  ctl.addEventListener('input',function(){signal(host,'uir-change',{id:node.id||'',value:ctl.value});});
  box.appendChild(ctl);
  return box;
}

function field(t,node,p,host){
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
    r.addEventListener('input',function(){show();signal(host,'uir-change',{id:node.id||'',value:Number(r.value)});});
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
    sel.addEventListener('change',function(){signal(host,'uir-change',{id:node.id||'',value:sel.value});});
    sbox.appendChild(sel);
    return sbox;
  }
  if(t==='checkbox'){
    var lab=mk('label','uir-field');
    lab.style.flexDirection='row';
    lab.style.alignItems='center';
    lab.style.gap='7px';
    var cb=mk('input');
    cb.type='checkbox';
    if(p.value===true||p.value==='true')cb.checked=true;
    cb.addEventListener('change',function(){signal(host,'uir-change',{id:node.id||'',value:cb.checked});});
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
      radio.addEventListener('change',function(){signal(host,'uir-change',{id:node.id||'',value:radio.value});});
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
    d.addEventListener('change',function(){signal(host,'uir-change',{id:node.id||'',value:d.value});});
    dbox.appendChild(d);
    return dbox;
  }
  return fieldIn(t,node,p,host);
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
    grid.style.gridTemplateColumns='repeat('+cols+',minmax(0,1fr))';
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
      btn.setAttribute('aria-selected',i===0?'true':'false');
      btn.addEventListener('click',function(){
        var all=bar.querySelectorAll('button');
        for(var k=0;k<all.length;k++)all[k].setAttribute('aria-selected','false');
        btn.setAttribute('aria-selected','true');
        panes.forEach(function(pane2,j){pane2.hidden=(j!==i);});
        signal(host,'uir-change',{id:node.id||'',tab:i});
      });
      bar.appendChild(btn);
      pane.hidden=(i!==0);
    });
    wrap.appendChild(bar);
    panes.forEach(function(pane){wrap.appendChild(pane);});
    return wrap;
  }
  if(t==='accordion'){
    // Children are built one at a time against their NODE, not the element they
    // produced: the summary comes from the node's own title, and the element no
    // longer knows its source.
    var acc=mk('div'), items=arr(node.children)||[];
    for(var ai=0;ai<items.length;ai++){
      var childNode=items[ai];
      var childEl=build(childNode,ctx,depth+1,host);
      var det=mk('details','uir-details');
      if(ai===0)det.open=true;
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
      var li=mk('li');
      if(entryNode.__uirTime)li.appendChild(put(mk('time'),entryNode.__uirTime));
      li.appendChild(build(entryNode,ctx,depth+1,host));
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

function build(node,ctx,depth,host){
  if(!node||typeof node!=='object'||arr(node))throw fail('节点不是对象');
  if(depth>CAP_DEPTH)throw fail('层级超过 '+CAP_DEPTH+' 层');
  if(++ctx.nodes>CAP_NODES)throw fail('节点超过 '+CAP_NODES+' 个');
  var t=key(node.t),kind=KINDS[t],p=props(node);
  if(!kind)return unknown(node,t,p);
  if(kind==='c'){
    var el=container(t,node,p,ctx,depth,host);
    return el;
  }
  if(kind==='t'){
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
    if(t==='metric')return metric(p);
    if(t==='progress')return progress(p);
    if(t==='badge')return badge(p);
    return table(p);
  }
  return field(t,node,p,host);
}

// Fills the title/time bookkeeping used by accordion and timeline without a
// second pass: both need to look at a child before it is built.
function annotate(node){
  if(!node||typeof node!=='object'||arr(node))return;
  var p=props(node);
  if(key(node.t)==='title'&&p.text!=null)node.__uirTitle=say(p.text);
  if(p.time!=null)node.__uirTime=say(p.time);
  var list=arr(node.children);
  if(list)for(var i=0;i<list.length;i++)annotate(list[i]);
}

function render(doc,host){
  styles();
  var wrap=mk('div','uir');
  wrap.setAttribute('data-uir','1');
  try{
    if(!doc||typeof doc!=='object'||arr(doc))throw fail('文档不是对象');
    if(num(doc.v,0)!==1)throw fail('这张页面不认识 schema v'+say(doc.v));
    if(!doc.root)throw fail('文档缺少 root');
    annotate(doc.root);
    var built=build(doc.root,{nodes:0},1,host);
    wrap.appendChild(built);
  }catch(e){
    return (e&&e.uir)?e.uir:'渲染失败';
  }
  host.appendChild(wrap);
  return null;
}

function fromText(text,host){
  var doc;
  try{doc=JSON.parse(text);}
  catch(e){return '这段 UI 不是合法 JSON：'+(e&&e.message?e.message:'解析失败');}
  return render(doc,host);
}

window.UIRender={render:render,fromText:fromText,version:1,caps:function(){return {nodes:CAP_NODES,depth:CAP_DEPTH};}};
})();
)JS";

}  // namespace

namespace UiRuntime {

const char* script() { return kScript; }

size_t scriptLength() { return sizeof(kScript) - 1; }

}  // namespace UiRuntime
