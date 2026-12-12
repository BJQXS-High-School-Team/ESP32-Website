// Device configuration page.
//
// This is what www.iflytek.com resolves to on the demo AP: instead of a fake
// landing page it is now the setup UI - pick an upstream WiFi, store it in NVS,
// watch the link come up, and jump to the capture dashboard.
//
// Everything is self contained (no external CSS/JS/font), because the only
// reachable host is this board. The live numbers come from /api/status and the
// scan list from /api/scan, both served by PortalRoutes.

#include "ConfigPage.h"

#include "Config.h"
#include "UiKit.h"

namespace {

const char kTemplate[] = R"HTML(<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>IFLYTEK TRACE · 设备配置</title>
<link rel="icon" href="/favicon.svg" type="image/svg+xml">
@@UIHEAD@@
<style>.cfgwrap .toolbar{display:flex;align-items:center;gap:12px;padding:18px 0 16px;border-bottom:1px solid var(--line)}
.cfgwrap .mark{width:34px;height:34px;border-radius:11px;display:grid;place-items:center;color:var(--bg); background:linear-gradient(135deg,var(--accent),var(--accent));font-weight:800;font-size:13px}
.cfgwrap .brand b{display:block;font-size:15px;letter-spacing:.3px}
.cfgwrap .brand span{font-size:11px;color:var(--dim);letter-spacing:1.4px;text-transform:uppercase}
.cfgwrap .pill{margin-left:auto;max-width:100%;display:inline-flex;align-items:center;gap:7px;padding:6px 12px;border-radius:999px; border:1px solid var(--line);font-size:12px;color:var(--dim);white-space:nowrap}
.cfgwrap .pill i{width:7px;height:7px;border-radius:50%;background:var(--dim);display:block}
.cfgwrap .pill.ok{border-color:var(--line);color:var(--accent)}
.cfgwrap .pill.ok i{background:var(--acc2)}
.cfgwrap .pill.bad{border-color:var(--line);color:var(--bad)}
.cfgwrap .pill.bad i{background:var(--bad)}
.cfgwrap h2{font-size:13px;color:var(--dim);font-weight:600;letter-spacing:.6px;margin:26px 0 10px;text-transform:uppercase}
.cfgwrap .kpis{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px}
.cfgwrap .kpi{border:1px solid var(--line);border-radius:13px;padding:13px 15px; background:linear-gradient(180deg,color-mix(in srgb, var(--text) 6%, transparent),transparent)}
.cfgwrap .kpi span{display:block;font-size:11px;color:var(--dim);letter-spacing:.4px}
.cfgwrap .kpi b{display:block;font-size:17px;font-weight:600;margin-top:3px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.cfgwrap .kpi em{display:block;font-style:normal;font-size:11px;color:var(--dim);margin-top:2px; overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.cfgwrap .card{border:1px solid var(--line);border-radius:14px;padding:16px; background:linear-gradient(180deg,color-mix(in srgb, var(--text) 5%, transparent),transparent)}
.cfgwrap .row{display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end}
.cfgwrap label{display:block;font-size:12px;color:var(--dim);margin-bottom:5px}
.cfgwrap input{width:100%;padding:11px 12px;border-radius:10px;border:1px solid var(--line2); background:var(--surface-2);color:var(--txt);font-size:14px;outline:none}
.cfgwrap input:focus{border-color:var(--acc)}
.cfgwrap .f1{flex:1 1 200px;min-width:0}
.cfgwrap .btn{appearance:none;border:1px solid var(--line2);background:var(--surface-2);color:var(--txt); padding:11px 18px;border-radius:10px;font-size:14px;cursor:pointer;white-space:nowrap}
.cfgwrap .btn:hover{border-color:var(--acc)}
.cfgwrap .btn.p{background:linear-gradient(135deg,var(--accent),var(--accent));border-color:transparent;font-weight:600}
.cfgwrap .btn:disabled{opacity:.5;cursor:default}
.cfgwrap .btn.sm{padding:8px 13px;font-size:12.5px}
.chips{display:flex;flex-wrap:wrap;gap:7px;margin:11px 0 4px;min-height:6px}
.cfgwrap .chip{appearance:none;border:1px solid var(--line2);border-radius:9px;padding:6px 10px;font-size:12.5px; cursor:pointer;background:var(--surface-2);color:var(--txt);font-family:inherit;line-height:1.35;text-align:left; display:inline-flex;gap:7px;align-items:center}
.cfgwrap .chip:hover{border-color:var(--acc);background:var(--line)}
.cfgwrap .chip s{text-decoration:none;color:var(--dim);font-size:11px}
.cfgwrap .chip.tight s{color:var(--warn)}
.cfgwrap .hint{font-size:12px;color:var(--dim);margin-top:10px}
.cfgwrap .hint b{color:var(--acc2);font-weight:600}
.cfgwrap .mono{font-family:ui-monospace,Menlo,Consolas,monospace;font-size:12px;color:var(--text)}
.cfgwrap table{width:100%;border-collapse:collapse;font-size:12.5px}
.cfgwrap td{padding:5px 0;border-bottom:1px solid color-mix(in srgb, var(--line) 70%, transparent);color:var(--dim)}
.cfgwrap td:last-child{text-align:right;color:var(--txt);font-family:ui-monospace,Menlo,Consolas,monospace;font-size:12px}
.cfgwrap tr:last-child td{border-bottom:none}
.cfgwrap .sites{display:grid;grid-template-columns:repeat(auto-fit,minmax(172px,1fr));gap:12px}
.cfgwrap .sites a{display:block;padding:11px 13px;border-radius:12px;border:1px solid var(--line); background:var(--surface-2);color:var(--txt);text-decoration:none;transition:border-color .18s,background .18s}
.cfgwrap .sites a:hover{border-color:var(--acc);background:var(--surface-2)}
.cfgwrap .sites b{display:block;font-size:13.5px;font-weight:600;margin-bottom:3px}
.cfgwrap .sites span{display:block;color:var(--dim);font-size:11.5px;line-height:1.45}
.cfgwrap .sites em{display:block;font-style:normal;margin-top:7px;color:var(--accent);font-size:11px; font-family:ui-monospace,Menlo,Consolas,monospace;word-break:break-all}
.cfgwrap footer{margin-top:26px;padding-top:14px;border-top:1px solid var(--line);color:var(--dim);font-size:11.5px; display:flex;gap:4px 16px;flex-wrap:wrap}
#toast{position:fixed;left:50%;bottom:26px;transform:translate(-50%,26px);opacity:0;pointer-events:none; background:var(--surface-2);border:1px solid var(--line2);color:var(--txt);padding:10px 16px;border-radius:11px; font-size:13px;transition:.22s;max-width:88vw;text-align:center;z-index:9}
#toast.show{opacity:1;transform:translate(-50%,0)}
#toast.err{border-color:var(--line);color:var(--bad)}
.cfgwrap input[type=checkbox], .cfgwrap input[type=radio]{width:24px;height:24px;min-width:24px;padding:0;margin:0}
.cfgwrap select{min-height:26px}
.cfgwrap{max-width:980px;margin:0 auto;padding:0 2px 64px}
.cfgwrap .toolbar{display:flex;justify-content:flex-end;gap:10px;margin:0 0 4px}
</style>
</head>
<body>
@@SHELL@@
<div class="cfgwrap">
  <div class="toolbar">
    <div class="pill" id="pill"><i></i><span id="pillText">读取中</span></div>
  </div>

<h2>当前状态</h2>
<div class="kpis">
  <div class="kpi"><span>上游 WiFi</span><b id="kSta">-</b><em id="kStaSub">未配置</em></div>
  <div class="kpi"><span>本机热点</span><b id="kAp">@@SSID@@</b><em id="kApSub">@@IP@@</em></div>
  <div class="kpi"><span>运行时长</span><b id="kUp">-</b><em id="kUpSub">固件 IFLYTEK TRACE</em></div>
</div>
@@C5_PANEL@@

<h2>子站点</h2>
<div class="sites">
  <a href="/"><b>捕获面板</b><span>请求列表，3 秒自动刷新</span><em>/</em></a>
  <a href="/chat"><b>聊天室</b><span>同一热点下互发消息，只存在板子 RAM</span><em>/chat</em></a>
  <a href="/ai"><b>AI 对话</b><span>板载 TLS 转发 Command Code 的 SSE 流</span><em>/ai</em></a>
  <a href="/agent"><b>Agent</b><span>工具调用面板：状态、抓包、发布网页</span><em>/agent</em></a>
  <a href="/p"><b>网页列表</b><span>agent 用 page_write 发布过的页面</span><em>/p</em></a>
<a href="/cloud"><b>网页仓库</b><span>存在服务器上的页面，断电不丢，可拉下来改完传回去</span><em>/cloud</em></a>
  <a href="/ota"><b>固件更新</b><span>传一个 .bin，或者让板子自己去仓库拉</span><em>/ota</em></a>
  <a href="/play"><b>街机厅</b><span>几个小游戏直接烧在固件里，断网也能玩</span><em>/play</em></a>
  @@WEB_CARD@@
  <a href="/setup"><b>配置</b><span>就是当前这一页</span><em>/setup</em></a>
  <a href="/ca.crt"><b>根证书</b><span>下载板载 CA，装好可看 HTTPS 明文</span><em>/ca.crt</em></a>
  <a href="/api/status"><b>status.json</b><span>设备状态原始数据</span><em>/api/status</em></a>
  <a href="/api/log"><b>log.json</b><span>捕获记录原始数据</span><em>/api/log</em></a>
</div>

<h2>@@WIFI_TITLE@@</h2>
<div class="card">
  <div class="row">
    <div class="f1">
      <label for="ssid">网络名称（SSID）</label>
      <input id="ssid" name="ssid" placeholder="点下面扫描，或直接输入" autocomplete="off" spellcheck="false">
    </div>
    <div class="f1">
      <label for="pass">密码</label>
      <input id="pass" name="pass" type="password" placeholder="开放网络留空" autocomplete="off">
    </div>
  </div>
  <div class="chips" id="chips"></div>
  <div class="row" style="margin-top:12px">
    <button class="btn" id="scan">扫描附近网络</button>
    <button class="btn p" id="save">保存并连接</button>
    <button class="btn" id="forget">忘记网络</button>
    <label style="display:flex;align-items:center;gap:7px;font-size:12.5px;margin:0 0 11px auto;color:var(--dim)">
      <input type="checkbox" id="show" style="width:24px;height:24px;padding:0"> 显示密码
    </label>
  </div>
  <div class="hint">@@WIFI_HINT@@</div>
</div>

<h2>本机热点</h2>
<div class="card">
  <div class="row">
    <div class="f1">
      <label for="apSsid">热点名称</label>
      <input id="apSsid" value="@@SSID@@" maxlength="32" autocomplete="off" spellcheck="false">
    </div>
    <div class="f1">
      <label for="apPass">热点密码</label>
      <input id="apPass" type="password" placeholder="留空 = 不加密" autocomplete="off">
    </div>
  </div>
  <div class="row" style="margin-top:12px">
    <button class="btn p" id="apSave">保存热点</button>
    <button class="btn" id="apReset">恢复出厂名</button>
  </div>
  <div class="hint">出厂名带本机 MAC 后四位（<span class="mono">@@APNAME@@</span>），信道也在 1/6/11 之间按 MAC 错开——
  这样两块板子放在同一间屋子里不会抢同一个 SSID 和同一条信道。改名/改密码会短暂断一下热点，
  客户端需要重新加入；重启后仍然是这里保存的名字。</div>
  <div class="row" style="margin-top:16px">
    <div class="f1">
      <label><input type="checkbox" id="apOff"> 关闭热点</label>
      <div class="hint">关掉之后从这里进：<span class="mono" id="apAccess">—</span>。
      上行一断，热点会自动开回来，免得板子没入口。</div>
    </div>
    <div class="f1">
      <label><input type="checkbox" id="apHidden"> 隐藏热点</label>
      <div class="hint">信标里不带名字。手机选「添加隐藏网络」，名称填
      <span class="mono">@@SSID@@</span>，密码照旧。</div>
    </div>
  </div>
</div>

<h2>AI 助手</h2>
<div class="card">
  <div class="row">
    <div class="f1">
      <label for="aikey">Command Code API key</label>
      <input id="aikey" name="aikey" type="password" placeholder="user_…（留空即清除）" autocomplete="off" spellcheck="false">
    </div>
  </div>
  <div class="row" style="margin-top:12px">
    <div class="f1">
      <label for="aibase">自定义 base URL（可留空用内置地址）</label>
      <input id="aibase" type="text" placeholder="https://网关/v1 或 http://192.168.1.10:8080/v1" autocomplete="off" spellcheck="false">
    </div>
    <div class="f1">
      <label for="aibaseProvider">作用在哪个 provider</label>
      <select id="aibaseProvider">
        <option value="commandcode">Command Code</option>
        <option value="deepseek">DeepSeek</option>
      </select>
    </div>
  </div>
  <div class="row" style="margin-top:12px">
    <button class="btn" id="saveBase">保存地址</button>
    <button class="btn" id="clearBase">恢复内置</button>
    <button class="btn" id="pingBase">测试连接</button>
    <span class="hint" style="margin:0 0 11px 4px">当前：<span class="mono" id="baseState">-</span></span>
  </div>

  <div class="row" style="margin-top:12px">
    <button class="btn p" id="saveKey">保存 key</button>
    <button class="btn" id="clearKey">清除</button>
    <span class="hint" style="margin:0 0 11px 4px">当前：<span class="mono" id="keyState">-</span></span>
  </div>
  <div class="hint">key 只存在板子的 NVS（命名空间 <span class="mono">aikey</span>），浏览器请求 /ai 时先到板子、再由板子带上 key 转给上游，页面和源码里都不会出现它。</div>
</div>

<h2>设备</h2>
<div class="card">
  <table>
    <tr><td>热点地址</td><td>@@IP@@</td></tr>
    <tr><td>已连客户端</td><td id="tClients">-</td></tr>
    <tr><td>上游 IP / 信号</td><td id="tStaIp">-</td></tr>
    <tr><td>已保存网络</td><td id="tSaved">-</td></tr>
    <tr><td>空闲堆 / 最低堆</td><td id="tHeap">-</td></tr>
    <tr><td>捕获 DNS / TLS / HTTP</td><td id="tCap">-</td></tr>
    <tr><td>文件系统</td><td id="tFs">-</td></tr>
    <tr><td>页面延迟 p50 / p95</td><td id="tHttp">-</td></tr>
@@C5_ROWS@@
  </table>
</div>

<footer>
  <span>ESP32-S3 · DNS 劫持 + 请求捕获演示</span>
  <span>www.iflytek.com 已指向本机</span>
</footer>
</div>

<div id="toast"></div>

<script>
(function () {
  var origin = location.origin;
  var $ = function (id) { return document.getElementById(id); };
  var c5Uplink = '@@C5_UPLINK@@' === '1';
  var busy = false;
  var statusRequest = null;

  function toast(msg, isError) {
    var el = $('toast');
    el.textContent = msg;
    el.className = 'show' + (isError ? ' err' : '');
    clearTimeout(toast._t);
    toast._t = setTimeout(function () { el.className = ''; }, 3200);
  }

  function api(path, opts) {
    var init = opts || {};
    init.cache = 'no-store';
    var ctl = window.AbortController ? new AbortController() : null;
    if (ctl) init.signal = ctl.signal;
    return new Promise(function (resolve, reject) {
      var timer = setTimeout(function () {
        reject(new Error('设备响应超时'));
        if (ctl) ctl.abort();
      }, 7000);
      fetch(origin + path, init).then(function (r) {
        return r.text().then(function (text) {
          var data = null;
          try { data = JSON.parse(text); } catch (e) {}
          if (!r.ok) {
            var error = new Error((data && data.message) || ('HTTP ' + r.status));
            error.status = r.status;
            throw error;
          }
          if (data === null) throw new Error('设备返回了无效的响应');
          return data;
        });
      }).then(function (data) {
        clearTimeout(timer);
        resolve(data);
      }, function (err) {
        clearTimeout(timer);
        reject(err);
      });
    });
  }

  function postJson(path, payload) {
    return api(path, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(payload)
    });
  }


  function fmtUptime(sec) {
    sec = Math.max(0, Math.floor(sec));
    var h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60), s = sec % 60;
    return (h ? h + 'h ' : '') + (h || m ? m + 'm ' : '') + s + 's';
  }

  function setPill(ok, text) {
    var pill = $('pill');
    pill.className = 'pill' + (ok === null ? '' : ok ? ' ok' : ' bad');
    $('pillText').textContent = text;
  }

  function fmtBytes(n) {
    n = n || 0;
    if (n < 1024) return n + ' B';
    if (n < 1048576) return (n / 1024).toFixed(1) + ' KB';
    return (n / 1048576).toFixed(2) + ' MB';
  }

  // The C5 link panel. The ids it writes only exist when the firmware was built
  // with C5LINK_ENABLED, so the caller checks for them; a board without the
  // coprocessor keeps the same HTML and simply never fills these in.
  var C5_STATE = { idle: '空闲', probing: '探测中', handshaking: '握手中',
                   ready: '就绪', degraded: '降级', dead: '断开' };
  var c5Prev = null;

  function renderC5(c5) {
    var state = C5_STATE[c5.state] || c5.state;
    $('c5State').textContent = state;
    if (!c5.started) {
      $('c5StateSub').textContent = 'SDIO 主机未起来';
    } else if (c5.degraded) {
      $('c5StateSub').textContent = '线格式对不上，不再重试';
    } else if (c5.peer_version) {
      $('c5StateSub').textContent = 'v' + c5.peer_version + (c5.version_ok ? ' · 版本一致' : ' · 版本不一致');
    } else {
      $('c5StateSub').textContent = '还没收到 C5 的 HELLO';
    }
    $('c5Rtt').textContent = c5.rtt_us ? (c5.rtt_us / 1000).toFixed(1) + ' ms' : '-';
    $('c5RttSub').textContent = (c5.tx_frames || 0) + ' 发 / ' + (c5.rx_frames || 0) + ' 收';
    $('c5Resets').textContent = String(c5.resets || 0);
    $('c5ResetsSub').textContent = '丢帧 ' + (c5.downlink_dropped || 0) +
      ' · CRC ' + (c5.crc_errors || 0);
    // Throughput is a delta over the poll interval: the raw counters are
    // cumulative since boot, which reads as "never resets" on a long uptime.
    var rate = '-';
    if (c5Prev) {
      var dt = (Date.now() - c5Prev.at) / 1000;
      if (dt > 0.2) {
        var moved = Math.max(0, (c5.rx_bytes || 0) - c5Prev.rx) +
                    Math.max(0, (c5.tx_bytes || 0) - c5Prev.tx);
        rate = fmtBytes(Math.round(moved / dt)) + '/s';
      }
    }
    c5Prev = { at: Date.now(), rx: c5.rx_bytes || 0, tx: c5.tx_bytes || 0 };
    $('c5Bw').textContent = rate;
    $('c5BwSub').textContent = '累计 ' + fmtBytes(c5.rx_bytes) + ' 收 / ' + fmtBytes(c5.tx_bytes) + ' 发';
    if ($('c5Peer')) {
      $('c5Peer').textContent = (c5.peer_version ? 'v' + c5.peer_version : '未知') +
        ' · ' + (c5.version_ok ? '一致' : '待确认');
      $('c5Frames').textContent = (c5.tx_frames || 0) + ' / ' + (c5.rx_frames || 0) + ' 帧 · ' +
        (c5.tx_dropped || 0) + ' / ' + (c5.rx_dropped || 0) + ' 丢';
    }
  }

  function render(status) {
    var sta = status.sta || {}, ap = status.ap || {}, cap = status.captures || {};
    if (c5Uplink) {
      var wifi = (status.c5link || {}).wifi || {};
      sta = {
        connected: wifi.connected,
        state: wifi.phase === 1 || wifi.phase === 2 ? 'connecting' : wifi.phase === 3 ? 'failed' : 'idle',
        saved: wifi.ssid, ssid: wifi.ssid, ip: wifi.ip, rssi: wifi.rssi, band: wifi.band
      };
    }
    var connected = !!sta.connected;
    setPill(connected, connected ? '已联网' : (sta.state === 'connecting' ? '连接中' : '仅热点'));
    $('kSta').textContent = connected ? (sta.ssid || '已连接') : (sta.state === 'failed' ? '连接失败' : '未连接');
    $('kStaSub').textContent = connected ? (sta.ip + (sta.band ? ' · ' + sta.band + ' GHz' : '') + ' · ' + sta.rssi + ' dBm')
      : (sta.saved ? ('已保存 ' + sta.saved) : '未配置');
    $('kAp').textContent = ap.ssid || '@@SSID@@';
    $('kApSub').textContent = (ap.ip || '@@IP@@') + (ap.channel ? ' · ch' + ap.channel : '') + ' · ' + (ap.clients || 0) + ' 台' +
      (ap.on === false ? ' · 已关闭' : (ap.hidden ? ' · 隐藏' : ''));
    // 两个开关的位置由板子回报决定：ap.off 是"想要的"，ap.on 是"现在的"。
    // 上行挡着关不掉时两者会不一致，勾选框跟着愿望走，提示里说明现状。
    var offBox = $('apOff');
    var hidBox = $('apHidden');
    if (offBox) offBox.checked = !!ap.off;
    if (hidBox) hidBox.checked = !!ap.hidden;
    if ($('apAccess')) {
      $('apAccess').textContent = (status.access ? ('http://' + status.access + '/') : '上行还没有地址');
    }
    $('kUp').textContent = fmtUptime(status.uptime || 0);
    $('kUpSub').textContent = status.firmware || 'IFLYTEK TRACE';
    $('tClients').textContent = (ap.clients || 0) + ' 台';
    $('tStaIp').textContent = connected ? (sta.ip + ' / ' + sta.rssi + ' dBm') : '-';
    $('tSaved').textContent = sta.saved || '-';
    $('tHeap').textContent = Math.round((status.heap.free || 0) / 1024) + ' KB / ' +
      Math.round((status.heap.min || 0) / 1024) + ' KB';
    $('tCap').textContent = (cap.dns || 0) + ' / ' + (cap.tls || 0) + ' / ' + (cap.http || 0);
    // Three states, not two: a build without a filesystem at all (the napt env),
    // a build with one that failed to mount (bad partition), and a working one.
    // Collapsing the first two into "-" is what makes a flash problem look like
    // a firmware problem.
    var fs = status.storage || {};
    if (!fs.available) {
      $('tFs').textContent = '本版无文件系统';
    } else if (!fs.mounted) {
      $('tFs').textContent = '挂载失败';
    } else {
      $('tFs').textContent = fmtBytes(fs.free) + ' 可用 / ' + fmtBytes(fs.total);
    }
    // Keep-alive is what makes this number readable: with a socket per request
    // the p95 is dominated by the handshake, and `reused` is the count that
    // shows whether that is still happening.
    var ht = status.http || {};
    if (!ht.requests) {
      $('tHttp').textContent = '还没有请求';
    } else {
      $('tHttp').textContent = (ht.p50 || 0) + ' / ' + (ht.p95 || 0) + ' ms · ' +
        (ht.requests || 0) + ' 次 · ' + (ht.conns || 0) + ' 连接';
    }
    var ai = status.ai || {};
    $('keyState').textContent = ai.ready ? ((ai.key || '已设置') + ' · ' + ({nvs:'NVS（这里填的）',secrets:'编译期 Secrets.h',config:'编译期 Config.h'}[ai.source] || ai.source || '已编译')) : '未设置';
    var overrides = [];
    var bases = ai.base || [];
    for (var bi = 0; bi < bases.length; bi++) {
      if (bases[bi].custom) overrides.push(bases[bi].id);
    }
    $('baseState').textContent = overrides.length ? (overrides.join('、') + ' 用自定义地址') : '都用内置地址';

    if (!busy && sta.saved && $('ssid').value === '') $('ssid').value = sta.saved;
    // Absent on a build without C5LINK_ENABLED: the block itself is stripped from
    // the page then, and so is the key in the JSON.
    if (status.c5link && $('c5State')) renderC5(status.c5link);
  }

  function refresh() {
    if (statusRequest) return statusRequest;
    statusRequest = api('/api/status').then(render).catch(function (error) {
      setPill(false, error.status === 401 ? '登录已失效，请重新登录' : '状态读取失败 · ' + error.message);
    }).then(function () {
      statusRequest = null;
    });
    return statusRequest;
  }

  // 5 GHz 只有 C5 扫得到（S3 那块射频是 2.4 GHz-only），所以只要 C5 的链路在，
  // 上网列表就该问 C5，不管 S3 自己有没有开 STA。只有板子明确说没有上行（409）
  // 或命令根本没发出去（502）时，才退回 S3 的射频。
  //
  // A C5 scan takes the only uplink off-channel for 5-8 s: every request made
  // while it runs can time out or fail outright even though the command arrived
  // and the scan is going. Giving up on the first failed poll is what reported
  // "扫描超时" for scans that had already finished (found on the bench, where
  // 192.168.1.64 *is* the C5's station address).
  function scanNetworks() {
    var deadline = Date.now() + 21000;
    var blackout = '扫描时上行链路会断开几秒';
    function wait(ms) { return new Promise(function (resolve) { setTimeout(resolve, ms); }); }
    function collect() {
      return api('/api/c5/scan').then(function (result) {
        if (result.state === 'done') return result.items || [];
        if (result.state === 'failed') throw new Error('C5 拒绝了扫描请求');
        if (result.state === 'timeout') throw new Error(blackout + '，这次没等到结果，再扫一次');
        if (Date.now() >= deadline) throw new Error('扫描还没结束，上行链路可能正在恢复，几秒后再点一次');
        return wait(650).then(collect);
      }, function (error) {
        if (Date.now() >= deadline) throw new Error(blackout + '（' + error.message + '），恢复后再扫一次');
        // The command is already in the board's queue; the question here is only
        // whether the scan finished, so keep asking instead of failing the scan.
        return wait(900).then(collect);
      });
    }
    return api('/api/c5/scan', { method: 'POST' }).then(function () {
      return collect();
    }, function (error) {
      // 409/502 are the board answering "no uplink" / "send failed" — real
      // refusals, and the only answers that justify asking the S3 instead. A
      // timeout or a dropped connection is the radio going away and says nothing
      // about whether the scan started, so keep waiting for it.
      if (error.status === 409 || error.status === 502) return api('/api/scan');
      return collect();
    });
  }

  $('scan').addEventListener('click', function () {
    var btn = this;
    btn.disabled = true;
    btn.textContent = '扫描中…';
    scanNetworks().then(function (list) {
      var box = $('chips');
      box.innerHTML = '';
      if (!list.length) {
        box.innerHTML = '<span class="hint">没扫到网络，再试一次</span>';
        return;
      }
      list.forEach(function (net) {
        var chip = document.createElement('button');
        chip.className = 'chip' + (net.rssi < -78 ? ' tight' : '');
        chip.type = 'button';
        chip.innerHTML = '<span></span><s></s>';
        chip.firstChild.textContent = net.ssid;
        chip.lastChild.textContent = (net.band ? net.band + ' GHz · ' : '') + net.rssi + ' dBm' +
          ((c5Uplink ? net.auth !== 0 : net.secure) ? ' · 加密' : ' · 开放');
        chip.addEventListener('click', function () {
          $('ssid').value = net.ssid;
          $('pass').focus();
        });
        box.appendChild(chip);
      });
      toast('找到 ' + list.length + ' 个网络');
    }).catch(function (e) {
      toast('扫描失败：' + e.message, true);
    }).then(function () {
      btn.disabled = false;
      btn.textContent = '扫描附近网络';
    });
  });

  $('save').addEventListener('click', function () {
    var ssid = $('ssid').value.trim();
    var pass = $('pass').value;
    if (!ssid) { toast('先填 SSID', true); return; }
    busy = true;
    var body = new URLSearchParams();
    body.set('ssid', ssid);
    body.set('pass', pass);
    var connect = c5Uplink ? postJson('/api/c5/connect', { ssid: ssid, pass: pass })
      : api('/api/wifi', { method: 'POST', body: body });
    connect.then(function (res) {
      if (!res.ok) { toast(res.message || '保存失败', true); busy = false; return; }
      toast('正在连接 ' + ssid + ' …');
      var tries = 0;
      var timer = setInterval(function () {
        refresh().then(function () {
          tries += 1;
          var text = $('pillText').textContent;
          if (text === '已联网' || tries > 9) {
            clearInterval(timer);
            busy = false;
            toast(text === '已联网' ? '连上了，可以上网了' : '还没连上，检查密码或信号', text !== '已联网');
          }
        });
      }, 2000);
    }).catch(function (e) {
      busy = false;
      toast('保存失败：' + e.message, true);
    });
  });

  $('saveKey').addEventListener('click', function () {
    var key = $('aikey').value.trim();
    if (!key) { toast('先粘贴一个 key', true); return; }
    var body = new URLSearchParams();
    body.set('key', key);
    api('/api/aikey', { method: 'POST', body: body }).then(function (res) {
      if (!res.ok) { toast(res.message || '保存失败', true); return; }
      $('aikey').value = '';
      toast('key 已保存到板子');
      refresh();
    }).catch(function (e) {
      toast('保存失败：' + e.message, true);
    });
  });

  $('clearKey').addEventListener('click', function () {
    api('/api/aikey', { method: 'POST', body: new URLSearchParams({ key: '' }) }).then(function () {
      toast('key 已清除');
      refresh();
    }).catch(function (e) {
      toast('清除失败：' + e.message, true);
    });
  });

  $('saveBase').addEventListener('click', function () {
    var url = $('aibase').value.trim();
    postJson('/api/ai/base', { provider: $('aibaseProvider').value, url: url }).then(function () {
      toast(url ? '地址已保存，下次请求就走它' : '已恢复内置地址');
      $('aibase').value = '';
      refresh();
    }).catch(function (e) {
      toast(e.message, true);
    });
  });

  // Clearing is the same call with an empty url: the device treats "" as "forget
  // the override", which is the only way back to the compiled default.
  $('clearBase').addEventListener('click', function () {
    postJson('/api/ai/base', { provider: $('aibaseProvider').value, url: '' }).then(function () {
      toast('已恢复内置地址');
      refresh();
    }).catch(function (e) {
      toast(e.message, true);
    });
  });

  $('pingBase').addEventListener('click', function () {
    var btn = this;
    btn.disabled = true;
    var label = btn.textContent;
    btn.textContent = '测试中…';
    postJson('/api/ai/ping', { provider: $('aibaseProvider').value }).then(function (d) {
      toast(d.message + '（DNS ' + d.dns_ms + ' ms，连接 ' + d.connect_ms + ' ms）', !d.ok);
    }).catch(function (e) {
      toast(e.message, true);
    }).then(function () {
      btn.disabled = false;
      btn.textContent = label;
    });
  });


  $('forget').addEventListener('click', function () {
    api(c5Uplink ? '/api/c5/disconnect' : '/api/wifi/forget', { method: 'POST' }).then(function () {
      busy = false;
      $('pass').value = '';
      toast('已清除保存的网络');
      refresh();
    }).catch(function (e) {
      toast('操作失败：' + e.message, true);
    });
  });

  $('show').addEventListener('change', function () {
    $('pass').type = this.checked ? 'text' : 'password';
  });

  $('apSave').addEventListener('click', function () {
    var body = new URLSearchParams();
    body.set('ssid', $('apSsid').value.trim());
    body.set('pass', $('apPass').value);
    if (!body.get('ssid')) { toast('热点名称不能为空', true); return; }
    var p = body.get('pass');
    if (p && p.length < 8) { toast('热点密码至少 8 位，留空则不加密', true); return; }
    api('/api/ap', { method: 'POST', body: body }).then(function (res) {
      if (!res.ok) { toast(res.message || '保存失败', true); return; }
      $('apPass').value = '';
      toast('热点已改名，客户端需要重新加入');
      $('kAp').textContent = body.get('ssid');
    }).catch(function (e) {
      toast('保存失败：' + e.message, true);
    });
  });

  $('apReset').addEventListener('click', function () {
    api('/api/ap', { method: 'POST', body: new URLSearchParams({ reset: '1' }) }).then(function (res) {
      toast(res.ok ? '已恢复出厂名 @@APNAME@@' : (res.message || '操作失败'), !res.ok);
      $('apPass').value = '';
      refresh();
    }).catch(function (e) {
      toast('操作失败：' + e.message, true);
    });
  });

  // 两个开关都走同一个端点，POST 完立刻 refresh()：勾选状态以板子回报的
  // ap.on / ap.off / ap.hidden 为准 —— 关热点被上行挡住时，服务端会回 409，
  // 这里把复选框拨回去并说明原因，而不是假装关掉了。
  function apSwitch(id, key) {
    var box = $(id);
    if (!box) return;
    box.addEventListener('change', function () {
      var want = box.checked;
      box.disabled = true;
      var body = new URLSearchParams();
      body.set(key, want ? '1' : '0');
      api('/api/ap', { method: 'POST', body: body }).then(function (res) {
        if (!res.ok) { box.checked = !want; toast(res.message || '设置没生效', true); return; }
        toast(key === 'off' ? (want ? '热点已关，用上行地址进来' : '热点已开')
                            : (want ? '热点已隐藏' : '热点已可见'));
        refresh();
      }).catch(function (e) {
        box.checked = !want;
        toast('设置失败：' + e.message, true);
      }).finally(function () { box.disabled = false; });
    });
  }
  apSwitch('apOff', 'off');
  apSwitch('apHidden', 'hidden');

  refresh();
  // This page shows live counters from four different subsystems (link, storage,
  // scheduler, captures), so it is the one most obviously served by a doorbell.
  // Events say "a number on this page moved"; refresh() re-reads /api/status,
  // which stays the single source of truth.
  //
  // The timer is kept as a slow backstop: a phone that suspends the tab stops
  // delivering events, and coming back to a page whose numbers are five minutes
  // stale is worse than one extra request.
  if (window.EventSource) {
    var es = new EventSource('/api/events');
    var pending = false;
    es.addEventListener('storage', schedule);
    es.addEventListener('link', schedule);
    es.addEventListener('sched', schedule);
    es.addEventListener('restart', function () { busy = false; refresh(); });
    function schedule() {
      // Coalesce: a burst (link down then up, storage remount) must not become
      // three /api/status fetches in a row.
      if (pending) return;
      pending = true;
      setTimeout(function () { pending = false; if (!busy) refresh(); }, 300);
    }
  }
  setInterval(function () { if (!busy) refresh(); }, 15000);
})();
</script>
</div></main></div></div>
<script src="/shell.js"></script>
</body>
</html>
)HTML";

