#include "MonitorPage.h"

#include "Config.h"
#include "monitor_core.h"
#include "UiKit.h"

namespace {

// The page does not hard-code the field list: it is built from
// monitor_field_name()/monitor_field_unit(), so a metric added to the enum shows
// up here without a second edit. Group 0 is only used for a field nobody
// classified, and is rendered last.
uint8_t groupOf(monitor_field_t field) {
  switch (field) {
    case MON_CORE0_PM:
    case MON_CORE1_PM:
    case MON_C5_PM:
      return 1;  // 处理器
    case MON_SRAM_KB:
    case MON_C5_SRAM_KB:
    case MON_PSRAM_KB:
    case MON_MAX_BLOCK_KB:
    case MON_STACK_MIN_B:
      return 2;  // 内存
    case MON_FLASH_PM:
    case MON_LFS_PM:
      return 3;  // 存储
    case MON_SDIO_MHZ:
    case MON_SDIO_KBPS:
    case MON_SDIO_RTT_US:
    case MON_SDIO_ERR:
      return 4;  // SDIO 链路
    case MON_RSSI:
    case MON_BAND:
    case MON_HTTP_CONNS:
    case MON_TLS_CONNS:
      return 5;  // 网络
    case MON_AGENT_ACTIVE:
    case MON_QUEUE_LEN:
    case MON_MODEL_MS:
    case MON_TTFT_MS:
    case MON_TOK_S10:
    case MON_TOK_IN:
    case MON_TOK_OUT:
    case MON_CACHE_PM:
      return 6;  // 模型
    case MON_UPTIME_S:
      return 7;  // 系统
    default:
      return 0;
  }
}

// Which fields the page draws a sparkline for. Eight lines fit on a phone and
// eight series is a small response; asking for all 27 would be most of a
// kilobyte per poll for graphs nobody reads.
bool wantsSeries(monitor_field_t field) {
  switch (field) {
    case MON_SRAM_KB:
    case MON_MAX_BLOCK_KB:
    case MON_LFS_PM:
    case MON_SDIO_KBPS:
    case MON_SDIO_RTT_US:
    case MON_RSSI:
    case MON_MODEL_MS:
    case MON_STACK_MIN_B:
      return true;
    default:
      return false;
  }
}

String fieldMeta() {
  String meta;
  meta.reserve(MON_FIELD_COUNT * 28);
  meta += '[';
  for (int i = 0; i < MON_FIELD_COUNT; ++i) {
    const monitor_field_t field = (monitor_field_t)i;
    if (i != 0) {
      meta += ',';
    }
    meta += F("[\"");
    meta += monitor_field_name(field);
    meta += F("\",\"");
    meta += monitor_field_unit(field);
    meta += F("\",");
    meta += String((unsigned)groupOf(field));
    meta += ',';
    meta += wantsSeries(field) ? '1' : '0';
    meta += ']';
  }
  meta += ']';
  return meta;
}

// Written as a raw literal with @@TOKEN@@ placeholders, the same shape the
// config page uses, so the static part stays readable and the preview tooling
// keeps working.
const char kPage[] = R"PAGE(<!DOCTYPE html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>系统监控 · IFLYTEK TRACE</title>
<link rel="icon" href="/favicon.svg">
@@UIHEAD@@
<style>
/* 这一页自己的排版。tokens、侧栏、顶栏都由 /ui.css 提供，这里只管监控卡片；
   全部选择器挂在 #mon 下面，免得和组件库里的 .card / .grid 打架。 */
#mon{--mon-ok:#4ade80;--mon-warn:#fbbf24;--mon-bad:#f87171}
#mon .bar{display:flex;gap:12px;flex-wrap:wrap;color:var(--dim);font-size:12px;margin:0 0 12px}
#mon section{margin-bottom:18px}
#mon h2{font-size:12px;color:var(--dim);font-weight:600;letter-spacing:.06em;margin:0 0 8px;text-transform:uppercase}
#mon .grid{display:grid;gap:8px;grid-template-columns:repeat(auto-fill,minmax(220px,1fr))}
#mon .card{background:var(--surface);border:1px solid var(--line);border-radius:10px;padding:10px 12px}
#mon .k{color:var(--dim);font-size:12px;display:flex;justify-content:space-between;gap:8px}
#mon .v{font-size:20px;font-weight:600;font-variant-numeric:tabular-nums;margin-top:2px}
#mon .v small{font-size:12px;color:var(--dim);font-weight:400;margin-left:3px}
#mon .v.unknown{font-size:14px;color:var(--dim);font-weight:400}
#mon .range{color:var(--dim);font-size:11px;font-variant-numeric:tabular-nums}
#mon svg{display:block;width:100%;height:26px;margin-top:4px}
#mon .spark{fill:none;stroke:var(--accent);stroke-width:1.4;vector-effect:non-scaling-stroke}
#mon .spark.empty{stroke:var(--line)}
#mon .note{color:var(--dim);font-size:11px;margin-top:10px;line-height:1.6}
#mon .stale{color:var(--mon-warn)}
</style></head><body>
@@SHELL@@
<div id="mon">
  <div class="bar">
    <span>@@APSSID@@ · @@APIP@@ · @@CLIENTS@@ 台设备</span>
    <span id="tick">1 Hz 采样 · 60 秒窗口</span>
    <span id="conn"></span>
  </div>
  <div id="groups"></div>
  <p class="note" id="note"></p>
</div>
<noscript><p class="note">这个页面需要 JavaScript 才能显示实时数据。</p></noscript>
<script>
var META = @@META@@;
var SERIES = META.filter(function (m) { return m[3]; }).map(function (m) { return m[0]; });
var GROUPS = {1:'处理器',2:'内存',3:'存储',4:'SDIO 链路',5:'网络',6:'模型',7:'系统',0:'其它'};
var rows = {};
var lastOk = 0;

function esc(s) { return String(s).replace(/[&<>"]/g, function (c) {
  return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]; }); }

