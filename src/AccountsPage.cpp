#include "AccountsPage.h"

namespace {

// The page is a shell: every row comes from /api/users and /api/audit. Values
// are written with textContent rather than innerHTML because the audit text can
// contain a name a person typed, and a name that renders as markup is a bug
// waiting to be found by someone who types "<script>".
const char kPage[] = R"PAGE(<!doctype html><html lang=zh-CN><head>
<meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1">
<title>账号 · 设备</title><link rel="icon" href="/favicon.svg"><style>
:root{--bg:#0b1220;--card:#0d1526;--line:#1e2b45;--txt:#e8eef8;--dim:#93a6c4;--acc:#2f6bff;--warn:#f0a33b;--bad:#e5645f}
*{box-sizing:border-box;margin:0;padding:0}
body{color:var(--txt);background:var(--bg);font:14px/1.6 -apple-system,"PingFang SC","Microsoft YaHei",Arial,sans-serif;padding:18px 14px 48px}
main{max-width:760px;margin:0 auto;display:flex;flex-direction:column;gap:16px}
header{display:flex;align-items:baseline;gap:10px;flex-wrap:wrap}
h1{font-size:19px;font-weight:600}
header .sp{margin-left:auto}
a{color:var(--acc);text-decoration:none}
a:hover{text-decoration:underline}
.dim{color:var(--dim);font-size:12.5px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px}
.card h2{font-size:14px;font-weight:600;margin-bottom:10px}
table{width:100%;border-collapse:collapse;font-size:13px}
th,td{text-align:left;padding:7px 6px;border-bottom:1px solid var(--line);white-space:nowrap}
th{color:var(--dim);font-weight:500;font-size:12px}
tr:last-child td{border-bottom:none}
td.n{font-variant-numeric:tabular-nums}
.tag{display:inline-block;padding:0 6px;border-radius:5px;font-size:11.5px;border:1px solid var(--line)}
.tag.admin{color:#9ec1ff;border-color:#2a4a86;background:#12213c}
.tag.user{color:var(--dim)}
button{font:inherit;color:inherit;background:#152238;border:1px solid var(--line);border-radius:8px;padding:4px 10px;cursor:pointer}
button:hover{border-color:#33507f}
button.bad:disabled{opacity:.4;cursor:default}
form{display:grid;grid-template-columns:1fr 1fr auto;gap:8px;align-items:center}
input[type=text],input[type=password]{width:100%;font:inherit;color:inherit;background:#0a1120;border:1px solid var(--line);border-radius:8px;padding:7px 9px}
input:focus{outline:none;border-color:var(--acc)}
label.chk{display:flex;align-items:center;gap:6px;font-size:13px;color:var(--dim);white-space:nowrap}
#msg{min-height:20px;font-size:13px}
#msg.err{color:var(--bad)}
#msg.ok{color:#4dd6c1}
ol.audit{list-style:none;display:flex;flex-direction:column;gap:6px;font-size:12.5px;max-height:280px;overflow:auto}
ol.audit li{display:flex;gap:8px;align-items:baseline}
ol.audit .t{color:var(--dim);font-variant-numeric:tabular-nums;min-width:52px}
ol.audit .e{color:#9ec1ff;min-width:74px}
ol.audit .u{color:var(--dim)}
.empty{color:var(--dim);font-size:13px}
@media(max-width:560px){form{grid-template-columns:1fr}.hide-sm{display:none}}
input[type=checkbox],input[type=radio]{width:24px;height:24px;min-width:24px;padding:0;margin:0}select{min-height:26px}</style></head><body><main>
<header><h1>账号</h1><span class="dim">当前 @@ME@@</span><span class="sp"></span>
  <a href="/">← 看板</a><a href="/api/logout">退出</a></header>

<div class="card"><h2>已存在的账号</h2>
  <table><thead><tr><th>名称</th><th>角色</th><th>今日 token</th><th class=hide-sm>今日费用</th><th class=hide-sm>并发</th><th class=hide-sm>累计任务</th><th></th></tr></thead>
  <tbody id=users><tr><td colspan=6 class=empty>载入中…</td></tr></tbody></table>
  <p class=dim style="margin-top:8px">额度按本地日期每天零点归零；没有时钟时只有一个持久桶，不会自动归零。</p>
</div>

<div class="card"><h2>新建账号</h2>
  <form id=addf>
    <input id=nu type=text placeholder="用户名（1–23 个字符，不含空格）" autocomplete=off>
    <input id=np type=password placeholder="密码（至少 6 位）" autocomplete=new-password>
    <div style="display:flex;gap:8px;align-items:center">
      <label class=chk><input id=na type=checkbox> 管理员</label>
      <button type=submit>建号</button>
    </div>
  </form>
</div>

<div class="card"><h2>审计</h2>
  <ol class=audit id=audit><li class=empty>载入中…</li></ol>
  <p class=dim style="margin-top:8px">只留最近 24 条，并且只活到下次重启：这里的记录是给「刚才那是谁」用的，不是存档。</p>
</div>

<div id=msg></div>
</main><script>
var ME='@@ME@@';
// The board sends the stable identifiers from auth_event_name(); the words are
// the page's job, so the wire does not have to change when a label does.
var EV={login:'登录',logout:'退出',expired:'过期','login-failed':'登录失败',
        forbidden:'越权','quota':'超额','user-added':'建号','user-removed':'删号',
        'password-changed':'改密','token-revoked':'踢下线'};
function evName(id){return EV[id]||id||'';}
function el(tag,cls,text){var n=document.createElement(tag);if(cls)n.className=cls;if(text!=null)n.textContent=text;return n;}
function say(text,ok){var m=document.getElementById('msg');m.textContent=text||'';m.className=ok?'ok':'err';}
function api(method,url,body){
  return fetch(url,{method:method,credentials:'same-origin',
    headers:body?{'Content-Type':'application/json'}:{},
    body:body?JSON.stringify(body):undefined})
  .then(function(r){return r.text().then(function(t){
    var d=null;try{d=JSON.parse(t);}catch(e){}
    if(!r.ok||!d){throw new Error((d&&d.message)||('设备回了 HTTP '+r.status));}
    return d;
  });});
}
function money(milli){
  // Thousandths of a yuan in, ¥0.00 out. Kept as an integer on the wire so the
  // bill is not rounded twice between the price table and this line.
  if(milli===null||milli===undefined)return '不限';
  return '¥'+(milli/1000).toFixed(2);
}
function moneyMax(milli){
  // A ceiling of 0 means "no ceiling", not "no money": printing ¥0.00 next to a
  // working account would read as a spent budget that is not there.
  if(!milli)return '不限';
  return money(milli);
}
function pct(today,max){
  if(!max)return '不限';
  var p=Math.max(0,Math.min(100,Math.round(today*100/max)));
  return today+' / '+max+'（'+p+'%）';
}
function renderUsers(list){
  var body=document.getElementById('users');
  body.textContent='';
  if(!list.length){var tr=el('tr'),td=el('td',null,'还没有账号');td.colSpan=7;td.className='empty';tr.appendChild(td);body.appendChild(tr);return;}
  list.forEach(function(u){
    var tr=el('tr');
    tr.appendChild(el('td',null,u.name));
    var role=el('td');var tag=el('span','tag '+(u.role==='admin'?'admin':'user'),u.role==='admin'?'管理员':'普通');role.appendChild(tag);tr.appendChild(role);
    tr.appendChild(el('td','n',pct(u.tokens_today,u.tokens_max)));
    tr.appendChild(el('td','n hide-sm',money(u.cost_today_milli)+' / '+moneyMax(u.cost_max_milli)));
    tr.appendChild(el('td','n hide-sm',String(u.concurrent_max)));
    tr.appendChild(el('td','n hide-sm',String(u.runs)));
    var ops=el('td');
    var budget=el('button',null,'限额');
    budget.onclick=function(){
      var t=prompt('「'+u.name+'」每日 token 上限：',String(u.tokens_max));
      if(t===null)return;
      var c=prompt('每日费用上限（元，0 = 不限）：',String(u.cost_max_milli/1000));
      if(c===null)return;
      api('PUT','/api/users?name='+encodeURIComponent(u.name),{tokens:t,cost:c})
        .then(function(){say('已改：「'+u.name+'」',true);load();},function(e){say(e.message,false);});
    };
    ops.appendChild(budget);
    var pw=el('button',null,'改密码');
    pw.onclick=function(){
      var p=prompt('给「'+u.name+'」设新密码（至少 6 位）：');
      if(!p)return;
      api('POST','/api/users',{action:'pass',user:u.name,pass:p})
        .then(function(){say('已改：「'+u.name+'」的所有会话同时失效',true);load();},function(e){say(e.message,false);});
    };
    ops.appendChild(pw);
    if(u.name!==ME){
      var del=el('button','bad','删除');
      del.style.marginLeft='6px';
      del.onclick=function(){
        if(!confirm('删除账号「'+u.name+'」？它的会话会立刻失效。'))return;
        api('DELETE','/api/users?name='+encodeURIComponent(u.name))
          .then(function(){say('已删除：'+u.name,true);load();},function(e){say(e.message,false);});
      };
      ops.appendChild(del);
    }else{
      var me=el('span','dim','（当前）');
      me.style.marginLeft='6px';
      ops.appendChild(me);
    }
    tr.appendChild(ops);
    body.appendChild(tr);
  });
}
function renderAudit(list){
  var box=document.getElementById('audit');
  box.textContent='';
  if(!list.length){var li=el('li','empty','还没有记录');box.appendChild(li);return;}
  list.slice().reverse().forEach(function(a){
    var li=el('li');
    var sec=Math.floor((a.at||0)/1000);
    var t=String(Math.floor(sec/60)).padStart(2,'0')+':'+String(sec%60).padStart(2,'0');
    li.appendChild(el('span','t',t));
    li.appendChild(el('span','e',evName(a.event)));
    li.appendChild(el('span','u',a.user||''));
    li.appendChild(el('span',null,a.text||''));
    box.appendChild(li);
  });
}
function load(){
  api('GET','/api/users').then(renderUsers,function(e){say(e.message,false);});
  api('GET','/api/audit').then(renderAudit,function(e){say(e.message,false);});
}
document.getElementById('addf').addEventListener('submit',function(ev){
  ev.preventDefault();
  var name=document.getElementById('nu').value.trim();
  var pass=document.getElementById('np').value;
  var admin=document.getElementById('na').checked;
  if(!name||/\s/.test(name)||name.length>23){say('用户名 1–23 个字符，不能有空格',false);return;}
  if(pass.length<6){say('密码至少 6 位',false);return;}
  api('POST','/api/users',{user:name,pass:pass,admin:admin})
    .then(function(){
      document.getElementById('nu').value='';
      document.getElementById('np').value='';
      document.getElementById('na').checked=false;
      say('已建号：'+name,true);
      load();
    },function(e){say(e.message,false);});
});
load();
</script></body></html>)PAGE";

}  // namespace

namespace AccountsPage {

// auth_core only refuses names with spaces, slashes, colons and control
// characters, so a name MAY contain a quote or a '<'. The page writes every
// value with textContent, which covers the table, but the current user's name
// also lands inside a single-quoted JS literal — and there it would end the
// string. This is the one place that needs more than textContent.
String jsString(const String& in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); ++i) {
    const char c = in[i];
    switch (c) {
      case '\'': out += F("\\'"); break;
      case '"': out += F("\\\""); break;
      case '\\': out += F("\\\\"); break;
      case '<': out += F("\\x3c"); break;
      case '>': out += F("\\x3e"); break;
      case '\n': out += F("\\n"); break;
      case '\r': break;
      default: out += c; break;
    }
  }
  return out;
}

String html(const String& apIp, const String& me) {
  String page(kPage);
  page.replace("@@ME@@", jsString(me));
  (void)apIp;  // kept in the signature: every page shows the address it was served from
  return page;
}

}  // namespace AccountsPage