const char kIcon[] = R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">
<rect width="64" height="64" rx="16" fill="#2f6bff"/>
<circle cx="32" cy="32" r="13" fill="none" stroke="#4dd6c1" stroke-width="5"/>
<circle cx="32" cy="32" r="4" fill="#ffffff"/>
</svg>)SVG";

}  // namespace

namespace ConfigPage {

String html(const String& apIp, const String& apSsid, const String& apFactoryName) {
  String page(kTemplate);
  page.replace("@@UIHEAD@@", UiKit::head());
  page.replace("@@SHELL@@", UiKit::shell("/config", "设备配置", "上游 WiFi、AI 密钥、C5 链路与运维开关", ""));
  page.replace("@@SSID@@", apSsid);
  page.replace("@@APNAME@@", apFactoryName);
  page.replace("@@IP@@", apIp);
  page.replace("@@C5_UPLINK@@", C5_UPLINK_ONLY ? "1" : "0");
  page.replace("@@WIFI_TITLE@@", C5_UPLINK_ONLY ? "C5 上游 Wi-Fi" : "连接 WiFi");
  page.replace("@@WIFI_HINT@@", C5_UPLINK_ONLY
      ? "C5 扫描并连接上游网络。连接成功后，重启会自动重连。"
      : "连接信息保存在设备上，重启后自动重连。");
#if C5LINK_ENABLED
  // The C5 link, as one KPI strip in the same shape as 当前状态 plus two rows in
  // 设备. Everything here is rendered by a single block in render(), which is the
  // function the 5 s poll already calls - the panel adds no timer of its own.
  //
  // The throughput figure is a delta between two polls, so it is computed in the
  // page from rx_bytes rather than sent as a rate: the board has no wall clock
  // worth trusting for a window this short, and Date.now() in the browser is
  // monotonic enough for a "last 5 s" number.
  static const char kC5Panel[] = R"HTML(
<h2>C5 链路</h2>
<div class="kpis">
  <div class="kpi"><span>协处理器链路</span><b id="c5State">-</b><em id="c5StateSub">未启动</em></div>
  <div class="kpi"><span>心跳 RTT</span><b id="c5Rtt">-</b><em id="c5RttSub">上行 / 下行</em></div>
  <div class="kpi"><span>链路复位</span><b id="c5Resets">-</b><em id="c5ResetsSub">丢帧 0</em></div>
  <div class="kpi"><span>吞吐</span><b id="c5Bw">-</b><em id="c5BwSub">累计 -</em></div>
</div>)HTML";
  page.replace("@@C5_PANEL@@", kC5Panel);
  static const char kC5Rows[] = R"HTML(
    <tr><td>协处理器版本</td><td id="c5Peer">-</td></tr>
    <tr><td>S3 ↔ C5 收发</td><td id="c5Frames">-</td></tr>)HTML";
  page.replace("@@C5_ROWS@@", kC5Rows);
#else
  page.replace("@@C5_PANEL@@", "");
  page.replace("@@C5_ROWS@@", "");
#endif
#if WEB_PROXY_ENABLED
  String webCard = F("<a href=\"/web\"><b>网页代理</b>"
                     "<span>地址栏形状像 ghproxy，图片走 PSRAM 缓存</span>"
                     "<em>/web</em></a>");
  page.replace("@@WEB_CARD@@", webCard);
#else
  page.replace("@@WEB_CARD@@", "");
#endif
  return page;
}

String icon() {
  return String(kIcon);
}

}  // namespace ConfigPage
