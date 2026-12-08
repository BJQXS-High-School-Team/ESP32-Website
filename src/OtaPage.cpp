#include "OtaPage.h"

#include "Cloud.h"
#include "Config.h"
#include "PortalPages.h"

namespace {

const char kHead[] =
    "<!DOCTYPE html><html lang=zh-CN><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>固件更新 · IFLYTEK TRACE</title>"
    "<link rel=icon href='/favicon.svg'>"
    "<style>"
    ":root{--bg:#0b1220;--card:#111a2b;--line:#1e2a3d;--line2:#2b3a52;"
    "--txt:#e6edf6;--dim:#8b97a8;--acc:#4cc2ff;--ok:#3ddc97;--warn:#ffb454;--err:#ff6b6b}"
    "*{box-sizing:border-box}"
    "body{margin:0;background:var(--bg);color:var(--txt);"
    "font:14px/1.65 system-ui,-apple-system,'Segoe UI','PingFang SC','Microsoft YaHei',sans-serif}"
    "header{display:flex;gap:14px;align-items:baseline;padding:14px 18px;border-bottom:1px solid var(--line);"
    "flex-wrap:wrap}"
    "header b{font-weight:650;letter-spacing:.02em}"
    "header a{color:var(--dim);text-decoration:none;font-size:13px}"
    "header a:hover{color:var(--acc)}"
    "main{max-width:760px;margin:0 auto;padding:22px 18px 60px}"
    "h1{font-size:20px;margin:0 0 6px}"
    "h2{font-size:15px;margin:26px 0 10px;color:#c8d4e4}"
    ".note{color:var(--dim);font-size:13px}"
    ".card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:16px;margin:12px 0}"
    "table{width:100%;border-collapse:collapse;font-size:13px}"
    "td{padding:5px 0;border-bottom:1px solid var(--line)}"
    "td:first-child{color:var(--dim);width:38%}"
    "code{font-family:ui-monospace,Consolas,monospace;font-size:12.5px;color:#bfe3ff}"
    "input[type=file]{display:none}"
    "button,.btn{background:var(--acc);color:#04121b;border:0;border-radius:9px;padding:9px 14px;"
    "font:inherit;font-weight:600;cursor:pointer;display:inline-block;text-decoration:none}"
    "button.ghost,.btn.ghost{background:#1b2531;color:var(--txt);border:1px solid var(--line2)}"
    "button:disabled{opacity:.5;cursor:default}"
    ".row{display:flex;gap:10px;align-items:center;flex-wrap:wrap}"
    ".bar{height:8px;border-radius:99px;background:#16233c;overflow:hidden;margin:12px 0 6px}"
    ".bar i{display:block;height:100%;width:0;background:linear-gradient(90deg,#2b8fd6,#4cc2ff);"
    "transition:width .2s}"
    ".msg{font-size:13px;min-height:20px}"
    ".msg.ok{color:var(--ok)}.msg.err{color:var(--err)}.msg.warn{color:var(--warn)}"
    "</style></head><body>";

}  // namespace

