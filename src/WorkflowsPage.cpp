#include "WorkflowsPage.h"

namespace {

const char kPage[] = R"PAGE(<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>IFLYTEK TRACE · 工作流</title>
<link rel="icon" href="/favicon.svg">
<style>
:root{--bg:#0b1220;--card:#0d1526;--line:#1e2b45;--txt:#e8eef8;--dim:#93a6c4;--acc:#2f6bff;--ok:#37d67a;--warn:#ffb020}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--txt);font:15px/1.6 system-ui,-apple-system,"Segoe UI",Roboto,"Helvetica Neue",Arial,"PingFang SC","Microsoft YaHei",sans-serif}
a{color:var(--acc);text-decoration:none}
a:hover{text-decoration:underline}
.wrap{max-width:920px;margin:0 auto;padding:18px 16px 60px}
h1{font-size:20px;margin:0 0 4px}
.sub{color:var(--dim);font-size:13px;margin:0 0 18px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px;margin:0 0 14px}
.card h2{font-size:15px;margin:0 0 10px;font-weight:600}
.wf{padding:12px 0;border-top:1px solid var(--line)}
.wf:first-of-type{border-top:0}
.wf .head{display:flex;gap:10px;align-items:baseline;flex-wrap:wrap}
.wf .name{font-weight:600}
.wf .tag{font-size:12px;padding:1px 8px;border-radius:999px;border:1px solid var(--line);color:var(--dim)}
.wf .tag.on{border-color:#1f5b3a;background:#0d2a1b;color:#8ef0b6}
.wf .tag.off{border-color:#4a3520;background:#2a1e10;color:#ffcf8a}
.wf .meta{color:var(--dim);font-size:12px;margin-top:4px;font-family:ui-monospace,SFMono-Regular,Menlo,monospace}
.wf .acts{display:flex;gap:8px;margin-top:8px;flex-wrap:wrap}
.wf.off .name{opacity:.6}
.run{font-size:12px;color:var(--dim);font-family:ui-monospace,SFMono-Regular,Menlo,monospace;margin-top:3px}
.run.bad{color:#ffcf8a}
label{display:block;font-size:13px;color:var(--dim);margin:10px 0 4px}
input,select,textarea{width:100%;background:#0a1120;border:1px solid var(--line);color:var(--txt);border-radius:8px;padding:9px 11px;font:inherit}
textarea{min-height:76px;resize:vertical}
.row{display:flex;gap:10px;flex-wrap:wrap}
.row>div{flex:1;min-width:130px}
button{border:1px solid #24406b;background:#12203a;color:var(--txt);border-radius:8px;padding:7px 14px;font:inherit;font-size:13px;cursor:pointer}
button:active{transform:translateY(1px)}
button:disabled{opacity:.5;cursor:default}
button.go{border-color:#2f6bff;background:#16305c}
button.danger{border-color:#5a2530;background:#2a1218;color:#ffb3c0}
.msg{min-height:20px;font-size:13px;margin-top:10px}
.msg.ok{color:var(--ok)}
.msg.bad{color:var(--warn)}
.foot{color:var(--dim);font-size:12px;margin-top:18px}
.empty{color:var(--dim);font-size:13px}
</style>
</head><body>
@@NAV@@
<div class="wrap">
<h1>工作流</h1>
<p class="sub">到点自己跑一句话，结果写成页面。三种触发：手动、每隔 N 分钟、每天某个时刻。跑一次就是一个真实的模型回合，会花 token。</p>

<div class="card">
  <h2>已安排</h2>
  <div id="list"><div class="empty">读取中…</div></div>
</div>

<div class="card">
  <h2>新建</h2>
  <div class="row">
    <div><label>名字（小写字母、数字、-）</label><input id="name" placeholder="daily-mem"></div>
    <div><label>标题</label><input id="title" placeholder="每日内存小结"></div>
  </div>
  <div class="row">
    <div><label>触发</label>
      <select id="trigger">
        <option value="manual">手动</option>
        <option value="every">每隔 N 分钟</option>
        <option value="daily" selected>每天</option>
      </select>
    </div>
    <div id="everyBox" hidden><label>每隔几分钟（5-1440）</label><input id="every" type="number" min="5" max="1440" value="60"></div>
    <div id="atBox"><label>每天几点</label><input id="at" type="time" value="08:00"></div>
  </div>
  <label>要问模型的话</label>
  <textarea id="prompt" placeholder="用一句话报告这块板子现在的可用堆和运行时间。"></textarea>
  <div style="margin-top:12px"><button class="go" id="create">创建</button></div>
  <div class="msg" id="msg"></div>
</div>

<p class="foot" id="foot"></p>
</div>
<script>
(function(){
  var list=document.getElementById('list'), msg=document.getElementById('msg'),
      foot=document.getElementById('foot'), nameEl=document.getElementById('name'),
      titleEl=document.getElementById('title'), trigEl=document.getElementById('trigger'),
      everyEl=document.getElementById('every'), atEl=document.getElementById('at'),
      promptEl=document.getElementById('prompt'), createBtn=document.getElementById('create'),
      everyBox=document.getElementById('everyBox'), atBox=document.getElementById('atBox');

  function say(text, ok){
    msg.textContent = text || '';
    msg.className = 'msg' + (text ? (ok ? ' ok' : ' bad') : '');
  }

  function api(method, url, body){
    var opt = {method:method, credentials:'same-origin'};
    if (body !== undefined){
      opt.headers = {'Content-Type':'application/json'};
      opt.body = JSON.stringify(body);
    }
    return fetch(url, opt).then(function(r){
      return r.text().then(function(t){
        var d = null;
        try { d = JSON.parse(t); } catch (e) { d = null; }
        if (!r.ok) throw new Error((d && d.message) || ('设备回了 HTTP ' + r.status));
        if (d === null) throw new Error('设备回的不是 JSON');
        return d;
      });
    });
  }

  function el(tag, cls, text){
    var n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text !== undefined) n.textContent = text;
    return n;
  }

  function when(sec){
    if (!sec) return '没有跑过';
    var d = new Date(sec*1000);
    var p = function(n){ return n < 10 ? '0'+n : ''+n; };
    return (d.getMonth()+1) + '-' + p(d.getDate()) + ' ' + p(d.getHours()) + ':' + p(d.getMinutes());
  }

  function trigText(w){
    if (w.trigger === 'every') return '每隔 ' + w.every + ' 分钟';
    if (w.trigger === 'daily') {
      var m = w.at || 0, h = Math.floor(m/60), mm = m % 60;
      return '每天 ' + (h<10?'0'+h:h) + ':' + (mm<10?'0'+mm:mm);
    }
    return '手动';
  }

  function rowEl(w){
    var wrap = el('div', 'wf' + (w.enabled ? '' : ' off'));
    var head = el('div', 'head');
    head.appendChild(el('span', 'name', w.title && w.title.length ? w.title : w.name));
    head.appendChild(el('span', 'tag', trigText(w)));
    var st = el('span', 'tag ' + (w.enabled ? 'on' : 'off'), w.enabled ? '启用中' : '已停用');
    head.appendChild(st);
    wrap.appendChild(head);
    wrap.appendChild(el('div', 'meta',
      w.name + ' · 下次 ' + (w.enabled ? (w.nextText || '—') : '不会自动跑') +
      ' · 提示词 ' + (w.promptBytes || 0) + ' B'));
    var runs = (w.runs || []).slice(-3);
    if (!runs.length) {
      wrap.appendChild(el('div', 'run', '还没有跑过'));
    } else {
      for (var i = 0; i < runs.length; i++) {
        var r = runs[i];
        wrap.appendChild(el('div', 'run' + (r.ok ? '' : ' bad'),
          when(r.at) + ' · ' + (r.ok ? (r.bytes + ' B') : ('失败：' + (r.why || '没有原因')))));
      }
    }
    var acts = el('div', 'acts');
    var runBtn = el('button', 'go', '立即运行');
    runBtn.addEventListener('click', function(){
      runBtn.disabled = true;
      return api('POST', '/api/workflows/run', {name:w.name})
        .then(function(){ say('已经排队，十几秒后看结果页', true); return later(); })
        .catch(function(e){ say(e.message, false); })
        .then(function(){ runBtn.disabled = false; });
    });
    acts.appendChild(runBtn);
    var sw = el('button', '', w.enabled ? '停用' : '启用');
    sw.addEventListener('click', function(){
      sw.disabled = true;
      return api('PATCH', '/api/workflows', {name:w.name, enabled:!w.enabled})
        .then(function(d){ say(w.name + (d.enabled ? ' 已启用' : ' 已停用'), true); load(); })
        .catch(function(e){ say(e.message, false); sw.disabled = false; });
    });
    acts.appendChild(sw);
    var link = el('a', '', '看结果');
    link.href = '/p/' + (w.page || ('wf-' + w.name));
    link.target = '_blank';
    acts.appendChild(link);
    var delBtn = el('button', 'danger', '删除');
    delBtn.addEventListener('click', function(){
      if (!window.confirm('删除 ' + w.name + '？它的页面还在，但这个安排没了。')) return;
      delBtn.disabled = true;
      return api('DELETE', '/api/workflows?name=' + encodeURIComponent(w.name))
        .then(function(){ say(w.name + ' 已删除', true); load(); })
        .catch(function(e){ say(e.message, false); delBtn.disabled = false; });
    });
    acts.appendChild(delBtn);
    wrap.appendChild(acts);
    return wrap;
  }

  function later(){
    return new Promise(function(res){ setTimeout(function(){ load(); res(); }, 3000); });
  }

  function render(d){
    list.textContent = '';
    var items = d.items || [];
    if (!items.length) {
      list.appendChild(el('div', 'empty', '还没有安排。下面新建一个。'));
    }
    for (var i = 0; i < items.length; i++) list.appendChild(rowEl(items[i]));
    foot.textContent = (d.persistent ? '安排存在 flash 里，重启还在' : '没有文件系统：安排只在这次开机有效') +
      ' · 最多 ' + (d.max || 8) + ' 条';
  }

  function load(){
    return api('GET', '/api/workflows')
      .then(render)
      .catch(function(e){ say(e.message, false); });
  }

  function create(){
    var trig = trigEl.value;
    var body = {name:nameEl.value.trim(), title:titleEl.value.trim(), trigger:trig,
                prompt:promptEl.value};
    if (trig === 'every') body.every = parseInt(everyEl.value, 10) || 0;
    if (trig === 'daily') {
      var parts = (atEl.value || '08:00').split(':');
      body.at = (parseInt(parts[0], 10) || 0) * 60 + (parseInt(parts[1], 10) || 0);
    }
    createBtn.disabled = true;
    return api('POST', '/api/workflows', body)
      .then(function(d){
        say('已创建 ' + d.name + '，结果写在 /p/' + d.page, true);
        nameEl.value = ''; titleEl.value = ''; promptEl.value = '';
        load();
      })
      .catch(function(e){ say(e.message, false); })
      .then(function(){ createBtn.disabled = false; });
  }

  function syncTrigger(){
    var t = trigEl.value;
    everyBox.hidden = (t !== 'every');
    atBox.hidden = (t !== 'daily');
  }

  trigEl.addEventListener('change', syncTrigger);
  createBtn.addEventListener('click', create);
  syncTrigger();
  load();
})();
</script>
</body></html>)PAGE";

}  // namespace

namespace WorkflowsPage {

String html(const String& apIp) {
  (void)apIp;  // every page is served from the same address
  String page(kPage);
  String nav;
  nav += F("<div class=\"wrap\" style=\"padding-bottom:0\"><a href=\"/\">&larr; 看板</a>");
  nav += F(" &middot; <a href=\"/studio\">工作台</a>");
  nav += F(" &middot; <a href=\"/skills\">技能</a>");
  nav += F(" &middot; <a href=\"/accounts\">账号</a>");
  nav += F(" &middot; <a href=\"/api/logout\">退出</a></div>");
  page.replace("@@NAV@@", nav);
  return page;
}

}  // namespace WorkflowsPage
