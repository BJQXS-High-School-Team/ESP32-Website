#include "CloudPage.h"

#include "Config.h"
#include "PageStore.h"
#include "PortalPages.h"

namespace {
// Shared chrome: both screens are part of the board's own site, so the nav links
// stay on http://www.iflytek.com/... like every other page (README §6).
String shell(bool secure, const char* title, const char* body, size_t bodyLen) {
  String out;
  out.reserve(bodyLen + 2200);
  out += F("<!DOCTYPE html><html lang=zh-CN><head><meta charset=utf-8>"
           "<meta name=viewport content='width=device-width,initial-scale=1'>"
           "<title>");
  out += title;
  out += F("</title><style>"
           ":root{--bg:#0b1220;--panel:#141c2b;--line:#243044;--line2:#2f3f5a;--txt:#dbe4f3;"
           "--dim:#93a2bb;--acc:#5ad1ff;--ok:#6ee7a8;--warn:#ffcb6b;--err:#ff7b72}"
           "*{box-sizing:border-box}"
           "body{margin:0;background:var(--bg);color:var(--txt);"
           "font:14px/1.55 ui-sans-serif,-apple-system,'Segoe UI',Roboto,sans-serif}"
           "header{display:flex;align-items:center;gap:10px;flex-wrap:wrap;padding:10px 14px;"
           "border-bottom:1px solid var(--line);background:#0d1526;position:sticky;top:0;z-index:5}"
           "header b{font-size:14px}header .sp{flex:1}"
           ".nav{display:flex;gap:6px;flex-wrap:wrap}"
           ".nav a{color:var(--dim);text-decoration:none;border:1px solid var(--line);border-radius:9px;"
           "padding:5px 9px;font-size:12.5px}"
           ".nav a.cur{color:#04121b;background:var(--acc);border-color:var(--acc);font-weight:600}"
           "main{max-width:980px;margin:0 auto;padding:14px}"
           "h1{font-size:17px;margin:4px 0 10px}h2{font-size:14px;margin:18px 0 8px;color:var(--dim)}"
           "table{width:100%;border-collapse:collapse;font-size:13px}"
           "th,td{text-align:left;padding:7px 8px;border-bottom:1px solid var(--line)}"
           "th{color:var(--dim);font-weight:500}"
           "a{color:var(--acc)}"
           ".row{display:flex;gap:8px;flex-wrap:wrap;align-items:center}"
           "input,textarea,button{font:inherit}"
           "input[type=text]{background:#0f1728;color:var(--txt);border:1px solid var(--line2);"
           "border-radius:9px;padding:7px 10px;min-width:180px}"
           "button,.btn{background:var(--acc);color:#04121b;border:0;border-radius:9px;"
           "padding:7px 12px;font-weight:600;cursor:pointer;text-decoration:none;display:inline-block}"
           "button.ghost,.btn.ghost{background:#1b2531;color:var(--txt);border:1px solid var(--line2);"
           "font-weight:500}"
           "textarea{width:100%;min-height:52vh;background:#0f1728;color:var(--txt);"
           "border:1px solid var(--line2);border-radius:10px;padding:10px;"
           "font:12.5px/1.5 ui-monospace,SFMono-Regular,Menlo,Consolas,monospace}"
           ".note{color:var(--dim);font-size:12.5px;margin:6px 0}"
           ".err{color:var(--warn);border:1px solid #4a3a1c;background:#241c0e;border-radius:9px;"
           "padding:8px 10px;margin:8px 0}"
           ".tag{font-size:11.5px;color:var(--dim);border:1px solid var(--line);border-radius:7px;padding:1px 6px}"
           "</style></head><body>");
  out += F("<header><b>网页仓库</b><span class=sp></span><nav class=nav>"
           "<a href=\"" SITE_ORIGIN "/\">首页</a>"
           "<a href=\"" SITE_ORIGIN "/cloud\" class=cur>网页仓库</a>"
           "<a href=\"" SITE_ORIGIN "/p\">板上页面</a>"
           "<a href=\"" SITE_ORIGIN "/agent\">Agent</a>"
           "<a href=\"" SITE_ORIGIN "/setup\">设置</a></nav></header><main>");
  out += body;
  out += F("</main></body></html>");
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
  body.reserve(3600);
  body += F("<h1>网页仓库</h1>"
            "<div class=note>页面存在中继主机 <code>" CLOUD_HOST "</code> 上，断电不丢。"
            "点「载入」把页面拉到 PSRAM 里，之后由 <code>/p/&lt;名字&gt;</code> 提供；"
            "改完点「提交」就写回服务器。</div>");

  if (!Cloud::configured()) {
    body += F("<div class=err>这块板子没有 X-Board-Key。在 <code>include/Secrets.h</code> 里加 "
              "<code>SECRET_BOARD_KEY</code> 再编译一次，或者用 /setup 页面上的输入框。</div>");
  }
  if (!err.isEmpty()) {
    body += F("<div class=err>");
    body += err;
    body += F("</div>");
  }

  Cloud::Item items[CLOUD_LIST_MAX];
  size_t count = 0;
  String listErr;
  const bool listed = Cloud::list(items, CLOUD_LIST_MAX, count, listErr);
  if (!listed && err.isEmpty()) {
    body += F("<div class=err>拉不到列表：");
    body += listErr;
    body += F("</div>");
  }

  // 冲突：只列出来，不替人挑。判定来自 /api/cloud/conflicts（与同步共用同一套
  // 决定表），每行两个按钮，一次只动这一个键，别的记录不碰。
  //
  // 两个批量按钮（6.8g）动的也是"此刻列在这里的这几条"：键由服务端现取清单
  // 用同一个 cl_plan() 算出来，所以按钮不会波及页面上没显示过的记录。确认框里
  // 连着条数一起问，免得手指一滑就替人做了决定。
  body += F("<h2>同步冲突 <span id=cfCount class=dim></span></h2>"
            "<div class=note>两边都改过的那几条。<b>用本地</b> 把板子这一份推上去，"
            "<b>用云端</b> 把服务器那一份拿下来覆盖本地。一次只动一行；"
            "下面两个批量按钮按同一个方向解掉<b>此刻列出的全部</b>。</div>"
            "<div id=cfList class=note>读中…</div>"
            "<div class=row><button class=ghost id=cfReload>重新读一遍</button>"
            "<button class=ghost id=cfAllLocal>全部用本地</button>"
            "<button class=ghost id=cfAllRemote>全部用云端</button>"
            "<span id=cfMsg class=dim></span></div>");

  body += F("<script>\n"
            "var cfList=document.getElementById('cfList'),cfCount=document.getElementById('cfCount'),"
            "cfMsg=document.getElementById('cfMsg');\n"
            "function cfSay(t){ cfMsg.textContent=t; }\n"
            "function cfBytes(n){ return n>=1024 ? Math.round(n/102.4)/10+' KB' : n+' B'; }\n"
            "function cfWhen(s){ if(!s) return '未知'; var d=new Date(s*1000); return d.toLocaleString(); }\n"
            "function cfRow(it){\n"
            "  var row=document.createElement('div'); row.className='row';\n"
            "  var name=document.createElement('code'); name.textContent=it.key;\n"
            "  var meta=document.createElement('span'); meta.className='dim';\n"
            "  meta.textContent=cfBytes(it.bytes)+' · 本地 '+cfWhen(it.local)+' · 云端 '+cfWhen(it.remote);\n"
            "  function pick(which,label){\n"
            "    var b=document.createElement('button'); b.className='ghost'; b.textContent=label;\n"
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
            "  row.appendChild(name); row.appendChild(meta);\n"
            "  row.appendChild(pick('local','用本地')); row.appendChild(pick('remote','用云端'));\n"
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

  body += F("<h2>定时同步 <span id=atCount class=dim></span></h2>"
            "<div class=note>让它自己跑，而不是每次想起来点一下。默认关：一轮同步要开一条 TLS "
            "会话（约 38 KB 内部内存），它得和模型回合、备份导出一起分这点内存。"
            "模型正在跑、内存不够时会自己跳过并在日志里说明原因。</div>"
            "<div class=row><label>每 <input id=atMinutes type=number min=0 max=1440 step=5 "
            "style='width:5em'> 分钟</label>"
            "<button class=ghost id=atSave>保存</button>"
            "<button class=ghost id=atOff>关掉</button>"
            "<span id=atMsg class=dim></span></div>");

  body += F("<script>\n"
            "var atMinutes=document.getElementById('atMinutes'),atMsg=document.getElementById('atMsg'),"
            "atCount=document.getElementById('atCount');\n"
            "function atSay(t){ atMsg.textContent=t; }\n"
            "function atShow(j){\n"
            "  if(!j){ return; }\n"
            "  var a=j.auto||{}; atMinutes.value=a.minutes||0;\n"
            "  atCount.textContent = a.minutes ? ('（每 '+a.minutes+' 分钟，下一轮约 '+a.nextIn+' 秒后）') : '（关着）';\n"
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

  body += F("<h2>服务器上的页面");
  if (listed) {
    body += F("（");
    body += String(static_cast<unsigned>(count));
    body += F(" 个）");
  }
  // Nothing on this board hands the browser a cacheable copy any more (every
  // could hand back the same bytes; the timestamp makes the browser treat this
  // as a different URL and the board re-renders from the server's answer.
  body += F("<button class=ghost style='margin-left:10px'"
            " onclick=\"location.href='/cloud?r='+Date.now()\">刷新</button></h2>");
  if (listed && count == 0) {
    body += F("<div class=note>还没有页面。下面新建一个，或者从板上页面里提交一个上去。</div>");
  } else if (listed) {
    body += F("<table><tr><th>名字</th><th>大小</th><th>板上</th><th></th></tr>");
    for (size_t i = 0; i < count; ++i) {
      const Cloud::Item& it = items[i];
      body += F("<tr><td><code>");
      body += PortalPages::escape(it.name);
      body += F("</code></td><td>");
      body += humanBytes(it.bytes);
      body += F("</td><td>");
      String local;
      body += PageStore::get(it.name, local) ? F("已载入") : F("<span class=tag>未载入</span>");
      body += F("</td><td class=row>"
               "<a class=btn href=\"" SITE_ORIGIN "/cloud/load?name=");
      body += PortalPages::escape(it.name);
      body += F("\">载入</a>"
                "<a class=\"btn ghost\" href=\"" SITE_ORIGIN "/cloud/edit?name=");
      body += PortalPages::escape(it.name);
      body += F("\">编辑</a>"
                "<a class=\"btn ghost\" href=\"" SITE_ORIGIN "/p/");
      body += PortalPages::escape(it.name);
      body += F("\" target=_blank>看</a></td></tr>");
    }
    body += F("</table>");
  }

  body += F("<h2>新建一个页面</h2>"
            "<form class=row method=post action=\"" SITE_ORIGIN "/cloud/save\">"
            "<input type=text name=name placeholder='名字，例如 demo' maxlength=24 required>"
            "<button type=submit>新建并编辑</button></form>"
            "<div class=note>名字只能用 <code>a-z 0-9 . _ -</code>，最多 24 个字符；"
            "同名会覆盖。</div>");
  return shell(secure, "网页仓库", body.c_str(), body.length());
}

String editor(bool secure, const String& name, const Cloud::Item& item, const char* html,
              size_t len, bool fromServer) {
  String body;
  body.reserve(len + 2600);
  body += F("<h1>编辑 <code>");
  body += PortalPages::escape(name);
  body += F("</code></h1><div class=note>");
  if (fromServer) {
    body += F("内容来自服务器的 ");
    body += humanBytes(item.bytes);
    body += F("，改完点「提交到服务器」就覆盖它。");
  } else {
    body += F("这是新页面，写点 HTML 然后提交。");
  }
  body += F(" 提交后同一份内容会同时留在 PSRAM 里，由 <code>");
  body += F(SITE_ORIGIN "/p/");
  body += PortalPages::escape(name);
  body += F("</code> 提供。</div>");
  body += F("<textarea id=src name=html spellcheck=false>");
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
  body += F("<div class=row style='margin-bottom:10px'><button id=save>提交到服务器</button>"
            "<a class=\"btn ghost\" href=\"" SITE_ORIGIN "/cloud\">返回仓库</a>"
            "<a class=\"btn ghost\" href=\"" SITE_ORIGIN "/p/");
  body += PortalPages::escape(name);
  body += F("\" target=_blank>看当前效果</a><span id=msg class=dim></span></div>");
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
