#include "StudioPage.h"

namespace {

const char kPage[] = R"PAGE(<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>IFLYTEK TRACE · 应用工作台</title>
<link rel="icon" href="/favicon.svg">
<style>
:root{--bg:#0b1220;--card:#0d1526;--line:#1e2b45;--txt:#e8eef8;--dim:#93a6c4;--acc:#2f6bff;--ok:#37d67a;--warn:#ffb020;--mono:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--txt);font:15px/1.6 system-ui,-apple-system,"Segoe UI",Roboto,"PingFang SC","Microsoft YaHei",sans-serif}
a{color:var(--acc);text-decoration:none}a:hover{text-decoration:underline}
.wrap{max-width:1180px;margin:0 auto;padding:18px 16px 60px}
h1{font-size:20px;margin:0 0 4px}
.sub{color:var(--dim);font-size:13px;margin:0 0 16px}
.bar{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin:0 0 14px}
select,input[type=text]{background:#0a1120;border:1px solid var(--line);color:var(--txt);border-radius:8px;padding:8px 10px;font:inherit}
button{border:1px solid #24406b;background:#12203a;color:var(--txt);border-radius:8px;padding:8px 14px;font:inherit;cursor:pointer}
button:active{transform:translateY(1px)}
button:disabled{opacity:.45;cursor:default}
button.primary{border-color:#1f5b3a;background:#0d2a1b;color:#a8f0c4}
button.danger{border-color:#5b2432;background:#2a0d15;color:#ff9db1}
.grid{display:grid;grid-template-columns:minmax(220px,280px) 1fr;gap:14px;align-items:start}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px}
.card h2{font-size:15px;margin:0 0 10px;font-weight:600}
.card h2 span{color:var(--dim);font-weight:400;font-size:12px}
.files{display:flex;flex-direction:column;gap:2px}
.f{display:flex;justify-content:space-between;gap:8px;padding:6px 8px;border-radius:6px;cursor:pointer;font-family:var(--mono);font-size:13px}
.f:hover{background:#12203a}
.f.on{background:#16294a;color:#cfe0ff}
.f em{color:var(--dim);font-style:normal;font-size:11px}
textarea{width:100%;min-height:340px;background:#080e1a;border:1px solid var(--line);color:#cfe0ff;border-radius:8px;padding:10px;font:13px/1.55 var(--mono);resize:vertical}
.ver{display:flex;justify-content:space-between;gap:8px;align-items:center;padding:7px 0;border-top:1px solid var(--line);font-size:13px}
.ver:first-child{border-top:0}
.ver .id{font-family:var(--mono);color:var(--dim);font-size:12px}
.ver .lb{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.tag{font-size:11px;border:1px solid #1f5b3a;background:#0d2a1b;color:#8ef0b6;border-radius:999px;padding:1px 8px}
iframe{width:100%;height:420px;border:1px solid var(--line);border-radius:8px;background:#fff}
.msg{min-height:20px;font-size:13px;margin-top:10px}
.msg.ok{color:var(--ok)}.msg.bad{color:var(--warn)}
.foot{color:var(--dim);font-size:12px;margin-top:16px}
.hint{color:var(--dim);font-size:12px;margin-top:6px}
@media(max-width:820px){.grid{grid-template-columns:1fr}textarea{min-height:240px}iframe{height:320px}}
</style>
</head><body>
@@NAV@@
<div class="wrap">
<h1>应用工作台</h1>
<p class="sub">左边是文件，右边是正文和版本。预览框看的是<strong>草稿</strong>（正在改的这一份），发布出去的链接看的是<strong>已发布版本</strong>——两者可以不一样，这是故意的。</p>

<div class="bar">
  <select id="proj"></select>
  <button id="newProj">新建项目</button>
  <button id="delProj" class="danger">删除项目</button>
  <button id="reload">刷新</button>
  <span class="hint" id="state"></span>
</div>

<div class="grid">
  <div class="card">
    <h2>文件 <span id="fileCount"></span></h2>
    <div class="files" id="files"><div class="hint">读取中…</div></div>
    <div class="bar" style="margin:12px 0 0">
      <input type="text" id="newPath" placeholder="新文件，如 about.html" style="flex:1;min-width:0">
      <button id="newFile">新建</button>
    </div>
  </div>

  <div class="card">
    <h2>正文 <span id="openPath"></span></h2>
    <textarea id="text" spellcheck="false" placeholder="左边选一个文件；没有文件就先新建一个 index.html"></textarea>
    <div class="bar" style="margin:10px 0 0">
      <button id="save" class="primary">保存</button>
      <button id="delFile" class="danger">删除文件</button>
      <button id="preview">预览草稿</button>
      <span class="hint" id="bytes"></span>
    </div>
  </div>
</div>

<div class="card" style="margin-top:14px">
  <h2>版本与发布 <span id="pubState"></span></h2>
  <div id="versions"><div class="hint">还没有版本：先「保存为版本」，再发布。</div></div>
  <div class="bar" style="margin:10px 0 0">
    <input type="text" id="label" placeholder="这一版改了什么（可留空）" style="flex:1;min-width:0">
    <button id="snapshot">保存为版本</button>
    <button id="publish" class="primary">发布最新版本</button>
  </div>
  <div class="hint">发布之后改文件不会改变链接里的内容；要改内容就再存一版、再发布。回滚就是把旧版本重新发布。</div>
</div>

<div class="card" style="margin-top:14px">
  <h2>预览 <span id="pvState"></span></h2>
  <iframe id="pv" title="预览"></iframe>
</div>

<div class="msg" id="msg"></div>
<p class="foot">应用和门户同一个来源，所以发布页里不要放管理动作；普通账号本来就进不了这些接口。</p>
</div>

<script>
(function(){
  var $ = function(id){ return document.getElementById(id); };
  var projSel=$('proj'), filesBox=$('files'), textBox=$('text'), msg=$('msg'),
      state=$('state'), fileCount=$('fileCount'), openPath=$('openPath'),
      bytes=$('bytes'), versions=$('versions'), pubState=$('pubState'), pv=$('pv'), pvState=$('pvState');
  var current = '', openFile = '', lastProj = null;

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

  function el(tag, cls, t){
    var n = document.createElement(tag);
    if (cls) n.className = cls;
    if (t !== undefined) n.textContent = t;
    return n;
  }

  function size(n){
    if (n < 1024) return n + ' B';
    return (n / 1024).toFixed(1) + ' KB';
  }

  function when(sec){
    if (!sec) return '';
    var d = new Date(sec * 1000);
    return d.toLocaleString();
  }

  function renderVersions(p){
    versions.innerHTML = '';
    if (!p || !p.versions || !p.versions.length){
      versions.appendChild(el('div', 'hint', '还没有版本：先「保存为版本」，再发布。'));
      pubState.textContent = p && p.published ? '（已发布 ' + p.published + '）' : '（未发布）';
      return;
    }
    pubState.textContent = p.published ? '当前线上：' + p.published : '（未发布）';
    p.versions.slice().reverse().forEach(function(v){
      var row = el('div', 'ver');
      var lb = el('div', 'lb', (v.label || '（没有说明）') + '  ');
      lb.appendChild(el('span', 'id', v.id + ' · ' + when(v.created) + ' · ' + v.files + ' 文件'));
      row.appendChild(lb);
      if (v.id === p.published) row.appendChild(el('span', 'tag', '线上'));
      var pub = el('button', null, v.id === p.published ? '重新发布' : '发布这一版');
      pub.onclick = function(){ return publishVersion(v.id); };
      row.appendChild(pub);
      versions.appendChild(row);
    });
  }

  function renderProjects(list){
    projSel.innerHTML = '';
    list.forEach(function(p){
      var o = document.createElement('option');
      o.value = p.name;
      o.textContent = (p.title || p.name) + ' (' + p.name + ')';
      projSel.appendChild(o);
    });
    if (!list.length){
      var o = document.createElement('option');
      o.value = '';
      o.textContent = '（还没有项目）';
      projSel.appendChild(o);
    }
    if (current && list.some(function(p){ return p.name === current; })){
      projSel.value = current;
    } else {
      current = list.length ? list[0].name : '';
      projSel.value = current;
    }
    lastProj = null;
    list.forEach(function(p){ if (p.name === current) lastProj = p; });
    renderVersions(lastProj);
    return current;
  }

  function loadProjects(){
    return api('GET', '/api/workspace').then(function(d){
      var list = d.projects || [];
      current = renderProjects(list);
      state.textContent = d.persistent ? '' : '（没有文件系统：重启就没了）';
      return loadFiles();
    }).catch(function(e){ say(e.message, false); });
  }

  function loadFiles(){
    if (!current){
      filesBox.innerHTML = '';
      filesBox.appendChild(el('div', 'hint', '先新建一个项目。'));
      textBox.value = '';
      openFile = '';
      openPath.textContent = '';
      bytes.textContent = '';
      pvState.textContent = '';
      return Promise.resolve();
    }
    return api('GET', '/api/workspace/files?name=' + encodeURIComponent(current)).then(function(d){
      filesBox.innerHTML = '';
      var files = d.files || [];
      fileCount.textContent = files.length ? files.length + ' 个' : '（空）';
      if (!files.length){
        filesBox.appendChild(el('div', 'hint', '还没有文件。'));
      }
      files.forEach(function(f){
        var row = el('div', 'f' + (f.path === openFile ? ' on' : ''));
        row.appendChild(el('span', null, f.path));
        row.appendChild(el('em', null, size(f.bytes)));
        row.onclick = function(){ return open(f.path); };
        filesBox.appendChild(row);
      });
      if (!openFile && files.length) return open(files[0].path);
      return null;
    }).catch(function(e){ say(e.message, false); });
  }

  function open(path){
    if (!current) return Promise.resolve();
    return api('GET', '/api/workspace/file?name=' + encodeURIComponent(current) +
               '&path=' + encodeURIComponent(path)).then(function(d){
      openFile = d.path;
      textBox.value = d.text || '';
      openPath.textContent = d.path + ' · ' + d.type;
      bytes.textContent = size(d.bytes || 0);
      Array.prototype.forEach.call(filesBox.children, function(n){
        if (n.classList && n.classList.contains('f')){
          var hit = n.firstChild && n.firstChild.textContent === d.path;
          n.classList.toggle('on', !!hit);
        }
      });
      return null;
    }).catch(function(e){ say(e.message, false); });
  }

  function save(){
    if (!current || !openFile) { say('先选一个文件', false); return Promise.resolve(); }
    return api('PUT', '/api/workspace/file',
               {project: current, path: openFile, text: textBox.value}).then(function(d){
      say(d.changed ? '已保存 ' + openFile : '内容没变，什么都没写', true);
      return loadFiles();
    }).catch(function(e){ say(e.message, false); });
  }

  function snapshot(){
    if (!current) { say('先新建一个项目', false); return Promise.resolve(); }
    return api('POST', '/api/workspace/snapshot',
               {name: current, label: $('label').value}).then(function(d){
      $('label').value = '';
      say('存了一个版本 ' + d.id, true);
      return loadProjects();
    }).catch(function(e){ say(e.message, false); });
  }

  function publishVersion(id){
    return api('POST', '/api/workspace/publish', {name: current, version: id}).then(function(){
      say('已发布 ' + id + '，链接 ' + location.origin + '/a/' + current + '/', true);
      return loadProjects().then(refreshPreview);
    }).catch(function(e){ say(e.message, false); });
  }

  function publishLatest(){
    var p = lastProj;
    if (!p || !p.versions || !p.versions.length){
      say('还没有版本：先「保存为版本」', false);
      return Promise.resolve();
    }
    return publishVersion(p.versions[p.versions.length - 1].id);
  }

  function refreshPreview(){
    if (!current){ pv.removeAttribute('src'); pvState.textContent = ''; return; }
    // ?draft=1 让板子发当前文件而不是已发布版本：正在改的东西要能立刻看到。
    pv.src = '/a/' + current + '/?draft=1&t=' + Date.now();
    pvState.textContent = '草稿 ' + current;
  }

  function createProject(){
    var name = prompt('项目名（小写字母、数字、横线，会成为 /a/<名字>/）');
    if (!name) return Promise.resolve();
    var title = prompt('标题（页面上显示的名字）', name) || name;
    if (!confirm('新建项目 ' + name + '？')) return Promise.resolve();
    return api('POST', '/api/workspace', {name: name, title: title}).then(function(){
      current = name;
      say('建好了，先写 index.html 再发布', true);
      return loadProjects();
    }).catch(function(e){ say(e.message, false); });
  }

  function removeProject(){
    if (!current) return Promise.resolve();
    if (!confirm('删除项目 ' + current + '？文件和版本一起删，不能撤销。')) return Promise.resolve();
    return api('DELETE', '/api/workspace?name=' + encodeURIComponent(current)).then(function(){
      say('已删除 ' + current, true);
      current = '';
      openFile = '';
      textBox.value = '';
      return loadProjects();
    }).catch(function(e){ say(e.message, false); });
  }

  function createFile(){
    var path = $('newPath').value.trim();
    if (!path){ say('先写个文件名', false); return Promise.resolve(); }
    if (!current){ say('先新建一个项目', false); return Promise.resolve(); }
    openFile = path;
    textBox.value = '';
    $('newPath').value = '';
    return save().then(function(){ return open(path); });
  }

  function removeFile(){
    if (!current || !openFile) return Promise.resolve();
    if (!confirm('删除文件 ' + openFile + '？')) return Promise.resolve();
    return api('DELETE', '/api/workspace/file?name=' + encodeURIComponent(current) +
               '&path=' + encodeURIComponent(openFile)).then(function(){
      say('已删除 ' + openFile, true);
      openFile = '';
      textBox.value = '';
      openPath.textContent = '';
      return loadFiles();
    }).catch(function(e){ say(e.message, false); });
  }

  projSel.onchange = function(){ current = projSel.value; openFile = ''; textBox.value = '';
    openPath.textContent = ''; loadFiles(); refreshPreview(); };
  $('newProj').onclick = createProject;
  $('delProj').onclick = removeProject;
  $('reload').onclick = function(){ return loadProjects(); };
  $('save').onclick = save;
  $('delFile').onclick = removeFile;
  $('newFile').onclick = createFile;
  $('preview').onclick = function(){ refreshPreview(); return Promise.resolve(); };
  $('snapshot').onclick = snapshot;
  $('publish').onclick = publishLatest;

  loadProjects().then(refreshPreview);
})();
</script>
</body></html>)PAGE";

}  // namespace

namespace StudioPage {

String html(const String& apIp) {
  (void)apIp;  // every page is served from the same address
  String page(kPage);
  String nav;
  nav += F("<div class=\"wrap\" style=\"padding-bottom:0\"><a href=\"/\">&larr; 看板</a>");
  nav += F(" &middot; <a href=\"/agent\">Agent</a>");
  nav += F(" &middot; <a href=\"/accounts\">账号</a>");
  nav += F(" &middot; <a href=\"/api/logout\">退出</a></div>");
  page.replace("@@NAV@@", nav);
  return page;
}

}  // namespace StudioPage
