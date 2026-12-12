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
  title:'t',text:'t',markdown:'t',codeblock:'t',math:'t',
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
    '.uir-chart{position:relative;margin:8px 0;background:rgba(0,0,0,.18);border:1px solid var(--uir-line);border-radius:10px;padding:6px;box-sizing:border-box}',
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
  if(st.plot.width!==st.w||st.plot.height!==st.h){
    st.plot.width=st.w;st.plot.height=st.h;
    st.scratch.width=st.w;st.scratch.height=st.h;
    st.painted=0;
  }
}

function chartX(st,i){return st.padL+i*st.col;}
function chartY(st,v){
  var span=st.hi-st.lo;
  if(!isFinite(span)||span===0)span=1;
  var t=(v-st.lo)/span;
  return st.padT+(1-t)*(st.h-st.padT-st.padB);
}

function chartGrid(st,p){
  p.strokeStyle='rgba(255,255,255,.09)';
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
      p.fillStyle='rgba(88,166,255,.85)';
      p.fillRect(x-Math.floor(bw/2),Math.min(y,zero),bw,Math.max(1,Math.abs(zero-y)));
    }
    return;
  }
  p.strokeStyle='rgba(88,166,255,.95)';
  p.lineWidth=Math.max(1,Math.round(st.dpr*1.4));
  p.lineJoin='round';p.lineCap='round';
  if(st.type==='scatter'){
    for(var j=from;j<to;j++){
      p.beginPath();
      p.arc(chartX(st,j),chartY(st,d[j]),Math.max(1.2,st.dpr*1.3),0,Math.PI*2);
      p.fillStyle='rgba(88,166,255,.95)';p.fill();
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
    p.fillStyle='rgba(88,166,255,.18)';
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
  c2.fillStyle='rgba(255,255,255,.55)';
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
  mathSeq(src,0,box,0);
  return box;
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
  var t=key(node.t),kind=KINDS[t],p=props(node);
  if(!kind)return unknown(node,t,p);
  if(kind==='c'){
    var el=container(t,node,p,ctx,depth,host);
    return el;
  }
  if(kind==='t'){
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
    if(t==='chart')return chartEl(node,ctx,host);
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
  var key='uir:'+(opts.session||'')+':'+pageHash(body);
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

window.UIRender={render:render,fromText:fromText,mount:mount,evalExpr:evalExpr,version:1,
  caps:function(){return {nodes:CAP_NODES,depth:CAP_DEPTH,expr:EXPR_MAX,points:CHART_POINTS};}};
window.UIPage={mount:mountPage,hash:pageHash};
})();
)JS";

}  // namespace

namespace UiRuntime {

const char* script() { return kScript; }

size_t scriptLength() { return sizeof(kScript) - 1; }

}  // namespace UiRuntime
