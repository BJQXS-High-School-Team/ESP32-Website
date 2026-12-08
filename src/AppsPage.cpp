#include "AppsPage.h"

namespace {

const char kPage[] = R"PAGE(<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>IFLYTEK TRACE · 应用管理</title>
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
.app{padding:12px 0;border-top:1px solid var(--line)}
.app:first-of-type{border-top:0}
.app .head{display:flex;gap:10px;align-items:baseline;flex-wrap:wrap}
.app .name{font-weight:600}
.app .tag{font-size:12px;padding:1px 8px;border-radius:999px;border:1px solid var(--line);color:var(--dim)}
.app .tag.on{border-color:#1f5b3a;background:#0d2a1b;color:#8ef0b6}
.app .tag.warn{border-color:#4a3520;background:#2a1e10;color:#ffcf8a}
.meta{color:var(--dim);font-size:12px;margin-top:4px;font-family:ui-monospace,SFMono-Regular,Menlo,monospace}
.bar{height:6px;border-radius:999px;background:#0a1120;border:1px solid var(--line);margin-top:8px;overflow:hidden}
.bar>i{display:block;height:100%;background:var(--acc)}
.bar.over>i{background:#ff7a7a}
.acts{display:flex;gap:8px;margin-top:10px;flex-wrap:wrap}
button{border:1px solid #24406b;background:#12203a;color:var(--txt);border-radius:8px;padding:7px 14px;font:inherit;font-size:13px;cursor:pointer}
button:active{transform:translateY(1px)}
button:disabled{opacity:.5;cursor:default}
button.drop{border-color:#5a2b2b;color:#ffb4b4}
.err{padding:10px 0;border-top:1px solid var(--line);font-size:13px}
.err:first-child{border-top:0}
.err .when{color:var(--dim);font-family:ui-monospace,SFMono-Regular,Menlo,monospace;font-size:12px}
.err .kind{font-size:12px;padding:1px 8px;border-radius:999px;border:1px solid var(--line);color:var(--dim);margin:0 6px}
.err .kind.quota,.err .kind.auth{border-color:#4a3520;background:#2a1e10;color:#ffcf8a}
.msg{min-height:20px;font-size:13px;margin-top:10px}
.msg.ok{color:var(--ok)}
.msg.bad{color:var(--warn)}
.empty{color:var(--dim);font-size:13px}
.foot{color:var(--dim);font-size:12px;margin-top:18px}
</style>
</head><body>
@@NAV@@
<div class="wrap">
<h1>应用管理</h1>
<p class="sub">每个应用占了多少、上线了哪一版、存了多少数据、最近错在哪。统计是每次打开这页重新数的，不是累加出来的。</p>

<div class="card">
  <h2>应用</h2>
  <div id="list"><div class="empty">读取中…</div></div>
  <div class="msg" id="msg"></div>
</div>

<div class="card">
  <h2 id="errTitle">错误记录</h2>
  <div id="errors"><div class="empty">点上面某个应用的“看错误”。错误只在这次开机内记录：每次重绘都出错的应用不该把 flash 填满自己的噪音。</div></div>
</div>

<p class="foot" id="foot"></p>
</div>
<script>
(function(){
  var list=document.getElementById('list'), msg=document.getElementById('msg'),
      errors=document.getElementById('errors'), errTitle=document.getElementById('errTitle'),
      foot=document.getElementById('foot');

  function el(tag, cls, text){
    var n = document.createElement(tag);
    if (cls) n.className = cls;
    if (text !== undefined && text !== null) n.textContent = String(text);
    return n;
  }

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

  function size(n){
    n = Number(n) || 0;
    if (n < 1024) return n + ' B';
    if (n < 1024 * 1024) return (n / 1024).toFixed(1) + ' KB';
    return (n / 1024 / 1024).toFixed(1) + ' MB';
  }

  function when(sec){
    if (!sec) return '—';
    var d = new Date(Number(sec) * 1000);
    var p = function(x){ return x < 10 ? '0' + x : String(x); };
    return (d.getMonth() + 1) + '-' + p(d.getDate()) + ' ' + p(d.getHours()) + ':' + p(d.getMinutes());
  }

  function loadErrors(name){
    errTitle.textContent = '错误记录 · ' + name;
    errors.textContent = '';
    errors.appendChild(el('div', 'empty', '读取中…'));
    return api('GET', '/api/apps/errors?app=' + encodeURIComponent(name))
      .then(function(d){
        errors.textContent = '';
        var items = d.errors || [];
        if (!items.length){
          errors.appendChild(el('div', 'empty', '这个应用还没有记录到错误。'));
          return;
        }
        for (var i = 0; i < items.length; i++){
          var e = items[i];
          var row = el('div', 'err');
          row.appendChild(el('span', 'when', when(e.at)));
          row.appendChild(el('span', 'kind ' + (e.kind || ''), e.say || e.kind || '错误'));
          row.appendChild(el('div', '', e.text || ''));
          errors.appendChild(row);
        }
      })
      .catch(function(e){
        errors.textContent = '';
        errors.appendChild(el('div', 'empty', e.message));
      });
  }

  function appRow(a){
    var wrap = el('div', 'app');
    var head = el('div', 'head');
    var name = el('a', 'name', a.name);
    name.href = a.url || ('/a/' + a.name + '/');
    name.target = '_blank';
    head.appendChild(name);
    if (a.published) head.appendChild(el('span', 'tag on', '线上 ' + a.published));
    else head.appendChild(el('span', 'tag', '没发布'));
    if (a.errors) head.appendChild(el('span', 'tag warn', a.errors + ' 条错误'));
    if (a.overBudget) head.appendChild(el('span', 'tag warn', '超出配额'));
    wrap.appendChild(head);

    wrap.appendChild(el('div', 'meta',
      a.files + ' 个文件 · ' + size(a.bytes) + ' · ' + a.versions + ' 个版本 · 数据 ' +
      a.dataKeys + ' 键 / ' + size(a.dataBytes) + ' · 更新于 ' + when(a.updated)));

    var maxBytes = 96 * 1024;
    var pct = Math.max(3, Math.min(100, Math.round((Number(a.bytes) || 0) * 100 / maxBytes)));
    var bar = el('div', 'bar' + (a.overBudget ? ' over' : ''));
    var fill = el('i');
    fill.style.width = pct + '%';
    bar.appendChild(fill);
    wrap.appendChild(bar);

    if (a.lastError){
      wrap.appendChild(el('div', 'meta', '最近一次：' + (a.lastError.say || a.lastError.kind) + ' · ' + a.lastError.text));
    }

    var acts = el('div', 'acts');
    var errBtn = el('button', '', '看错误');
    errBtn.addEventListener('click', function(){
      errBtn.disabled = true;
      return loadErrors(a.name).then(function(){ errBtn.disabled = false; });
    });
    acts.appendChild(errBtn);
    var studio = el('a', '', '去工作台改');
    studio.href = '/studio';
    acts.appendChild(studio);
    // A record with no files behind it is a leftover: the project is gone, but
    // the entry stays (on purpose - it is the only trace of what went wrong)
    // and it still occupies one of the APMGR_MAX_APPS slots. Offer the way out
    // right here, because otherwise the only way is a curl.
    if (!a.files && a.errors){
      var drop = el('button', 'drop', '删掉这条记录');
      drop.addEventListener('click', function(){
        if (!window.confirm('删掉「' + a.name + '」的错误记录？工作区里已经没有这个项目了。')) return;
        drop.disabled = true;
        api('DELETE', '/api/apps?name=' + encodeURIComponent(a.name))
          .then(function(d){ say('已删掉 ' + (d.dropped || 0) + ' 条记录', true); return load(); })
          .catch(function(e){ drop.disabled = false; say(e.message, false); });
      });
      acts.appendChild(drop);
    }
    wrap.appendChild(acts);
    return wrap;
  }

  function render(d){
    list.textContent = '';
    var apps = d.apps || [];
    if (!apps.length){
      list.appendChild(el('div', 'empty', '工作区里还没有应用。到工作台新建一个，或者让 Agent 用 workspace_create 建一个。'));
    }
    for (var i = 0; i < apps.length; i++) list.appendChild(appRow(apps[i]));
    foot.textContent = '每个应用最多 ' + (d.maxFiles || 24) + ' 个文件 / ' + size(d.maxBytes || 0) +
      '；数据每个应用 32 KB。配额是提醒，不是保险箱：超了会在这里标出来。';
  }

  function load(){
    return api('GET', '/api/apps')
      .then(render)
      .catch(function(e){ say(e.message, false); });
  }

  load();
})();
</script>
</body></html>)PAGE";

}  // namespace

namespace AppsPage {

String html(const String& apIp) {
  (void)apIp;  // every page is served from the same address
  String page(kPage);
  String nav;
  nav += F("<div class=\"wrap\" style=\"padding-bottom:0\"><a href=\"/\">&larr; 看板</a>");
  nav += F(" &middot; <a href=\"/studio\">工作台</a>");
  nav += F(" &middot; <a href=\"/workflows\">工作流</a>");
  nav += F(" &middot; <a href=\"/skills\">技能</a>");
  nav += F(" &middot; <a href=\"/accounts\">账号</a>");
  nav += F(" &middot; <a href=\"/api/logout\">退出</a></div>");
  page.replace("@@NAV@@", nav);
  return page;
}

}  // namespace AppsPage
