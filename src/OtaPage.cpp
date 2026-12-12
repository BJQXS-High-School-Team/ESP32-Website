#include "OtaPage.h"

#include "Cloud.h"
#include "Config.h"
#include "PortalPages.h"
#include "UiKit.h"

namespace {

const char kHead[] =
    "<!DOCTYPE html><html lang=zh-CN><head><meta charset=utf-8>"
    "<meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>固件更新 · IFLYTEK TRACE</title>"
    "<link rel=icon href='/favicon.svg'>"
    "@@UIHEAD@@"
    "<style>"
    /* 颜色全部来自 /ui.css。这一页原来自己实现了卡片、表格和按钮（.otawrap .card /
       table / button），于是它是全站唯一一个按钮圆角、卡片留白和表头都不一样的地方。
       现在只剩"这页确实没有别处能表达"的几条：进度条、上传控件的隐藏、消息颜色，
       以及信息表第一列的标签色（2026-12-12）。 */
    ".otawrap{max-width:760px;margin:0 auto;display:flex;flex-direction:column;gap:var(--s-4)}"
    ".otawrap code{font-family:var(--mono);font-size:12.5px;color:var(--accent)}"
    ".otawrap input[type=file]{display:none}"
    ".otawrap .bar{height:8px;border-radius:99px;background:var(--surface-2);overflow:hidden;margin:12px 0 6px}"
    ".otawrap .bar i{display:block;height:100%;width:0;background:var(--accent);transition:width .2s}"
    ".otawrap .msg{font-size:13px;min-height:20px;color:var(--dim)}"
    ".otawrap .msg.ok{color:var(--ok)}.otawrap .msg.err{color:var(--bad)}.otawrap .msg.warn{color:var(--warn)}"
    ".otawrap #info td:first-child{width:38%;color:var(--dim)}"
    "</style></head><body>@@SHELL@@<div class=otawrap>";

}  // namespace

namespace OtaPage {

String html() {
  String out;
  out.reserve(sizeof(kHead) + 4200);
  out += kHead;
  out += "<section class=card><h2>怎么更新</h2>"
           "<p class=hint>两种方式：从这台电脑直接传一个 <code>.bin</code>，"
           "或者让板子自己去仓库拉（服务器上的 <code>/api/fw/latest</code>）。"
           "写的是空闲那个槽，写坏了大不了再传一次。</p></section>";

  out += "<section class=card><h2>这台板子</h2><table class=table id=info>"
           "<tr><td>当前槽</td><td id=run>…</td></tr>"
           "<tr><td>固件版本</td><td id=ver>…</td></tr>"
           "<tr><td>槽大小</td><td id=slot>…</td></tr>"
           "<tr><td>下一个槽</td><td id=next>…</td></tr>"
           "<tr><td>编译于</td><td id=built>…</td></tr>"
           "</table></section>";

  out += "<section class=card><h2>传一个固件</h2>"
           "<div class=row><label class=btn for=file>选 .bin<input id=file type=file accept='.bin'"
           "></label><button class=btn id=go disabled>上传并重启</button>"
           "<span class=hint id=pick>还没选文件</span></div>"
           "<div class=bar><i id=bar></i></div><div class=msg id=up></div></section>";

  out += "<section class=card><h2>从仓库拉</h2>"
           "<p class=hint id=cloud>…</p>"
           "<div class=row style='margin-top:var(--s-3)'><button class='btn ghost' id=pull>检查并安装</button>"
           "<button class='btn ghost' id=ask>让 Agent 决定</button></div>"
           "<div class=msg id=pm></div></section>";

  out += "<section class=card><h2>注意</h2><div class=hint>"
           "<ul style='margin:0;padding-left:1.1em'>"
           "<li>上传期间别关页面：浏览器把整个文件直接灌进板子，断了就得重来。</li>"
           "<li>固件必须和这块板子的分区表配套（<code>partitions_ota.csv</code>，两个 4 MB 槽）；"
           "早期只有一个 6 MB 工厂槽的固件传上来会写不进去。</li>"
           "<li>拉固件走的是板子自己的上行，所以要能上外网；拉之前会比对服务器给的 sha256。</li>"
           "</ul></div></section>";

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
           "info()})();</script></div></main></div></div>"
           "<script src=\"/shell.js\"></script></body></html>";
  out.replace("@@UIHEAD@@", UiKit::head());
  out.replace("@@SHELL@@", UiKit::shell("/ota", "固件更新",
                                        "两种方式：传一个 .bin，或者让板子自己去仓库拉", ""));
  return out;
}

}  // namespace OtaPage