namespace OtaPage {

String html() {
  String out;
  out.reserve(sizeof(kHead) + 4200);
  out += kHead;
  out += "<header><b>IFLYTEK TRACE</b>"
           "<a href='" SITE_ORIGIN "/'>看板</a>"
           "<a href='" SITE_ORIGIN "/cloud'>网页仓库</a>"
           "<a href='" SITE_ORIGIN "/p'>网页</a>"
           "<a href='" SITE_ORIGIN "/agent'>Agent</a>"
           "<a href='" SITE_ORIGIN "/setup'>配置</a></header><main>";

  out += "<h1>固件更新</h1>"
           "<div class=note>两种方式：从这台电脑直接传一个 <code>.bin</code>，"
           "或者让板子自己去仓库拉（服务器上的 <code>/api/fw/latest</code>）。"
           "写的是空闲那个槽，写坏了大不了再传一次。</div>";

  out += "<h2>这台板子</h2><div class=card><table id=info>"
           "<tr><td>当前槽</td><td id=run>…</td></tr>"
           "<tr><td>固件版本</td><td id=ver>…</td></tr>"
           "<tr><td>槽大小</td><td id=slot>…</td></tr>"
           "<tr><td>下一个槽</td><td id=next>…</td></tr>"
           "<tr><td>编译于</td><td id=built>…</td></tr>"
           "</table></div>";

  out += "<h2>传一个固件</h2><div class=card>"
           "<div class=row><label class=btn for=file>选 .bin<input id=file type=file accept='.bin'"
           "></label><button id=go disabled>上传并重启</button>"
           "<span class=note id=pick>还没选文件</span></div>"
           "<div class=bar><i id=bar></i></div><div class=msg id=up></div></div>";

  out += "<h2>从仓库拉</h2><div class=card>"
           "<div class=note id=cloud>…</div>"
           "<div class=row style='margin-top:10px'><button id=pull class=ghost>检查并安装</button>"
           "<button id=ask class=ghost>让 Agent 决定</button></div>"
           "<div class=msg id=pm></div></div>";

  out += "<h2>注意</h2><div class=card class=note>"
           "<div class=note>· 上传期间别关页面：浏览器把整个文件直接灌进板子，断了就得重来。<br>"
           "· 固件必须和这块板子的分区表配套（<code>partitions_ota.csv</code>，两个 4 MB 槽）；"
           "早期只有一个 6 MB 工厂槽的固件传上来会写不进去。<br>"
           "· 拉固件走的是板子自己的上行，所以要能上外网；拉之前会比对服务器给的 sha256。</div>"
           "</div>";

  out += "<script>(function(){"
           "var $=function(id){return document.getElementById(id)};"
           "function fmt(n){return n>1048576?(n/1048576).toFixed(1)+' MB':Math.round(n/1024)+' KB'}"
           "function info(){fetch('/api/ota',{cache:'no-store'}).then(function(r){return r.json()})"
           ".then(function(s){$('run').textContent=s.running||'-';$('ver').textContent=s.version||'-';"
           "$('slot').textContent=fmt(s.slot_bytes||0);$('next').textContent=(s.next_slot||'-')+' · '+fmt(s.next_bytes||0);"
           "$('built').textContent=s.build||'-'}).catch(function(){})}"
           "var file=null,inFlight=false;"
           "$('file').addEventListener('change',function(){file=this.files&&this.files[0]||null;"
           "$('go').disabled=!file;$('pick').textContent=file?file.name+' · '+fmt(file.size):'还没选文件'});"
           // The upload has to be an XHR: fetch() cannot report progress, and a
           // 1.2 MB POST over the hotspot takes long enough to need it.
           "$('go').addEventListener('click',function(){if(!file||inFlight)return;inFlight=true;"
           "$('go').disabled=true;$('up').className='msg';$('up').textContent='正在上传…';"
           "var x=new XMLHttpRequest();x.open('POST','/api/ota');"
           "x.upload.onprogress=function(e){if(e.lengthComputable){var p=Math.round(e.loaded*100/e.total);"
           "$('bar').style.width=p+'%';$('up').textContent='已传 '+p+'%（'+fmt(e.loaded)+' / '+fmt(e.total)+'）'}};"
           "x.onload=function(){var ok=x.status===200;var body=x.responseText||'';"
           "$('up').className='msg '+(ok?'ok':'err');$('up').textContent=ok?'写好了，板子正在重启…':'失败：'+body.slice(0,200);"
           "if(ok){$('bar').style.width='100%';setTimeout(function(){location.href='/';},6000)}"
           "inFlight=false;$('go').disabled=false};"
           "x.onerror=function(){$('up').className='msg err';$('up').textContent='连接断了，再试一次';inFlight=false;$('go').disabled=false};"
           "x.send(file)});"
           "$('pull').addEventListener('click',function(){"
           "if(!confirm('让板子从仓库拉最新固件并重启？过程中热点会断一下。'))return;"
           "$('pm').className='msg';$('pm').textContent='板子正在下载并校验…';"
           "fetch('/api/ota/pull',{method:'POST',cache:'no-store'}).then(function(r){return r.json()})"
           ".then(function(j){$('pm').className='msg '+(j.ok?'ok':'err');"
           "$('pm').textContent=j.ok?('已安装 '+(j.version||'')+'，正在重启…'):('没装上：'+(j.message||''));"
           "if(j.ok)setTimeout(function(){location.reload()},20000)}).catch(function(e){"
           "$('pm').className='msg err';$('pm').textContent='请求失败：'+e})});"
           "$('ask').addEventListener('click',function(){location.href='/agent?q='+encodeURIComponent("
           "'检查仓库里有没有新固件，有就 OTA 升级，然后告诉我版本号')});"
           "fetch('/api/status',{cache:'no-store'}).then(function(r){return r.json()}).then(function(s){"
           "var c=s.cloud||{};$('cloud').textContent=c.ready?('仓库：'+c.host+' · 已配 key'):"
           "'仓库没配 key（include/Secrets.h 里的 SECRET_BOARD_KEY），只能手动传固件'}).catch(function(){});"
           "info()})();</script></body></html>";
  return out;
}

}  // namespace OtaPage
