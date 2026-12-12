#include "CloudPage.h"

#include "UiKit.h"

#include "Config.h"
#include "PageStore.h"
#include "PortalPages.h"

namespace {
// Shared chrome. This page used to bring its own little style sheet (.clwrap
// inputs, its own <h2>, a bare <table>), so it was the one screen that did not
// look like the rest of the site: no cards, unstyled notes, and a table with no
// header rule. It now uses the same components as every other page — .card,
// .card-h, .table, .btn, .input/.textarea, .hint, .badge — and keeps only the
// few rules those components cannot express (2026-12-12).
String shell(bool secure, const char* title, const char* body, size_t bodyLen) {
  String out;
  out.reserve(bodyLen + 1400);
  out += F("<!DOCTYPE html><html lang=zh-CN>");
  out += UiKit::head();
  out += F("<style>"
           "#cl{display:flex;flex-direction:column;gap:var(--s-4)}"
           "#cl .card>h2 .right{margin-left:auto;font-weight:400;color:var(--dim);font-size:var(--fs-xs)}"
           "#cl .card>h2 .btn{margin-left:auto}"
           "#cl .table td code{font-size:var(--fs-sm)}"
           "#cl .cfrow{display:flex;align-items:center;gap:var(--s-2);flex-wrap:wrap;padding:7px 0;"
           "border-bottom:1px dashed color-mix(in srgb,var(--line) 60%,transparent)}"
           "#cl .cfrow:last-child{border-bottom:0}"
           "#cl .cfrow .ops{margin-left:auto;display:flex;gap:var(--s-2)}"
           "#cl #atMinutes{width:5.5em;min-height:34px;padding:0 8px}"
           "#cl #src{min-height:340px;font-family:var(--mono);font-size:var(--fs-sm);line-height:1.55}"
           "</style></head><body>");
  out += UiKit::shell("/cloud", title,
                      secure ? "服务端密钥：手机令牌只在板子里" : "连接你自己的云端", "");
  out += F("<div id=cl>");
  out += body;
  out += F("</div></main></div></div><script src=\"/shell.js\"></script></body></html>");
  (void)secure;
  return out;
}

String humanBytes(size_t bytes) {
  if (bytes >= 1024) return String(static_cast<unsigned>(bytes / 1024)) + F(" KB");
  return String(static_cast<unsigned>(bytes)) + F(" B");
}
}  // namespace

