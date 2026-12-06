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
    r.addEventListener('input',function(){show();writeBind(node,ctx,Number(r.value));signal(host,'uir-change',{id:node.id||'',value:Number(r.value)});});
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
  if(t==='checkbox'){
    var lab=mk('label','uir-field');
    lab.style.flexDirection='row';
    lab.style.alignItems='center';
    lab.style.gap='7px';
    var cb=mk('input');
    cb.type='checkbox';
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
  return field(t,node,p,ctx,host);
}

// Fills the title/time bookkeeping used by accordion and timeline without a
// second pass: both need to look at a child before it is built.
function annotate(node){
  if(!node||typeof node!=='object'||arr(node))return;
  var p=props(node);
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
  if(list)for(var i=0;i<list.length;i++)annotate(list[i]);
}

// One paint: a detached panel, or the reason there is none. Nothing is touched
// on the page until the whole document has built, so a refusal leaves the code
// block the page is already showing in place.
function paint(doc,host,state,setState){
  var wrap=mk('div','uir');
  wrap.setAttribute('data-uir','1');
  try{
    if(!doc||typeof doc!=='object'||arr(doc))throw fail('文档不是对象');
    if(num(doc.v,0)!==1)throw fail('这张页面不认识 schema v'+say(doc.v));
    if(!doc.root)throw fail('文档缺少 root');
    // setState is how a control reaches the controller: the paint context is the
    // only thing a component sees, so the writer has to travel in it.
    var ctx={nodes:0,state:state||{},hasState:state!==undefined,set:setState};
    resolveBinds(doc.root,ctx);
    var built=build(doc.root,ctx,1,host);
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
  ctl.paint=function(){
    var focusKey=host.__uirFocusKey;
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
    if(focusKey){
      var back=findByKey(ctl.wrap,focusKey);
      if(back&&back.focus)back.focus();
    }
    return ctl;
  };
  // Annotations (when compilation, binding detection) run once per mount: they
  // are properties of the document, not of the state.
  try{
    if(doc&&typeof doc==='object'&&doc.root)annotate(doc.root);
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

window.UIRender={render:render,fromText:fromText,mount:mount,evalExpr:evalExpr,version:1,
  caps:function(){return {nodes:CAP_NODES,depth:CAP_DEPTH,expr:EXPR_MAX};}};
})();
)JS";

}  // namespace

namespace UiRuntime {

const char* script() { return kScript; }

size_t scriptLength() { return sizeof(kScript) - 1; }

}  // namespace UiRuntime
