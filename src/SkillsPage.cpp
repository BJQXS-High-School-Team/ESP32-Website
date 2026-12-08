#include "SkillsPage.h"

namespace {

const char kPage[] = R"PAGE(<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>IFLYTEK TRACE · 技能</title>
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
.skill{display:flex;gap:12px;align-items:flex-start;padding:10px 0;border-top:1px solid var(--line)}
.skill:first-of-type{border-top:0}
.skill .body{flex:1;min-width:0}
.skill .name{font-weight:600}
.skill .id{color:var(--dim);font-size:12px;font-family:ui-monospace,SFMono-Regular,Menlo,monospace}
.skill .sum{color:var(--dim);font-size:13px;margin-top:2px}
.skill .meta{color:var(--dim);font-size:12px;margin-top:4px;font-family:ui-monospace,SFMono-Regular,Menlo,monospace}
.skill.off .name,.skill.off .sum{opacity:.45}
.sw{border:1px solid var(--line);background:#0a1120;color:var(--txt);border-radius:999px;padding:5px 14px;font-size:13px;cursor:pointer;white-space:nowrap}
.sw.on{border-color:#1f5b3a;background:#0d2a1b;color:#8ef0b6}
.sw:active{transform:translateY(1px)}
input[type=text]{width:100%;background:#0a1120;border:1px solid var(--line);color:var(--txt);border-radius:8px;padding:9px 11px;font:inherit}
button.go{border:1px solid #24406b;background:#12203a;color:var(--txt);border-radius:8px;padding:9px 16px;font:inherit;cursor:pointer}
button.go:active{transform:translateY(1px)}
pre{margin:12px 0 0;padding:12px;background:#080e1a;border:1px solid var(--line);border-radius:8px;white-space:pre-wrap;word-break:break-word;font:13px/1.55 ui-monospace,SFMono-Regular,Menlo,monospace;color:#cfe0ff}
.msg{min-height:20px;font-size:13px;margin-top:10px}
.msg.ok{color:var(--ok)}
.msg.bad{color:var(--warn)}
.foot{color:var(--dim);font-size:12px;margin-top:18px}
</style>
</head><body>
@@NAV@@
<div class="wrap">
<h1>技能</h1>
<p class="sub">技能是提示词，不是脚本：板上没有解释器，所以「改技能」改的是注进系统提示的那几段话。开与关、正文都能在下面改——正文存进 LittleFS，下一条消息就按新的走，不用重新烧写；点「恢复内置」就回到固件里那一份。预览框显示的是「这个问题会让哪几条进入系统提示」——判别只看关键词，同一分高者优先。</p>

<div class="card">
  <h2>目录</h2>
  <div id="list"><div class="sub">读取中…</div></div>
</div>

<div class="card">
  <h2>正文</h2>
  <select id="skid" style="width:100%;background:#0a1120;border:1px solid var(--line);color:var(--txt);border-radius:8px;padding:9px 11px;font:inherit"></select>
  <div style="margin-top:10px"><textarea id="sktext" spellcheck="false" style="width:100%;min-height:210px;background:#080e1a;border:1px solid var(--line);color:#cfe0ff;border-radius:8px;padding:11px;font:13px/1.55 ui-monospace,SFMono-Regular,Menlo,monospace;resize:vertical"></textarea></div>
  <div style="display:flex;gap:10px;align-items:center;margin-top:10px;flex-wrap:wrap">
    <button class="go" id="skSave">保存</button>
    <button class="go" id="skReset">恢复内置</button>
    <span class="sub" id="skcount" style="margin:0"></span>
  </div>
</div>

<div class="card">
  <h2>预览：这个问题会注入什么</h2>
  <input type="text" id="q" placeholder="例如：用 html 做一个页面并发到板上">
  <div style="margin-top:10px"><button class="go" id="preview">看注入块</button></div>
  <pre id="out" hidden></pre>
  <div class="msg" id="msg"></div>
</div>

<p class="foot" id="foot"></p>
</div>
<script>
(function(){
  var list=document.getElementById('list'), msg=document.getElementById('msg'),
      out=document.getElementById('out'), foot=document.getElementById('foot'),
      q=document.getElementById('q'), btn=document.getElementById('preview'),
      skid=document.getElementById('skid'), sktext=document.getElementById('sktext'),
      skcount=document.getElementById('skcount'), skSave=document.getElementById('skSave'),
      skReset=document.getElementById('skReset');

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

  function row(s){
    var wrap = el('div', 'skill' + (s.enabled ? '' : ' off'));
    var body = el('div', 'body');
    body.appendChild(el('div', 'name', s.name));
    body.appendChild(el('div', 'id', s.id));
    body.appendChild(el('div', 'sum', s.summary));
    body.appendChild(el('div', 'meta', (s.bytes||0) + ' B 正文' + (s.edited ? '（改过）' : '') + ' · 工具：' + (s.tools || '无')));
    var sw = el('button', 'sw' + (s.enabled ? ' on' : ''), s.enabled ? '已启用' : '已停用');
    sw.setAttribute('data-id', s.id);
    sw.addEventListener('click', function(){
      sw.disabled = true;
      return api('PUT', '/api/skills', {id:s.id, enabled:!s.enabled})
        .then(function(d){ say(s.name + (d.enabled ? ' 已启用' : ' 已停用'), true); load(); })
        .catch(function(e){ say(e.message, false); sw.disabled = false; });
    });
    wrap.appendChild(body);
    wrap.appendChild(sw);
    return wrap;
  }

  function load(){
    return api('GET', '/api/skills').then(function(d){
      list.innerHTML = '';
      (d.skills || []).forEach(function(s){ list.appendChild(row(s)); });
      var keep = skid.value;
      skid.innerHTML = '';
      (d.skills || []).forEach(function(s){
        var o = document.createElement('option');
        o.value = s.id;
        o.textContent = s.name + ' · ' + s.id + (s.edited ? ' ·改过' : '');
        skid.appendChild(o);
      });
      if (keep) skid.value = keep;
      foot.textContent = d.persistent
        ? '开关和改过的正文都存在 LittleFS 上，断电后仍然有效。点「恢复内置」把正文退回固件里的那一份。'
        : '这台设备没有文件系统，开关和正文的改动只在本次开机有效。';
      return loadBody();
    }).catch(function(e){ say(e.message, false); });
  }

  function bodyNote(d){
    skcount.textContent = (d.bytes||0) + ' / ' + (d.max||0) + ' 字节' + (d.edited ? ' · 改过的' : ' · 固件里的');
  }

  function loadBody(){
    var id = skid.value;
    if (!id) return Promise.resolve();
    sktext.disabled = true;
    return api('GET', '/api/skills/body?id=' + encodeURIComponent(id)).then(function(d){
      sktext.value = d.body || '';
      bodyNote(d);
      sktext.disabled = false;
    }).catch(function(e){ say(e.message, false); sktext.disabled = false; });
  }

  function saveBody(){
    var id = skid.value;
    if (!id) return Promise.resolve();
    skSave.disabled = true;
    return api('POST', '/api/skills/body', {id:id, text:sktext.value}).then(function(d){
      bodyNote(d);
      say('已保存：' + d.name + ' 的正文 ' + d.bytes + ' 字节，下一条消息就按新的走', true);
      return load();
    }).catch(function(e){ say(e.message, false); }).then(function(){ skSave.disabled = false; });
  }

  function resetBody(){
    var id = skid.value;
    if (!id) return Promise.resolve();
    if (!window.confirm('把这份正文恢复成固件里的内置版本？改过的内容会被删掉。')) return Promise.resolve();
    skReset.disabled = true;
    return api('POST', '/api/skills/body', {id:id, reset:true}).then(function(d){
      sktext.value = d.body || '';
      bodyNote(d);
      say('已恢复内置正文', true);
      return load();
    }).catch(function(e){ say(e.message, false); }).then(function(){ skReset.disabled = false; });
  }

  function preview(){
    var text = (q.value || '').trim();
    if (!text){ say('先写一句问题', false); return; }
    btn.disabled = true;
    return api('GET', '/api/skills?q=' + encodeURIComponent(text)).then(function(d){
      out.hidden = false;
      out.textContent = d.matched ? d.block : '这条问题没有匹配到任何技能，系统提示不会被改动。';
      say(d.matched ? '会注入上面这些条目' : '没有匹配', true);
    }).catch(function(e){ say(e.message, false); }).then(function(){ btn.disabled = false; });
  }

  btn.addEventListener('click', preview);
  q.addEventListener('keydown', function(e){ if (e.key === 'Enter') preview(); });
  skid.addEventListener('change', loadBody);
  skSave.addEventListener('click', saveBody);
  skReset.addEventListener('click', resetBody);
  load();
})();
</script>
</body></html>)PAGE";

}  // namespace

namespace SkillsPage {

String html(const String& apIp) {
  (void)apIp;  // kept in the signature: every page is served from the same address
  String page(kPage);
  // A local breadcrumb instead of PortalPages::navHtml(): that helper is
  // file-local to PortalPages.cpp and marks one of the top-level tabs as
  // current, and /skills is reached from the admin links in it, not a tab.
  String nav;
  nav += F("<div class=\"wrap\" style=\"padding-bottom:0\"><a href=\"/\">&larr; 看板</a>");
  nav += F(" &middot; <a href=\"/accounts\">账号</a>");
  nav += F(" &middot; <a href=\"/api/logout\">退出</a></div>");
  page.replace("@@NAV@@", nav);
  return page;
}

}  // namespace SkillsPage