function build() {
  var box = document.getElementById('groups');
  var html = '';
  [1,2,3,4,5,6,7,0].forEach(function (g) {
    var list = META.filter(function (m) { return m[2] === g; });
    if (!list.length) return;
    html += '<section><h2>' + GROUPS[g] + '</h2><div class="grid">';
    list.forEach(function (m) {
      rows[m[0]] = true;
      html += '<div class="card"><div class="k"><span>' + esc(m[0]) + '</span>' +
              '<span title="' + esc(m[1]) + '">' + esc(m[1]) + '</span></div>' +
              '<div class="v unknown" id="v_' + m[0] + '">-</div>' +
              '<div class="range" id="r_' + m[0] + '"></div>';
      if (m[3]) html += '<svg viewBox="0 0 120 26" preserveAspectRatio="none">' +
                        '<polyline class="spark empty" id="s_' + m[0] + '" points=""></polyline></svg>';
      html += '</div>';
    });
    html += '</div></section>';
  });
  box.innerHTML = html;
}

function fmt(name, unit, v) {
  if (v === null || v === undefined) return null;
  // -1 is the ring's "not measured" sentinel. It is checked here rather than per
  // unit because a signed unit exists (rssi) and a per-unit list is exactly how
  // "CPU: -0.1%" got rendered instead of "unavailable".
  if (v === -1 || (name === 'rssi' ? v >= 0 : v < 0)) return null;
  if (name === 'band') return v === 1 ? ['5 GHz',''] : ['2.4 GHz',''];
  if (unit === '‰') return [(v / 10).toFixed(1), '%'];
  if (unit === 'tok/s') return [(v / 10).toFixed(1), 'tok/s'];
  if (unit === 'dBm') return [String(v), 'dBm'];
  if (name === 'uptime_s') {
    var d = Math.floor(v / 86400), h = Math.floor(v % 86400 / 3600),
        m = Math.floor(v % 3600 / 60);
    return [d > 0 ? d + '天' + h + '时' : (h > 0 ? h + '时' + m + '分' : m + '分'), ''];
  }
  return [String(v), unit];
}

function draw(name, series) {
  var el = document.getElementById('s_' + name);
  if (!el) return;
  function valid(v){return typeof v==='number' && (name==='rssi'?v < -1:v >= 0);}
  var vals = series.filter(valid);
  if (vals.length < 2) { el.setAttribute('points', ''); el.setAttribute('class', 'spark empty'); return; }
  var lo = Math.min.apply(null, vals), hi = Math.max.apply(null, vals);
  var span = hi - lo || 1;
  var pts = [];
  for (var i = 0; i < series.length; i++) {
    var x = (i / (series.length - 1)) * 120;
    if (!valid(series[i])) continue;
    var v = series[i];
    var y = 25 - ((v - lo) / span) * 23;
    pts.push(x.toFixed(1) + ',' + y.toFixed(1));
  }
  el.setAttribute('points', pts.join(' '));
  el.setAttribute('class', 'spark');
}

