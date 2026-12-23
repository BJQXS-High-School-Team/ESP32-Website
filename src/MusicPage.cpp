#include "MusicPage.h"

#include "UiKit.h"

namespace {

const char kMusic[] = R"HTML(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><title>音乐 · ESP32</title>
@@UIHEAD@@
<style>
.mu{display:grid;grid-template-columns:minmax(0,1.15fr) minmax(280px,1fr);gap:16px;align-items:start}
.mu [hidden]{display:none!important}
.mu .mu-row{flex-wrap:wrap}
.mu-list li[aria-current=true] .mu-name{color:var(--accent)}
.mu h2{font-size:16px}
.mu .mu-tabs{display:flex;flex-wrap:wrap;gap:6px;border-bottom:1px solid var(--line);padding-bottom:10px}
.mu .mu-tabs button[aria-pressed=true]{color:var(--accent);border-color:currentColor}
.mu .mu-tabs .btn{flex:1 1 auto;padding-inline:7px}
.mu .mu-view{margin-top:10px}
.mu #recSource{flex:1;min-width:120px}
.mu .mu-entry .mu-reason{margin-top:3px;color:var(--dim);font-size:12px}
.mu .mu-view input{min-width:100px}
.mu .mu-track-head{min-width:0;flex:1;overflow-wrap:anywhere}
.mu .mu-list .mu-entry{cursor:pointer;text-align:left;color:var(--text);background:none;
  border:0;font:inherit;padding:3px 0;min-width:0;overflow-wrap:anywhere}
.mu .mu-entry:focus-visible{outline:2px solid var(--accent)}
.mu .mu-list .mu-entry:hover .mu-name{color:var(--accent)}
.mu .mu-list .mu-entry span{display:block}
.mu .mu-player .mu-hint{margin:0}
.mu .card{min-width:0}
.mu .mu-login{display:grid;gap:8px;margin-top:10px}
.mu .mu-row{display:flex;gap:8px;align-items:center}
.mu .mu-row input{flex:1;min-width:0}
.mu .mu-list{list-style:none;margin:8px 0 0;padding:0;max-height:46vh;overflow:auto}
.mu .mu-cookie{margin-top:10px;border-top:1px dashed var(--line);padding-top:10px}
.mu-cookie summary{cursor:pointer;font-size:12px;color:var(--muted)}
.mu-cookie textarea{margin-top:8px;font-family:ui-monospace,monospace;font-size:12px;width:100%}
.mu-list li{display:grid;grid-template-columns:minmax(0,1fr) auto;gap:8px;align-items:center;
  padding:9px 0;border-bottom:1px solid var(--line)}
.mu .mu-list li:last-child{border-bottom:0}
.mu .mu-name{display:block;overflow-wrap:anywhere}
.mu .mu-meta{display:block;color:var(--dim);font:12px/1.5 var(--mono)}
.mu .mu-player{position:sticky;top:12px;display:grid;gap:10px}
.mu audio{width:100%}
.mu .mu-now{font:14px/1.6 var(--mono);color:var(--dim);overflow-wrap:anywhere}
.mu .mu-lrc{max-height:38vh;overflow:auto;padding:4px 2px;margin:0;list-style:none;
  scroll-behavior:smooth}
.mu .mu-lrc li{padding:3px 0;color:var(--dim);font:13px/1.55 var(--mono);transition:color .15s}
.mu .mu-lrc li.on{color:var(--text);font-weight:700}
.mu .mu-lrc-head{display:flex;justify-content:space-between;align-items:baseline;gap:8px;
  border-top:1px solid var(--line);padding-top:10px;font-size:13px;color:var(--dim)}
.mu .mu-lrc-head .mono{color:var(--faint);overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.mu .mu-empty{color:var(--dim);padding:14px 0}
.mu .mu-hint{display:block;color:var(--dim);font:12px/1.6 var(--mono);margin-top:8px}
.mu [hidden]{display:none}
.mu .mu-qrbox{display:grid;gap:8px;justify-items:center;padding:10px 0;
  border-top:1px solid var(--line);margin-top:10px}
.mu .mu-qr{background:#fff;padding:8px;border-radius:8px;line-height:0}
.mu .mu-qr canvas{width:216px;height:216px;image-rendering:pixelated;display:block}
.mu .mu-qrbox .mu-hint{text-align:center;word-break:break-all;max-width:260px}
@media(max-width:760px){.mu{grid-template-columns:minmax(0,1fr)}.mu .mu-player{position:static}}
</style></head><body>
@@SHELL@@
<div class="mu">
  <div class="stack">
    <section class="card" id="loginCard">
      <h2>网易云账号 <span class="right mono" id="loginState">未登录</span></h2>
      <div id="loginForm" class="mu-login">
        <div class="mu-row"><input class="input" id="phone" type="tel" inputmode="numeric"
          autocomplete="username" placeholder="手机号"></div>
        <div class="mu-row"><input class="input" id="pass" type="password"
          autocomplete="current-password" placeholder="密码"></div>
        <div class="mu-row">
          <button class="btn" id="loginBtn">登录并记住</button>
          <button class="btn ghost" id="qrBtn">扫码登录</button>
        </div>
        <div id="qrBox" class="mu-qrbox" hidden>
          <div class="mu-qr" id="qrImg"></div>
          <span class="mu-hint" id="qrState">用网易云音乐 App 扫码</span>
          <a class="mu-hint mono" id="qrUrl" target="_blank" rel="noreferrer"></a>
          <div class="mu-row"><button class="btn ghost sm" id="qrAgain">换一张</button></div>
        </div>
        <details class="mu-cookie">
          <summary>手机号登录被网易风控挡住？换成粘贴 Cookie</summary>
          <textarea class="input" id="cookieBox" rows="3"
            placeholder="MUSIC_U=...; __csrf=..."></textarea>
          <div class="mu-row"><button class="btn ghost" id="cookieBtn">用这串 Cookie 登录</button></div>
        </details>
        <span class="mu-hint">推荐扫码。此页面通过局域网 HTTP 访问，请仅在可信网络使用。登录后热点用户可共用播放器。</span>
      </div>
      <div id="accountBox" class="mu-login" hidden>
        <span class="mu-hint" id="accountText"></span>
        <div class="mu-row"><button class="btn ghost" id="logoutBtn">退出登录</button></div>
      </div>
      <p class="err" id="loginErr" hidden></p>
    </section>

    <section class="card">
      <div class="mu-tabs" role="group" aria-label="音乐来源">
        <button class="btn ghost sm" id="findTab" aria-pressed="true">搜索歌曲</button>
        <button class="btn ghost sm" id="recTab" aria-pressed="false">推荐歌单</button>
        <button class="btn ghost sm" id="listsTab" aria-pressed="false">我的歌单</button>
      </div>
      <div class="mu-row mu-view" id="findRow">
        <input class="input" id="kw" placeholder="歌名 / 歌手 / 专辑">
        <button class="btn" id="searchBtn">搜索</button>
      </div>
      <div class="mu-row mu-view" id="recRow" hidden>
        <span class="mu-meta" id="recSource" role="status"></span>
        <button class="btn ghost sm" id="reloadRecs">刷新推荐</button>
      </div>
      <div class="mu-row mu-view" id="listRow" hidden>
        <input class="input" id="listId" aria-label="歌单编号或链接" placeholder="歌单编号或网易云歌单链接">
        <button class="btn ghost sm" id="openList">打开</button>
        <button class="btn ghost sm" id="reloadLists">刷新</button>
      </div>
      <div class="mu-row mu-view" id="trackRow" hidden>
        <button class="btn ghost sm" id="backLists">返回</button>
        <div class="mu-track-head"><h2 id="listTitle"></h2><span class="mu-meta" id="trackCount"></span></div>
        <button class="btn sm" id="playAll">播放全部</button>
      </div>
      <p class="mu-hint" id="searchMsg" role="status" hidden></p>
      <ul class="mu-list" id="results"></ul>
      <button class="btn ghost sm" id="more" hidden>加载更多</button>
    </section>
  </div>

  <section class="card mu-player">
    <h2>播放 <span class="right mono" id="cacheState">空闲</span></h2>
    <div class="mu-now" id="now">还没选歌</div>
    <div id="queueInfo" class="mu-hint" hidden></div>
    <audio id="au" controls preload="none"></audio>
    <div class="mu-row">
      <button class="btn ghost sm" id="prev" disabled>上一首</button>
      <button class="btn ghost sm" id="next" disabled>下一首</button>
      <button class="btn ghost sm" id="mode">顺序播放</button>
    </div>
    <div class="mu-now" role="status" id="playMsg"></div>
    <div class="mu-lrc-head"><span>歌词</span><span class="mono" id="lrcTitle"></span></div>
    <ul class="mu-lrc" id="lrc"><li class="mu-empty">选一首歌，播放时这里同步滚动歌词</li></ul>
    <span class="mu-hint">标准音质，边缓存边播放，单首最多 6 MiB。热点内共用账号和一首歌的临时缓存，使用后请退出。</span>
  </section>
</div>
<script src="/qr.js"></script>
<script>
(function(){
  'use strict';
  var $ = function(id){ return document.getElementById(id); };
  var st = { songs: [], lines: [], cur: -1, timer: 0, queue: [], index: -1, seq: 0, searchSeq: 0, repeat: false };

  var view = null, library = null, recommendations = null, playingList = null;
  function api(url, opt){
    return fetch(url, Object.assign({cache:'no-store', credentials:'same-origin'}, opt||{}))
      .then(function(r){ return r.json().catch(function(){ return {ok:false,msg:'HTTP '+r.status}; }); });
  }
  function show(el, text){ if(!el) return; el.textContent = text || ''; el.hidden = !text; }
  function esc(s){ return String(s == null ? '' : s).replace(/[&<>"]/g, function(c){
    return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]; }); }

  // ---- 登录态 ----
  function paintLogin(info){
    var on = !!(info && info.logged_in);
    $('loginState').textContent = on ? '已登录' : '未登录';
    $('loginForm').hidden = on;
    $('accountBox').hidden = !on;
    if(st.signed !== undefined && st.signed !== on){
      recommendations = null;
      if(view && view.recommended) showRecommendations();
    }
    st.signed = on;
    if(!on && library){
      library = null;
      if(view && !view.recommended) selectView(null);
    }
    if(on) {
      clearTimeout(qrTimer); qrVersion++;
      $('qrBox').hidden = true;
      $('accountText').textContent = (info.nick || '网易云账号') + (info.stored ? ' · 已保存到本机' : ' · 仅本次登录，保存失败');
    }
    show($('loginErr'), info.msg);
  }
  function refresh(){ api('/api/music/status').then(function(j){
    paintLogin(j);
    if(j.cache) paintCache(j.cache);
  }).catch(function(){}); }

  $('loginBtn').onclick = function(){
    var phone = $('phone').value.trim(), pass = $('pass').value;
    if(!phone || !pass){ show($('loginErr'), '手机号和密码都要填'); return; }
    var btn = this; btn.disabled = true; show($('loginErr'), '');
    api('/api/music/login', {method:'POST', headers:{'Content-Type':'application/json'},
      body: JSON.stringify({phone: phone, password: pass})}).then(function(j){
      btn.disabled = false;
      if(!j.ok){ show($('loginErr'), j.msg || '登录失败'); return; }
      $('pass').value = '';
      refresh();
    }).catch(function(){ btn.disabled = false; show($('loginErr'), '网络错误'); });
  };
  $('cookieBtn').onclick = function(){
    var text = $('cookieBox').value.trim();
    if(!text){ show($('loginErr'), '先把 Cookie 粘进来'); return; }
    var btn = this; btn.disabled = true; show($('loginErr'), '');
    api('/api/music/cookie', {method:'POST', headers:{'Content-Type':'application/json'},
      body: JSON.stringify({cookie: text})}).then(function(j){
      btn.disabled = false;
      if(!j.ok){ show($('loginErr'), j.msg || '这串 Cookie 用不了'); return; }
      $('cookieBox').value = '';
      refresh();
    }).catch(function(){ btn.disabled = false; show($('loginErr'), '网络错误'); });
  };
  // ---- 扫码登录 ----
  var qrTimer = 0, qrVersion = 0;
  function drawQr(url){
    var box = $('qrImg'); box.innerHTML = '';
    var q = qrcode(0, 'M');
    q.addData(url, 'Byte');
    q.make();
    var n = q.getModuleCount(), scale = 6, quiet = 4, size = (n + quiet * 2) * scale;
    var cv = document.createElement('canvas');
    cv.width = cv.height = size;
    var ctx = cv.getContext('2d');
    ctx.fillStyle = '#fff'; ctx.fillRect(0, 0, size, size);
    ctx.fillStyle = '#000';
    for(var y = 0; y < n; ++y){
      for(var x = 0; x < n; ++x){
        if(q.isDark(y, x)){ ctx.fillRect((x + quiet) * scale, (y + quiet) * scale, scale, scale); }
      }
    }
    box.appendChild(cv);
  }
  function pollQr(key, version){
    if(version !== qrVersion) return;
    clearTimeout(qrTimer);
    api('/api/music/qr?key=' + encodeURIComponent(key)).then(function(j){
      if(version !== qrVersion) return;
      if(!j.ok){
        show($('qrState'), j.msg || '扫码状态查不了');
        if(/网络|响应|连不上|HTTP/.test(j.msg || '')) qrTimer = setTimeout(function(){ pollQr(key, version); },3000);
        return;
      }
      if(j.state === 'ok'){
        show($('qrState'), '登录成功');
        $('qrBox').hidden = true;
        refresh();
        return;
      }
      var map = {scanned:'已扫码，在手机上点确认', expired:'二维码过期了，点「换一张」', waiting:'用网易云音乐 App 扫码'};
      show($('qrState'), map[j.state] || '等待扫码');
      if(j.state !== 'expired'){ qrTimer = setTimeout(function(){ pollQr(key, version); }, 2000); }
    }).catch(function(){ qrTimer = setTimeout(function(){ pollQr(key, version); }, 3000); });
  }
  function openQr(){
    var version = ++qrVersion;
    clearTimeout(qrTimer);
    show($('loginErr'), '');
    if(typeof qrcode !== 'function'){ show($('loginErr'), '二维码脚本没加载出来，刷新一下页面'); return; }
    api('/api/music/qr').then(function(j){
      if(version !== qrVersion) return;
      if(!j.ok){ show($('loginErr'), j.msg || '拿二维码失败'); return; }
      $('qrBox').hidden = false;
      $('qrUrl').href = j.url;
      $('qrUrl').textContent = j.url;
      drawQr(j.url);
      show($('qrState'), '用网易云音乐 App 扫码');
      pollQr(j.key, version);
    }).catch(function(){ show($('loginErr'), '网络错误'); });
  }
  $('qrBtn').onclick = openQr;
  $('qrAgain').onclick = openQr;

  $('logoutBtn').onclick = function(){
    api('/api/music/logout', {method:'POST'}).then(function(j){
      if(!j.ok){ show($('loginErr'), j.msg || '退出失败'); return; }
      playingList = library = recommendations = null; st.songs = []; selectView(null);
      stopTrack(); st.queue = []; st.index = -1; st.searchSeq++; $('listId').value = '';
      $('now').textContent = '还没选歌'; $('results').innerHTML = ''; $('more').hidden = true;
      show($('searchMsg'), ''); show($('playMsg'), ''); controls(); refresh();
    }).catch(function(){ show($('loginErr'), '退出失败，请重试'); });
  };

  // ---- 搜索 ----
  function selectView(page){
    ++st.searchSeq;
    view = page;
    $('findTab').setAttribute('aria-pressed', String(!page));
    var rec = !!(page && page.recommended);
    $('listsTab').setAttribute('aria-pressed', String(!!page && !rec));
    $('recTab').setAttribute('aria-pressed', String(rec));
    $('recRow').hidden = !rec || !!page.id;
    $('findRow').hidden = !!page;
    $('listRow').hidden = !page || rec || !!page.id;
    $('trackRow').hidden = !page || !page.id;
    $('results').innerHTML = '';
    $('results').scrollTop = 0;
    $('more').hidden = true;
    show($('searchMsg'), '');
    $('more').textContent = '加载更多';
    if(!page && st.songs.length){
      renderSongs(st.songs, null);
      $('more').hidden = !st.searchMore;
      controls();
    }
  }
  function choose(list, page, index){
    playingList = page;
    st.queue = page ? page.rows : list.slice();
    play(index);
  }
  function newPage(id, name){
    return {id:id, name:name, next:0, more:true, rows:[], pending:null, total:0};
  }
  function renderLists(page){
    var box = $('results');
    box.innerHTML = '';
    page.rows.forEach(function(item){
      var li = document.createElement('li');
      var label = page.recommended ? '' : (item.saved ? '收藏 · ' : '创建 · ');
      var reason = item.reason ? '<span class="mu-reason">' + esc(item.reason) + '</span>' : '';
      li.innerHTML = '<button class="mu-entry" type="button"><span class="mu-name">' +
        esc(item.name) + '</span><span class="mu-meta">' + label + Number(item.count) +
        ' 首</span>' + reason + '</button><button class="btn ghost sm">播放</button>';
      li.firstChild.onclick = function(){ openList(item, false); };
      li.lastChild.onclick = function(){ openList(item, true); };
      box.appendChild(li);
    });
  }
  function displayPage(page, error){
    if(view !== page) return;
    $('more').hidden = !page.more || !!page.pending;
    $('more').textContent = error ? '重试' : '加载更多';
    if(page.id){
      $('listTitle').textContent = page.name || '歌单';
      $('playAll').disabled = !page.rows.length;
      $('trackCount').textContent = page.total ? '已加载 ' + page.rows.length + ' / ' + page.total + ' 首' : '';
      if(page.rows.length) renderSongs(page.rows, page);
    } else renderLists(page);
    if(page.recommended && !page.id){
      $('reloadRecs').disabled = !!page.pending;
      $('recSource').textContent = page.source === 'daily' ? '网易云 · 每日推荐' :
        page.source === 'public' ? '网易云 · 公开推荐' + (st.signed ? '' : '，登录后可播放') : '网易云音乐';
    }
    var empty = page.id ? '歌单暂无可播放歌曲' : page.recommended ?
      '暂无推荐歌单，请稍后刷新' : '暂无创建或收藏的歌单';
    show($('searchMsg'), error || (page.pending ? '正在加载…' : page.rows.length ? '' : empty));
    controls();
  }
  function loadPage(page){
    if(page.pending) return page.pending;
    if(!page.more) return Promise.resolve();
    var url = page.id ? '/api/music/playlist?id=' + encodeURIComponent(page.id) + '&' :
      page.recommended ? '/api/music/recommendations' : '/api/music/playlists?';
    function fetchPage(){
      return api(page.recommended && !page.id ? url : url + 'offset=' + page.next).then(function(j){
        if(!j.ok) throw Error(j.msg || '歌单加载失败');
        if(j.more && !(j.next > page.next)) throw Error('歌单页码异常，请刷新');
        page.more = !!j.more;
        page.next = j.next;
        if(!page.id){
          page.source = j.source;
          var known = Object.create(null);
          page.rows.forEach(function(item){ known[item.id] = true; });
          (j.playlists || []).forEach(function(item){
            if(!known[item.id]) page.rows.push(item);
            known[item.id] = true;
          });
          return;
        }
        page.name = j.name || page.name;
        page.total = j.total;
        var byId = Object.create(null);
        (j.songs || []).forEach(function(song){ byId[song.id] = song; });
        var before = page.rows.length;
        (j.order || []).forEach(function(id){ if(byId[id]) page.rows.push(byId[id]); });
        if(before === page.rows.length && page.more) return fetchPage();
      });
    }
    page.pending = fetchPage().then(function(){
      page.pending = null; displayPage(page); controls();
    }, function(e){
      page.pending = null; displayPage(page, e.message || '网络错误');
      if(view === page && /登录/.test(e.message)) refresh();
      throw e;
    });
    displayPage(page);
    return page.pending;
  }
  function showLibrary(refresh){
    if(!library || refresh) library = newPage('', '');
    selectView(library);
    if(library.rows.length || !library.more) displayPage(library);
    else loadPage(library).catch(function(){});
  }
  function showRecommendations(refresh){
    if(!recommendations || refresh){
      recommendations = newPage('', '');
      recommendations.recommended = true;
    }
    selectView(recommendations);
    if(recommendations.more) loadPage(recommendations).catch(function(){});
    else displayPage(recommendations);
  }
  function openList(item, autoplay){
    var page = newPage(String(item.id), item.name);
    page.recommended = !!(view && view.recommended);
    if(page.recommended && st.signed === false){
      show($('searchMsg'), '请先登录网易云账号，再查看曲目或播放歌单');
      return;
    }
    selectView(page);
    var version = st.searchSeq, current = st.seq;
    loadPage(page).then(function(){
      if(autoplay && version === st.searchSeq && current === st.seq && page.rows.length)
        choose(page.rows, page, 0);
    }).catch(function(){});
  }
  $('findTab').onclick = function(){ selectView(null); };
  $('recTab').onclick = function(){ showRecommendations(false); };
  $('reloadRecs').onclick = function(){ showRecommendations(true); };
  $('listsTab').onclick = function(){ showLibrary(false); };
  $('backLists').onclick = function(){
    if(view && view.recommended) showRecommendations(false);
    else showLibrary(false);
  };
  $('reloadLists').onclick = function(){ showLibrary(true); };
  $('playAll').onclick = function(){ if(view && view.rows.length) choose(view.rows, view, 0); };
  $('openList').onclick = function(){
    var raw = $('listId').value.trim();
    var id = /^[1-9][0-9]{0,14}$/.test(raw) ? raw :
      (raw.match(/playlist(?:\/[a-z]+)?(?:\?|\/|&)(?:[^#\s]*?&)?(?:id=)?([1-9][0-9]{0,14})(?:[&#?\s]|$)/i) || [])[1];
    if(!id){ show($('searchMsg'), '请输入数字歌单编号，或含编号的网易云歌单链接'); return; }
    openList({id:id, name:'歌单 ' + id}, false);
  };
  $('listId').addEventListener('keydown', function(e){ if(e.key === 'Enter') $('openList').click(); });
  function renderSongs(list, page){
    var box = $('results'); box.innerHTML = '';
    if(!list.length){ box.innerHTML = '<li class="mu-empty">没有结果</li>'; return; }
    list.forEach(function(s,index){
      var li = document.createElement('li');
      li.innerHTML = '<div><span class="mu-name">' + esc(s.name) + '</span>' +
        '<span class="mu-meta">' + esc(s.artist || '未知') + ' · ' + esc(s.album || '') +
        ' · ' + Math.floor((s.dur || 0) / 60) + ':' + ('0' + ((s.dur || 0) % 60)).slice(-2) + '</span></div>' +
        '<button class="btn ghost sm">播放</button>';
      li.querySelector('button').onclick = function(){ choose(list, page || null, index); };
      li.dataset.id = s.id;
      box.appendChild(li);
    });
  }
  function doSearch(append){
    var kw = $('kw').value.trim();
    if(!kw) return;
    var seq = ++st.searchSeq;
    var offset = append && st.keyword === kw ? st.offset : 0;
    $('more').hidden = true; $('more').textContent = '加载更多';
    show($('searchMsg'), '搜索中…');
    api('/api/music/search?kw=' + encodeURIComponent(kw) + '&offset=' + offset).then(function(j){
      if(seq !== st.searchSeq) return;
      if(!j.ok) throw Error(j.msg || '搜索失败');
      st.keyword = kw;
      st.offset = offset + j.limit;
      st.songs = (offset ? st.songs : []).concat(j.songs || []);
      st.searchMore = j.more; $('more').hidden = !j.more;
      show($('searchMsg'), '');
      renderSongs(st.songs); controls();
    }).catch(function(e){
      if(seq !== st.searchSeq) return;
      $('more').hidden = !offset;
      if(!offset) $('results').innerHTML = '';
      show($('searchMsg'), e.message || '网络错误');
      if(/登录/.test(e.message)) refresh();
    });
  }
  $('more').onclick = function(){ if(view) loadPage(view).catch(function(){}); else doSearch(true); };
  $('searchBtn').onclick = function(){ doSearch(false); };
  $('kw').addEventListener('keydown', function(e){ if(e.key === 'Enter') doSearch(false); });

  // ---- 歌词 ----
  function parseLrc(text){
    var out = [];
    String(text || '').split(/\r?\n/).forEach(function(line){
      var stamp = /\[(\d+):(\d+(?:\.\d+)?)\]/g, m;
      var content = line.replace(stamp, '').trim();
      while((m = stamp.exec(line))) out.push({ t:Number(m[1])*60 + Number(m[2]), s:content });
    });
    out.sort(function(a, b){ return a.t - b.t; });
    return out;
  }
  function paintLrc(lines){
    st.lines = lines; st.cur = -1;
    var box = $('lrc');
    if(!lines.length){ box.innerHTML = '<li class="mu-empty">这首歌没有歌词（或还没拿到）</li>'; return; }
    box.innerHTML = lines.map(function(l, i){
      return '<li data-i="' + i + '">' + esc(l.s || '♪') + '</li>'; }).join('');
  }
  function syncLrc(t){
    if(!st.lines.length) return;
    var i = -1;
    for(var k = 0; k < st.lines.length; ++k){ if(st.lines[k].t <= t + 0.2) i = k; else break; }
    if(i === st.cur) return;
    st.cur = i;
    var items = $('lrc').children;
    for(var n = 0; n < items.length; ++n) items[n].classList.toggle('on', n === i);
    if(items[i]){ var box = $('lrc'); box.scrollTop += items[i].getBoundingClientRect().top - box.getBoundingClientRect().top - (box.clientHeight - items[i].offsetHeight)/2; }
  }
  $('au').addEventListener('timeupdate', function(){ syncLrc(this.currentTime); });

  // ---- 缓存 ----
  function paintCache(c){
    var map = {idle:'空闲', downloading:'下载中', ready:'可播放', error:'失败'};
    var text = map[c.state] || c.state;
    if(c.state === 'downloading' && c.total){
      text += ' ' + Math.min(99, Math.floor(c.got * 100 / c.total)) + '%';
      if(c.elapsed_ms && c.got) text += ' · ' + Math.round(c.got * 1000 / c.elapsed_ms / 1024) + ' KiB/s';
    }
    $('cacheState').textContent = text;
  }
  var audio = $('au');
  function controls(){
    $('prev').disabled = st.index <= 0;
    $('next').disabled = st.index < 0 || (st.index + 1 >= st.queue.length && !(playingList && playingList.more));
    show($('queueInfo'), playingList && st.index >= 0 ?
      playingList.name + ' · 第 ' + (st.index + 1) + ' 首' : '');
    var current = st.queue[st.index];
    Array.prototype.forEach.call($('results').children, function(li){
      li.setAttribute('aria-current', String(!!current && li.dataset.id === String(current.id)));
    });
  }
  function stopTrack(){
    ++st.seq; clearTimeout(st.timer); clearTimeout(leaseTimer);
    audio.pause(); audio.removeAttribute('src'); audio.load();
    $('lrcTitle').textContent = ''; paintLrc([]);
  }
  window.addEventListener('pagehide',stopTrack);
  window.addEventListener('workspace:destroy',stopTrack);
  var leaseTimer, suspended=false;
  window.addEventListener('workspace:suspend',function(){suspended=true;});
  function resumeWindow(){suspended=false;}
  window.addEventListener('workspace:activate',resumeWindow);
  window.addEventListener('workspace:resume',resumeWindow);
  function keepAudio(id,seq){
    clearTimeout(leaseTimer);
    leaseTimer=setTimeout(function(){
      if(seq!==st.seq||!audio.hasAttribute('src'))return;
      // Keep active playback leased even when the desktop hides this window.
      if(!audio.paused || (!suspended && !document.hidden))api('/api/music/cache?keep='+encodeURIComponent(id)).catch(function(){});
      keepAudio(id,seq);
    },45000);
  }
  function startPlayback(id, seq){
    keepAudio(id,seq);
    show($('playMsg'), '');
    audio.src = '/api/music/file?id=' + encodeURIComponent(id) + '&v=' + Date.now();
    audio.play().catch(function(e){
      if(seq === st.seq) show($('playMsg'), e.name === 'NotAllowedError' ?
        '请点击音频控件上的播放按钮' : '音频加载失败，请重新选歌');
    });
  }
  function play(index){
    var song = st.queue[index];
    if(!song) return;
    stopTrack(); st.index = index; controls();
    var seq = st.seq, id = String(song.id), title = song.name + (song.artist ? ' — ' + song.artist : '');
    $('now').textContent = title;
    $('lrcTitle').textContent = song.name;
    $('cacheState').textContent = '准备中';
    show($('playMsg'), '正在获取播放地址和歌词…');
    function fail(e){
      if(seq !== st.seq) return;
      if(started) stopTrack();
      $('cacheState').textContent = '未播放';
      show($('playMsg'), e.message || '网络错误，请重试');
      if(/登录/.test(e.message)) refresh();
    }
    var misses = 0, started = false;
    function poll(){
      if(seq !== st.seq) return;
      api('/api/music/cache').then(function(c){
        if(!c.state) throw Error(c.msg || '缓存状态暂不可用');
        if(misses && $('playMsg').textContent === '正在重新获取缓存进度…') show($('playMsg'), '');
        misses = 0; watch(c);
      }).catch(function(e){
        if(seq !== st.seq) return;
        if(++misses > 5){
          if(started){ $('cacheState').textContent = '暂时无法获取进度'; show($('playMsg'), ''); }
          else fail(e);
          return;
        }
        show($('playMsg'), '正在重新获取缓存进度…');
        st.timer = setTimeout(poll, 1000 + misses * 400);
      });
    }
    function watch(c){
      if(seq !== st.seq) return;
      if(c.ok === false || String(c.id) !== id) return fail(Error(c.msg || '板子已切换到其他歌曲，请重新选歌'));
      paintCache(c);
      if(!started && (c.state === 'ready' || (c.state === 'downloading' && c.got >= 49152))){
        started = true;
        startPlayback(id, seq);
      }
      if(c.state === 'ready') return;
      if(c.state !== 'downloading') return fail(Error(c.error || '缓存已中断'));
      if(!started) show($('playMsg'), '正在缓冲…');
      st.timer = setTimeout(poll, started ? 1900 : 300);
    }
    api('/api/music/song?id=' + encodeURIComponent(id)).then(function(j){
      if(seq !== st.seq) return;
      if(!j.ok) throw Error(j.msg || '无法播放');
      if(j.trial) $('now').textContent += ' · 试听';
      paintLrc(parseLrc(j.lrc));
      return api('/api/music/cache').then(function(c){
        if(seq !== st.seq) return;
        if(String(c.id) === id && (c.state === 'ready' || c.state === 'downloading')) return watch(c);
        return api('/api/music/cache', {method:'POST', headers:{'Content-Type':'application/json'},
          body:JSON.stringify({id:id,title:title})}).then(function(c){
            if(!c.state && !c.msg) return poll();
            watch(c);
          }, poll);
      });
    }).catch(fail);
  }
  $('prev').onclick = function(){ play(st.index - 1); };
  function advance(){
    var target = st.index + 1;
    if(target < st.queue.length) return play(target);
    var page = playingList, seq = st.seq;
    if(!page || !page.more) return;
    show($('playMsg'), '正在加载后续曲目…');
    loadPage(page).then(function(){
      if(seq !== st.seq || page !== playingList) return;
      show($('playMsg'), '');
      play(target);
    }).catch(function(e){
      if(seq === st.seq) show($('playMsg'), e.message + '，请点下一首重试');
    });
  }
  $('next').onclick = advance;
  $('mode').onclick = function(){
    st.repeat = !st.repeat; audio.loop = st.repeat;
    this.textContent = st.repeat ? '单曲循环' : '顺序播放';
  };
  audio.addEventListener('ended', function(){ if(!st.repeat) advance(); });
  audio.addEventListener('error', function(){
    if(audio.hasAttribute('src')) show($('playMsg'), '音频不可用或缓存已更换，请重新选歌');
  });

  refresh();
})();
</script>
</body></html>)HTML";

}  // namespace

String MusicPage::html() {
  String page;
  page.reserve(sizeof(kMusic) + 5200);
  page = kMusic;
  page.replace("@@UIHEAD@@", UiKit::head());
  page.replace("@@SHELL@@", UiKit::shell("/music", "音乐", ""));
  return page;
}