namespace CloudPage {
String page(bool secure, const String& err) {
  String body;
  body.reserve(4200);
  body += F("<section class=card><h2>这个页面做什么</h2>"
            "<p class=hint>页面存在中继主机 <code>" CLOUD_HOST "</code> 上，断电不丢。"
            "点「载入」把页面拉到 PSRAM 里，之后由 <code>/p/&lt;名字&gt;</code> 提供；"
            "改完点「提交」就写回服务器。</p>");

  if (!Cloud::configured()) {
    body += F("<p class=err>这块板子没有 X-Board-Key。在 <code>include/Secrets.h</code> 里加 "
              "<code>SECRET_BOARD_KEY</code> 再编译一次，或者用 /setup 页面上的输入框。</p>");
  }
  if (!err.isEmpty()) {
    body += F("<p class=err>");
    body += err;
    body += F("</p>");
  }
  body += F("</section>");

  Cloud::Item items[CLOUD_LIST_MAX];
  size_t count = 0;
  String listErr;
  const bool listed = Cloud::list(items, CLOUD_LIST_MAX, count, listErr);
  if (!listed && err.isEmpty()) {
    body += F("<section class=card><p class=err>拉不到列表：");
    body += listErr;
    body += F("</p></section>");
  }

  // 冲突：只列出来，不替人挑。判定来自 /api/cloud/conflicts（与同步共用同一套
  // 决定表），每行两个按钮，一次只动这一个键，别的记录不碰。
  //
  // 两个批量按钮（6.8g）动的也是"此刻列在这里的这几条"：键由服务端现取清单
  // 用同一个 cl_plan() 算出来，所以按钮不会波及页面上没显示过的记录。确认框里
  // 连着条数一起问，免得手指一滑就替人做了决定。
  body += F("<section class=card><h2>同步冲突<span class=right id=cfCount></span></h2>"
            "<p class=hint>两边都改过的那几条。<b>用本地</b> 把板子这一份推上去，"
            "<b>用云端</b> 把服务器那一份拿下来覆盖本地。一次只动一行；"
            "下面两个批量按钮按同一个方向解掉<b>此刻列出的全部</b>。</p>"
            "<div id=cfList class=hint>读中…</div>"
            "<div class=row style='margin-top:var(--s-3)'><button class='btn sm ghost' id=cfReload>重新读一遍</button>"
            "<button class='btn sm ghost' id=cfAllLocal>全部用本地</button>"
            "<button class='btn sm ghost' id=cfAllRemote>全部用云端</button>"
            "<span id=cfMsg class=hint></span></div></section>");

  body += F("<script>\n"
            "var cfList=document.getElementById('cfList'),cfCount=document.getElementById('cfCount'),"
            "cfMsg=document.getElementById('cfMsg');\n"
            "function cfSay(t){ cfMsg.textContent=t; }\n"
            "function cfBytes(n){ return n>=1024 ? Math.round(n/102.4)/10+' KB' : n+' B'; }\n"
            "function cfWhen(s){ if(!s) return '未知'; var d=new Date(s*1000); return d.toLocaleString(); }\n"
            "function cfRow(it){\n"
            "  var row=document.createElement('div'); row.className='cfrow';\n"
            "  var name=document.createElement('code'); name.textContent=it.key;\n"
            "  var meta=document.createElement('span'); meta.className='hint';\n"
            "  meta.textContent=cfBytes(it.bytes)+' · 本地 '+cfWhen(it.local)+' · 云端 '+cfWhen(it.remote);\n"
            "  function pick(which,label){\n"
            "    var b=document.createElement('button'); b.className='btn sm ghost'; b.textContent=label;\n"
            "    b.addEventListener('click',function(){\n"
            "      b.disabled=true; cfSay('正在处理 '+it.key+' …');\n"
            "      fetch('/api/cloud/resolve',{method:'POST',headers:{'Content-Type':'application/json'},"
            "body:JSON.stringify({key:it.key,pick:which})})\n"
            "       .then(function(r){return r.json();})\n"
            "       .then(function(j){ if(j.ok){ cfSay('已用'+(which==='local'?'本地':'云端')+'解掉 '+it.key);"
            " cfLoad(); } else { cfSay(j.why||'没解掉'); b.disabled=false; } })\n"
            "       .catch(function(){ cfSay('网络断了，再试一次'); b.disabled=false; });\n"
            "    });\n"
            "    return b;\n"
            "  }\n"
            "  var ops=document.createElement('span'); ops.className='ops';\n"
            "  ops.appendChild(pick('local','用本地')); ops.appendChild(pick('remote','用云端'));\n"
            "  row.appendChild(name); row.appendChild(meta); row.appendChild(ops);\n"
            "  return row;\n"
            "}\n"
            "function cfLoad(){\n"
            "  cfMsg.textContent='';\n"
            "  fetch('/api/cloud/conflicts').then(function(r){return r.json();}).then(function(j){\n"
            "    cfCount.textContent = j.waiting ? '（'+j.waiting+' 条）' : '（没有）';\n"
            "    cfList.textContent='';\n"
            "    if(!j.waiting){ cfList.textContent='两边一致，没有等决定的条目。'; return; }\n"
            "    j.items.forEach(function(it){ cfList.appendChild(cfRow(it)); });\n"
            "  }).catch(function(){ cfList.textContent='读不到冲突清单'; });\n"
            "}\n"
            "document.getElementById('cfReload').addEventListener('click',cfLoad);\n"
            "function cfAll(which){\n"
            "  var label=(which==='local'?'本地':'云端');\n"
            "  if(!confirm('把此刻列出的每一条都按「'+label+'」解掉？\\n\\n键由板子自己数，不用手抄。')) return;\n"
            "  cfSay('正在批量处理…');\n"
            "  fetch('/api/cloud/resolve',{method:'POST',headers:{'Content-Type':'application/json'},"
            "body:JSON.stringify({all:1,pick:which})})\n"
            "   .then(function(r){return r.json();})\n"
            "   .then(function(j){\n"
            "     if(j.resolved){ cfSay('解掉 '+j.resolved+' 条'+(j.failed?('，还有 '+j.failed+' 条没动'+(j.message?('：'+j.message):'')):'')); cfLoad(); }\n"
            "     else { cfSay(j.message||'一条都没解开'); }\n"
            "   })\n"
            "   .catch(function(){ cfSay('网络断了，再试一次'); });\n"
            "}\n"
            "document.getElementById('cfAllLocal').addEventListener('click',function(){cfAll('local');});\n"
            "document.getElementById('cfAllRemote').addEventListener('click',function(){cfAll('remote');});\n"
            "cfLoad();\n"
            "</script>");

  body += F("<section class=card><h2>定时同步<span class=right id=atCount></span></h2>"
            "<p class=hint>让它自己跑，而不是每次想起来点一下。默认关：一轮同步要开一条 TLS "
            "会话（约 38 KB 内部内存），它得和模型回合、备份导出一起分这点内存。"
            "模型正在跑、内存不够时会自己跳过并在日志里说明原因。</p>"
            "<div class=row><label class=label for=atMinutes>每</label>"
            "<input id=atMinutes class=input type=number min=0 max=1440 step=5>"
            "<label class=label>分钟</label>"
            "<button class='btn sm' id=atSave>保存</button>"
            "<button class='btn sm ghost' id=atOff>关掉</button>"
            "<span id=atMsg class=hint></span></div></section>");

  body += F("<script>\n"
            "var atMinutes=document.getElementById('atMinutes'),atMsg=document.getElementById('atMsg'),"
            "atCount=document.getElementById('atCount');\n"
            "function atSay(t){ atMsg.textContent=t; }\n"
            "function atShow(j){\n"
            "  if(!j){ return; }\n"
            "  var a=j.auto||{}; atMinutes.value=a.minutes||0;\n"
            "  atCount.textContent = a.minutes ? ('每 '+a.minutes+' 分钟，下一轮约 '+a.nextIn+' 秒后') : '关着';\n"
            "}\n"
            "function atPost(n){\n"
            "  atSay('正在保存…');\n"
            "  fetch('/api/cloud/auto',{method:'POST',headers:{'Content-Type':'application/json'},"
            "body:JSON.stringify({minutes:n})})\n"
            "   .then(function(r){return r.json();})\n"
            "   .then(function(j){ if(j.ok){ atSay(n?('已设为每 '+n+' 分钟'):'已关掉');"
            " fetch('/api/cloud').then(function(r){return r.json();}).then(atShow); }"
            " else { atSay(j.message||'没保存成功'); } })\n"
            "   .catch(function(){ atSay('网络断了，再试一次'); });\n"
            "}\n"
            "document.getElementById('atSave').addEventListener('click',function(){"
            " atPost(parseInt(atMinutes.value||'0',10)||0); });\n"
            "document.getElementById('atOff').addEventListener('click',function(){ atPost(0); });\n"
            "fetch('/api/cloud').then(function(r){return r.json();}).then(atShow)"
            ".catch(function(){ atSay('读不到同步状态'); });\n"
            "</script>");

  body += F("<section class=card><h2>服务器上的页面<span class=right>");
  if (listed) {
    body += F("共 ");
    body += String(static_cast<unsigned>(count));
    body += F(" 个");
  }
  // Nothing on this board hands the browser a cacheable copy any more (every
  // could hand back the same bytes; the timestamp makes the browser treat this
  // as a different URL and the board re-renders from the server's answer.
  body += F("<button class='btn sm ghost' style='margin-left:var(--s-3)'"
            " onclick=\"location.href='/cloud?r='+Date.now()\">刷新</button></span></h2>");
  if (listed && count == 0) {
    body += F("<div class=empty><b>还没有页面</b><span class=hint>下面新建一个，或者从板上页面里提交一个上去。</span></div>");
  } else if (listed) {
    body += F("<table class=table><tr><th>名字</th><th>大小</th><th>板上</th><th></th></tr>");
    for (size_t i = 0; i < count; ++i) {
      const Cloud::Item& it = items[i];
      body += F("<tr><td><code>");
      body += PortalPages::escape(it.name);
      body += F("</code></td><td class=num>");
      body += humanBytes(it.bytes);
      body += F("</td><td>");
      String local;
      body += PageStore::get(it.name, local) ? F("<span class='badge ok'>已载入</span>")
                                            : F("<span class=badge>未载入</span>");
      body += F("</td><td class=row style='justify-content:flex-end'>"
                "<a class='btn sm' href=\"/cloud/load?name=");
      body += PortalPages::escape(it.name);
      body += F("\">载入</a>"
                "<a class='btn sm ghost' href=\"/cloud/edit?name=");
      body += PortalPages::escape(it.name);
      body += F("\">编辑</a>"
                "<a class='btn sm ghost' href=\"/p/");
      body += PortalPages::escape(it.name);
      body += F("\" target=_blank>看</a></td></tr>");
    }
    body += F("</table>");
  }
  body += F("</section>");

  body += F("<section class=card><h2>新建一个页面</h2>"
            "<form class=row method=post action=\"/cloud/save\">"
            "<input class=input type=text name=name placeholder='名字，例如 demo' maxlength=24 required"
            " style='max-width:320px'>"
            "<button class='btn' type=submit>新建并编辑</button></form>"
            "<p class=hint>名字只能用 <code>a-z 0-9 . _ -</code>，最多 24 个字符；"
            "同名会覆盖。</p></section>");
  return shell(secure, "网页仓库", body.c_str(), body.length());
}

String editor(bool secure, const String& name, const Cloud::Item& item, const char* html,
              size_t len, bool fromServer) {
  String body;
  body.reserve(len + 2600);
  body += F("<section class=card><h2>编辑 <code>");
  body += PortalPages::escape(name);
  body += F("</code>");
  if (fromServer) {
    body += F("<span class=right>服务器上 ");
    body += humanBytes(item.bytes);
    body += F("</span>");
  }
  body += F("</h2><p class=hint>");
  if (fromServer) {
    body += F("改完点「提交到服务器」就覆盖服务器那一份。");
  } else {
    body += F("这是新页面，写点 HTML 然后提交。");
  }
  body += F(" 提交后同一份内容会同时留在 PSRAM 里，由 <code>");
  body += F("/p/");
  body += PortalPages::escape(name);
  body += F("</code> 提供。</p>");
  body += F("<textarea class=textarea id=src name=html spellcheck=false>");
  if (len > 0) {
    String escaped;
    escaped.reserve(len + 32);
    for (size_t i = 0; i < len; ++i) {
      const char c = html[i];
      if (c == '&') escaped += F("&amp;");
      else if (c == '<') escaped += F("&lt;");
      else if (c == '>') escaped += F("&gt;");
      else escaped += c;
    }
    body += escaped;
  }
  body += F("</textarea>");
  body += F("<div class=row style='margin-top:var(--s-3)'><button class='btn primary' id=save>提交到服务器</button>"
            "<a class='btn ghost' href=\"/cloud\">返回仓库</a>"
            "<a class='btn ghost' href=\"/p/");
  body += PortalPages::escape(name);
  body += F("\" target=_blank>看当前效果</a><span id=msg class=hint></span></div></section>");
  // The document is POSTed as the raw body, so the size limit is the relay's
  // 512 KB rather than the form parser's few hundred bytes.
  body += F("<script>\n"
            "var btn=document.getElementById('save'),msg=document.getElementById('msg'),"
            "src=document.getElementById('src');\n"
            "btn.addEventListener('click',function(){\n"
            "  btn.disabled=true;msg.textContent='上传中…';\n"
            "  fetch('/cloud/save?name=");
  body += PortalPages::escape(name);
  body += F("',{method:'POST',headers:{'Content-Type':'text/html; charset=utf-8'},body:src.value})\n"
            "   .then(function(r){return r.json();})\n"
            "   .then(function(j){ if(j.ok){ msg.textContent='已保存 '+j.bytes+' 字节';\n"
            "       setTimeout(function(){location.href='/p/");
  body += PortalPages::escape(name);
  body += F("';},500); } else { msg.textContent=j.message||'上传失败'; btn.disabled=false; } })\n"
            "   .catch(function(){ msg.textContent='网络断了，再试一次'; btn.disabled=false; });\n"
            "});\n"
            "</script>");
  return shell(secure, "编辑页面", body.c_str(), body.length());
}
}  // namespace CloudPage