function apply(data) {
  var now = data.now || {};
  var rng = data.range || {};
  var ser = data.series || {};
  META.forEach(function (m) {
    var name = m[0], unit = m[1];
    var el = document.getElementById('v_' + name);
    if (!el) return;
    var pair = fmt(name, unit, now[name]);
    if (pair === null) {
      var cpu = name === 'core0_pm' || name === 'core1_pm' || name === 'c5_pm';
      el.textContent = cpu ? '未启用运行时间统计' :
        name === 'c5_sram_kb' ? '等待 C5 内存上报' :
        (name === 'rssi' || name === 'band') ? '暂无上行信号数据' : '暂无采样';
      el.className = 'v unknown';
      el.title = name === 'core0_pm' || name === 'core1_pm' || name === 'c5_pm'
        ? '本固件未编译 FreeRTOS 运行时间统计，无法测量 CPU 占用'
        : '当前没有数据源';
    } else {
      el.innerHTML = esc(pair[0]) + (pair[1] ? '<small>' + esc(pair[1]) + '</small>' : '');
      el.className = 'v';
      el.title = '';
    }
    var r = document.getElementById('r_' + name);
    if (r) {
      var band = rng[name];
      if (band) {
        var a = fmt(name, unit, band[0]), b = fmt(name, unit, band[1]);
        r.textContent = (a && b) ? ('最低 ' + a[0] + ' · 最高 ' + b[0]) : '';
      } else { r.textContent = ''; }
    }
    if (ser[name]) draw(name, ser[name]);
  });
  var live = data.live || {};
  document.getElementById('conn').textContent =
    (live.streams || 0) + ' 条事件流 · ' + (live.conns || 0) + ' 个 HTTP 连接';
  lastOk = Date.now();
  document.getElementById('tick').className = 'sub';
}

var timer = null, busy = false;
function load() {
  if (busy || document.hidden ||
      (window.frameElement && window.frameElement.dataset.desktopActive === 'false')) return;
  busy = true;
  var url = '/api/monitor?series=' + SERIES.join(',');
  fetch(url, {cache: 'no-store'}).then(function (r) { return r.json(); }).then(function (d) {
    apply(d);
  }).catch(function () {
    var age = lastOk ? Math.round((Date.now() - lastOk) / 1000) : 0;
    var t = document.getElementById('tick');
    t.textContent = age ? ('数据已过期 ' + age + ' 秒') : '连接不上主板';
    t.className = 'sub stale';
  }).then(function () { busy = false; });
}

build();
load();
setInterval(function(){if(!document.hidden)load()}, 2000);
document.addEventListener('visibilitychange', function () { if (!document.hidden) load(); });
</script>
</main></div></div>
<script src="/shell.js"></script>
</body></html>)PAGE";

}  // namespace

namespace MonitorPage {

String html(const String& apIp, const String& apSsid, size_t clients) {
  String page(kPage);
  page.replace("@@UIHEAD@@", UiKit::head());
  page.replace("@@SHELL@@", UiKit::shell("/monitor", "系统监控", ""));
  page.replace("@@META@@", fieldMeta());
  page.replace("@@APIP@@", apIp);
  page.replace("@@APSSID@@", apSsid);
  page.replace("@@CLIENTS@@", String((unsigned)clients));
  return page;
}

String icon() {
  // A gauge: a slow link and a full heap are the two things this page exists to
  // make visible.
  return String(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 32 32\">"
      "<rect width=\"32\" height=\"32\" rx=\"7\" fill=\"#0c1116\"/>"
      "<path d=\"M7 22a9 9 0 1 1 18 0\" fill=\"none\" stroke=\"#38bdf8\" stroke-width=\"2\" "
      "stroke-linecap=\"round\"/>"
      "<path d=\"M16 22l5-6\" fill=\"none\" stroke=\"#e6edf3\" stroke-width=\"2\" "
      "stroke-linecap=\"round\"/>"
      "<circle cx=\"16\" cy=\"22\" r=\"1.8\" fill=\"#e6edf3\"/></svg>");
}

}  // namespace MonitorPage
