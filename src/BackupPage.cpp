#include "BackupPage.h"

namespace {

const char kPage[] = R"PAGE(<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>IFLYTEK TRACE · 备份</title>
<link rel="icon" href="/favicon.svg">
<style>
:root{--bg:#0b1220;--card:#0d1526;--line:#1e2b45;--txt:#e8eef8;--dim:#93a6c4;--acc:#2f6bff;--ok:#37d67a;--warn:#ffb020}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--txt);font:15px/1.6 system-ui,-apple-system,"Segoe UI",Roboto,"Helvetica Neue",Arial,"PingFang SC","Microsoft YaHei",sans-serif}
a{color:var(--acc);text-decoration:none}
a:hover{text-decoration:underline}
.wrap{max-width:860px;margin:0 auto;padding:18px 16px 60px}
h1{font-size:20px;margin:0 0 4px}
.sub{color:var(--dim);font-size:13px;margin:0 0 18px}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:14px;margin:0 0 14px}
.card h2{font-size:15px;margin:0 0 10px;font-weight:600}
.kv{font-family:ui-monospace,SFMono-Regular,Menlo,monospace;font-size:12px;color:var(--dim);line-height:1.9}
.kv b{color:var(--txt);font-weight:600}
button{border:1px solid #24406b;background:#12203a;color:var(--txt);border-radius:8px;padding:8px 15px;font:inherit;font-size:13px;cursor:pointer}
button:active{transform:translateY(1px)}
button:disabled{opacity:.5;cursor:default}
button.go{border-color:#2f6bff;background:#16305c}
button.danger{border-color:#5a2530;background:#2a1218;color:#ffb3c0}
.row{display:flex;gap:10px;flex-wrap:wrap;align-items:center}
.msg{min-height:20px;font-size:13px;margin-top:10px}
.msg.ok{color:var(--ok)}
.msg.bad{color:var(--warn)}
.bar{height:6px;background:#0a1120;border:1px solid var(--line);border-radius:99px;overflow:hidden;margin-top:10px}
.bar>i{display:block;height:100%;width:0;background:var(--acc);transition:width .15s linear}
table{width:100%;border-collapse:collapse;font-size:13px;margin-top:8px}
th,td{text-align:left;padding:5px 8px;border-top:1px solid var(--line)}
th{color:var(--dim);font-weight:500}
.foot{color:var(--dim);font-size:12px;margin-top:18px}
input[type=file]{font-size:13px;color:var(--dim)}
</style>
</head><body>
@@NAV@@
<div class="wrap">
<h1>备份</h1>
<p class="sub">把这块板子上的页面、会话、工作区、知识库和工作流打成一个文件；恢复时按文件里的内容换回来。恢复不是合并，按下之前先看预演。</p>

<div class="card">
  <h2>这块板子</h2>
  <div class="kv" id="status">读取中…</div>
</div>

<div class="card">
  <h2>导出</h2>
  <p class="sub" style="margin:0 0 10px">下载一个 .txt，纯文本、带校验，坏了就是坏了，不会半份恢复。</p>
  <div class="row"><button class="go" id="export">下载备份</button><span class="kv" id="expInfo"></span></div>
  <div class="msg" id="msg1"></div>
</div>

<div class="card">
  <h2>恢复</h2>
  <div class="row">
    <input type="file" id="file" accept=".txt,text/plain">
    <button id="upload" disabled>上传</button>
    <button id="preview" disabled>预演</button>
    <button class="danger" id="apply" disabled>确认恢复</button>
  </div>
  <div class="bar" id="bar" hidden><i></i></div>
  <div id="plan"></div>
  <div class="msg" id="msg2"></div>
</div>

<div class="card">
  <h2>推到云端</h2>
  <p class="sub" style="margin:0 0 10px">把这份备份整包送到 esp32.zuoqirun.top （服务器只存包，不解包）。需要设备令牌；没配好时这里会说清缺什么。</p>
  <div class="row"><button class="go" id="push">推到云端</button><span class="kv" id="pushInfo"></span></div>
  <div class="msg" id="msg3"></div>
</div>

<div class="card">
  <h2>从云端恢复</h2>
  <p class="sub" style="margin:0 0 10px">推上去的每一份都能取回来。取回是"按包里的那一份换回来"，不做三方合并：先预演，看清会加多少、换多少、跳过多少，再按确认。</p>
  <div class="row"><button id="clList">刷新清单</button><span class="kv" id="clInfo"></span></div>
  <div id="clRows"></div>
  <div class="msg" id="clMsg"></div>
</div>

<p class="foot">备份文件是这个板子的全部可搬走的东西，但没有密钥：账号密码、上游 API Key 不在里面。恢复之后索引会被重新读一遍，不需要重启。</p>
</div>
<script>
(function(){
  var statusEl=document.getElementById('status'), expInfo=document.getElementById('expInfo'),
      msg1=document.getElementById('msg1'), msg2=document.getElementById('msg2'),
      fileEl=document.getElementById('file'), upBtn=document.getElementById('upload'),
      preBtn=document.getElementById('preview'), applyBtn=document.getElementById('apply'),
      expBtn=document.getElementById('export'), bar=document.getElementById('bar'),
      barFill=bar.firstChild, planEl=document.getElementById('plan'),
      pushBtn=document.getElementById('push'), msg3=document.getElementById('msg3'),
      pushInfo=document.getElementById('pushInfo'),
      /* 云端恢复卡自己的四个把手。以前这里没取，clLoad() 在加载时就抛
         "clListBtn is not defined"，卡片一直是空的。 */
      clListBtn=document.getElementById('clList'), clInfo=document.getElementById('clInfo'),
      clRows=document.getElementById('clRows'), clMsg=document.getElementById('clMsg');
  var pending = null;   // 选中的文件，等上传

  function say(el, text, ok){
    el.textContent = text || '';
    el.className = 'msg' + (text ? (ok ? ' ok' : ' bad') : '');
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
    if (n < 1024) return n + ' B';
    if (n < 1024*1024) return (n/1024).toFixed(1) + ' KB';
    return (n/1024/1024).toFixed(2) + ' MB';
  }

  function load(){
    return api('GET', '/api/backup').then(function(d){
      statusEl.innerHTML = '';
      var line = function(k, v){
        var n = document.createElement('div');
        n.innerHTML = '';
        var b = document.createElement('b');
        b.textContent = v;
        n.appendChild(document.createTextNode(k + '：'));
        n.appendChild(b);
        statusEl.appendChild(n);
      };
      line('存储', d.ready ? '可用' : '没有文件系统（备份不可用）');
      line('包里最多', size(d.bundleMax));
      line('已上传待恢复', d.uploadBytes ? size(d.uploadBytes) : '无');
      line('覆盖', (d.covers || []).join(' '));
      line('不备份', (d.skips || []).join(' ') + '（那是远端画像，恢复它等于说谎）');
      return d;
    }).catch(function(e){ statusEl.textContent = e.message; });
  }

  function planTable(d){
    planEl.innerHTML = '';
    var t = document.createElement('table');
    var head = document.createElement('tr');
    ['会新增', '会覆盖', '已经一样', '拒绝'].forEach(function(k){
      var th = document.createElement('th'); th.textContent = k; head.appendChild(th);
    });
    t.appendChild(head);
    var tr = document.createElement('tr');
    [d.added, d.overwritten, d.skipped, d.refused].forEach(function(v){
      var td = document.createElement('td'); td.textContent = String(v); tr.appendChild(td);
    });
    t.appendChild(tr);
    planEl.appendChild(t);
  }

  function upload(){
    if (!pending) return Promise.reject(new Error('先选一个文件'));
    var text = pending, chunk = 48*1024, ofs = 0;
    bar.hidden = false;
    upBtn.disabled = true; preBtn.disabled = true; applyBtn.disabled = true;
    function step(){
      if (ofs >= text.length){
        barFill.style.width = '100%';
        say(msg2, '上传完成，' + size(text.length) + '，先预演再恢复', true);
        upBtn.disabled = false; preBtn.disabled = false;
        return Promise.resolve();
      }
      var part = text.slice(ofs, ofs + chunk);
      return fetch('/api/backup/upload?ofs=' + ofs, {method:'PUT', credentials:'same-origin',
                 headers:{'Content-Type':'application/octet-stream'}, body:part})
        .then(function(r){ return r.text().then(function(t){
          var d = null; try { d = JSON.parse(t); } catch (e) { d = null; }
          if (!r.ok) throw new Error((d && d.message) || ('上传失败 HTTP ' + r.status));
          ofs += part.length;
          barFill.style.width = Math.round(ofs * 100 / text.length) + '%';
          return step();
        }); });
    }
    return step().catch(function(e){
      say(msg2, e.message, false);
      upBtn.disabled = false;
    });
  }

  function preview(){
    preBtn.disabled = true;
    return api('POST', '/api/backup/apply?dry=1', {})
      .then(function(d){
        planTable(d);
        say(msg2, '预演完了，没有任何东西被写进去', true);
        applyBtn.disabled = false;
      })
      .catch(function(e){ say(msg2, e.message, false); })
      .then(function(){ preBtn.disabled = false; });
  }

  function apply(){
    if (!window.confirm('恢复会把这个板子上的同名内容换成备份里的那一份。继续？')) return;
    applyBtn.disabled = true;
    return api('POST', '/api/backup/apply', {})
      .then(function(d){
        planTable(d);
        say(msg2, '恢复完成：新增 ' + d.added + '，覆盖 ' + d.overwritten + '，没动 ' + d.skipped, true);
        planEl.appendChild(document.createTextNode('索引已经重新读过，不需要重启。'));
        load();
        preBtn.disabled = true;
      })
      .catch(function(e){ say(msg2, e.message, false); applyBtn.disabled = false; });
  }


  // A backup that never leaves this board is not a backup. The poster goes to
  // /api/cloud/backup, which uploads the same package the download button builds.
  pushBtn.addEventListener("click", function(){
    pushBtn.disabled = true;
    say(msg3, "正在推到云端（整包上传，可能十几秒）", true);
    pushInfo.textContent = "";
    api("POST", "/api/cloud/backup", {}).then(function(d){
      say(msg3, "云端已收下" + (d.backupId ? "（编号 " + d.backupId + "）" : ""), true);
      pushInfo.textContent = size(d.bytes || 0);
    }).catch(function(e){
      say(msg3, e.message, false);
    }).then(function(){ pushBtn.disabled = false; });
  });

  fileEl.addEventListener('change', function(){
    var f = fileEl.files && fileEl.files[0];
    pending = null;
    upBtn.disabled = !f;
    preBtn.disabled = true;
    applyBtn.disabled = true;
    planEl.innerHTML = '';
    bar.hidden = true;
    expInfo.textContent = '';
    if (!f) return;
    var reader = new FileReader();
    return new Promise(function(resolve){
      reader.onload = function(){
        pending = String(reader.result || '');
        resolve(pending);
      };
      reader.readAsText(f);
    }).then(function(text){
      say(msg2, '已读入 ' + size(text.length) + '，点上传', true);
    });
  });

  upBtn.addEventListener('click', upload);
  preBtn.addEventListener('click', preview);
  applyBtn.addEventListener('click', apply);
  expBtn.addEventListener('click', function(){
    expBtn.disabled = true;
    say(msg1, '正在打包…', true);
    return fetch('/api/backup/export', {credentials:'same-origin'})
      .then(function(r){
        if (!r.ok) {
          return r.text().then(function(t){
            var d = null; try { d = JSON.parse(t); } catch (e) { d = null; }
            throw new Error((d && d.message) || ('设备回了 HTTP ' + r.status));
          });
        }
        var entries = r.headers.get('X-Backup-Entries') || '?';
        var left = r.headers.get('X-Backup-Left-Out') || '0';
        return r.text().then(function(text){
          var blob = new Blob([text], {type:'text/plain;charset=utf-8'});
          var a = document.createElement('a');
          a.href = URL.createObjectURL(blob);
          a.download = 'board-backup.txt';
          document.body.appendChild(a);
          a.click();
          document.body.removeChild(a);
          setTimeout(function(){ URL.revokeObjectURL(a.href); }, 4000);
          expInfo.textContent = entries + ' 项，' + size(text.length) +
            (left === '0' ? '，全都进去了' : '，还有 ' + left + ' 项没进去');
          say(msg1, '下载已开始', true);
        });
      })
      .catch(function(e){ say(msg1, e.message, false); })
      .then(function(){ expBtn.disabled = false; });
  });

  // The mirror of the poster above: a package that can only go up is a leak, not
  // a backup. Two buttons per row on purpose -- restore overwrites this board, so
  // the dry run is the default and the real one asks first.
  function clStamp(sec){
    if (!sec) return '时间不详';
    var d = new Date(sec * 1000);
    function two(n){ return (n < 10 ? '0' : '') + n; }
    return d.getFullYear() + '-' + two(d.getMonth() + 1) + '-' + two(d.getDate()) +
           ' ' + two(d.getHours()) + ':' + two(d.getMinutes());
  }

  function clOutcome(d){
    return '新增 ' + d.added + '，覆盖 ' + d.overwritten + '，没动 ' + d.skipped +
           (d.refused ? '，拒绝 ' + d.refused : '');
  }

  function clLoad(){
    clListBtn.disabled = true;
    clRows.innerHTML = '';
    clInfo.textContent = '问服务器…';
    say(clMsg, '', true);
    return api('GET', '/api/cloud/backups').then(function(d){
      var items = (d && d.backups) || [];
      clInfo.textContent = items.length ? (items.length + ' 份') : '服务器上还没有备份';
      items.forEach(function(b){
        var row = document.createElement('div');
        row.className = 'row';
        row.style.margin = '6px 0';
        var label = document.createElement('span');
        label.className = 'kv';
        label.textContent = '编号 ' + b.id + ' · ' + size(b.bytes || 0) + ' · ' + clStamp(b.created);
        var dry = document.createElement('button');
        dry.textContent = '预演';
        var real = document.createElement('button');
        real.className = 'danger';
        real.textContent = '取回';
        dry.addEventListener('click', function(){ clRestore(b.id, true); });
        real.addEventListener('click', function(){ clRestore(b.id, false); });
        row.appendChild(label); row.appendChild(dry); row.appendChild(real);
        clRows.appendChild(row);
      });
    }).catch(function(e){
      clInfo.textContent = '';
      say(clMsg, e.message, false);
    }).then(function(){ clListBtn.disabled = false; });
  }

  function clRestore(id, dry){
    if (!dry && !window.confirm('取回编号 ' + id + ' 会把这块板子上的同名内容换成包里的那一份。继续？')) return;
    say(clMsg, dry ? ('正在预演编号 ' + id + '…') : ('正在取回编号 ' + id + '（整包下载，可能十几秒）'), true);
    return api('POST', '/api/cloud/restore?id=' + id + (dry ? '&dry=1' : ''), {}).then(function(d){
      say(clMsg, (dry ? '预演完了，没有任何东西被写进去：' : '取回完成：') + clOutcome(d), true);
      if (!dry){ load(); }
    }).catch(function(e){
      say(clMsg, e.message, false);
    });
  }

  clListBtn.addEventListener('click', clLoad);
  clLoad();

  load();
})();
</script>
</body></html>)PAGE";

}  // namespace

namespace BackupPage {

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

}  // namespace BackupPage
