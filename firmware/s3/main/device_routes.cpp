#include "device_routes.h"
#include "native_io.h"
#include "native_stream.h"
#include "C5Link.h"
#include "AgentTools.h"
#include "AgentSession.h"
#include "AiClient.h"
#include "ChatStore.h"
#include "ImageStore.h"
#include "PageStore.h"
#include "PortalPages.h"
#include "RoutePolicy.h"
#include "DomainPolicy.h"
#include "sta_egress.h"
#include "PortalCerts.h"
#include "UiKit.h"
#include "UserService.h"
#include <new>

namespace {
CaptureLog* diagnostics=nullptr;
String page(const char* path,const char* title,const char* content){
    String html="<!doctype html><html lang=zh-CN><meta charset=utf-8><title>";
    html+=title;html+="</title>";html+=UiKit::head();html+="<body>";
    html+=UiKit::shell(path,title,"");html+=content;
    html+="</main></div></div><script src=/shell.js></script></body></html>";
    return html;
}
const char music[]=R"HTML(
<style>
.player{max-width:800px;margin:auto}.player .card{padding:22px;margin:14px 0}.player audio{width:100%;margin:18px 0}.player .row{display:flex;gap:10px;flex-wrap:wrap;align-items:center}.player input[type=search]{min-width:12em;flex:1}.player h2{overflow-wrap:anywhere;font-size:1.35rem}.queue{padding:0;list-style:none}.queue li{padding:9px 0;display:flex;gap:8px;border-bottom:1px solid var(--line)}.track{flex:1;text-align:left;background:transparent;color:inherit;border:0;font:inherit;overflow-wrap:anywhere;cursor:pointer}.track[aria-current=true]{color:var(--mint);font-weight:700}
</style>
<section class=player><div class=card><div class=hint id=count>播放队列</div><h2 id=now>选择音频开始播放</h2>
<audio id=audio controls preload=metadata></audio><div class=row><button class=btn id=back>上一首</button><button class=btn id=next>下一首</button><select id=mode aria-label=播放模式><option>列表循环</option><option>单曲循环</option><option>随机播放</option></select></div></div>
<div class=card><div class=row><label class="btn p">添加音频<input hidden id=files type=file accept="audio/*" multiple></label><input id=filter type=search placeholder="搜索播放队列"><button class=btn id=clear>清空</button></div>
<p class=hint>支持拖入多个音频文件。歌曲只保存在这台浏览器里，退出设备账号后仍可用。</p><div role=status id=hint></div><ol class=queue id=list></ol></div></section>
<script>
(()=>{
const $=id=>document.getElementById(id),audio=$('audio');let songs=[],i=-1,src='',db;
function render(){let list=$('list');list.replaceChildren();$('count').textContent=`播放队列 · ${songs.length} 首`;
songs.forEach((f,k)=>{if(!f.name.toLowerCase().includes($('filter').value.toLowerCase()))return;
let li=document.createElement('li'),b=document.createElement('button'),del=document.createElement('button');b.className='track';b.textContent=(k+1)+'　'+f.name;b.setAttribute('aria-current',String(i===k));b.onclick=()=>play(k);del.className='btn';del.textContent='移除';del.onclick=()=>{if(i===k)stop();else if(i>k)i--;songs.splice(k,1);save();render()};li.append(b,del);list.append(li)})}
function stop(){audio.pause();audio.removeAttribute('src');audio.load();if(src)URL.revokeObjectURL(src);src='';i=-1;$('now').textContent='选择音频开始播放'}
function play(k){if(!songs.length)return;stop();i=(k+songs.length)%songs.length;src=URL.createObjectURL(songs[i]);audio.src=src;$('now').textContent=songs[i].name;audio.play().catch(()=>{$('hint').textContent='请点击播放，或检查浏览器支持的音频格式'});render()}
function next(){play($('mode').selectedIndex===2?Math.floor(Math.random()*songs.length):i+1)}
$('back').onclick=()=>play(i<0?0:i-1);$('next').onclick=next;audio.onended=()=>{if($('mode').selectedIndex===1)play(i);else next()};$('filter').oninput=render;
function save(){if(!db)return;let tx=db.transaction('queue','readwrite');tx.objectStore('queue').put(songs,'files');tx.onabort=()=>{$('hint').textContent='浏览器存储空间不足，当前列表仅本次有效'}}
function add(files){songs.push(...Array.from(files).filter(f=>f.type.startsWith('audio/')));save();render()}
$('files').onchange=e=>{add(e.target.files);e.target.value=''};document.ondragover=e=>e.preventDefault();document.ondrop=e=>{e.preventDefault();add(e.dataTransfer.files)};
$('clear').onclick=()=>{if(confirm('清空本浏览器的音乐队列？')){songs=[];stop();save();render()}};
try{const req=indexedDB.open('esp-desk-music',1);req.onupgradeneeded=()=>req.result.createObjectStore('queue');req.onsuccess=()=>{db=req.result;let q=db.transaction('queue').objectStore('queue').get('files');q.onsuccess=()=>{if(!songs.length)songs=q.result||[];render()}};req.onerror=()=>{$('hint').textContent='当前列表仅本次有效'}}catch(e){$('hint').textContent='当前列表仅本次有效'}render();
})();</script>)HTML";
const char reader[]=R"HTML(<form class=card action=/web/r method=get><label>公开网页的 HTTPS 地址 <input name=url type=url required placeholder="https://"></label> <button class="btn p">读取正文</button><p>网址将提交给已配置的 DeepSeek 阅读服务。请勿填写含私密参数的地址。</p></form>)HTML";
}
bool initDeviceLog(){
    if(diagnostics)return true;
    void* memory=heap_caps_malloc(sizeof(CaptureLog),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!memory)return false;
    diagnostics=new(memory) CaptureLog();diagnostics->begin();return true;
}
CaptureLog* deviceLog(){return diagnostics;}
void noteDeviceEvent(const char* message){
    if(diagnostics)diagnostics->add(CAP_HTTP,"device","local",0,message,0);
}
bool deviceRoutes(const String& verb,const String& path,const String& query,const String& body,PortalRoutes::Response& out){
    using PortalRoutes::formValue;
    using PortalRoutes::bodyValue;
    bool post=verb=="POST";
    auto json=[&](String value,int code=200){out.code=code;out.body=std::move(value);out.contentType="application/json";return true;};
    if(path=="/ca.crt"){
        if(verb!="GET")return json("{}",405);
        nvs_handle_t handle=0;size_t length=0;
        if(nvs_open("portal_tls",NVS_READONLY,&handle)!=ESP_OK){
            // Without provisioned native HTTPS the capture portal owns 443.
            // Its bootstrap CA remains downloadable before signing in so the
            // alias can be trusted by a client that has not logged in yet.
            out.body=PORTAL_CA_PEM;out.contentType="application/x-x509-ca-cert";
            out.extraHeader="Content-Disposition: attachment; filename=esp32-capture-ca.crt\r\nCache-Control: no-store\r\n";return true;
        }
        esp_err_t result=nvs_get_str(handle,"cert",nullptr,&length);
        String cert;
        if(result==ESP_OK && length>1 && length<=8192){
            cert.resize(length);result=nvs_get_str(handle,"cert",cert.data(),&length);
        }else result=ESP_ERR_INVALID_SIZE;
        nvs_close(handle);
        if(result!=ESP_OK)return json("{}",500);
        cert.resize(length-1);out.body=std::move(cert);out.contentType="application/x-pem-file";
        out.extraHeader="Content-Disposition: attachment; filename=portal-certificate.pem\r\n";return true;
    }
    if(path=="/music/local" || path=="/music/local/"){out.body=page("/music","音乐",music);return true;}
    // /web and the rewritten proxy surface are handled by the authenticated
    // capture worker (CapturePortal::localRoute), never by this older reader.
    if(path=="/api/c5/fetch"){
        PsramString text;String error;
        bool ok=AgentTools::readArticle(formValue(query,"url"),text,error);
        if(path=="/api/c5/fetch")return json(String(R"({"ok":)")+(ok?"true":"false")+R"(,"bytes":)"+String(text.length())+"}",ok?200:502);
        out.code=ok?200:502;out.contentType="text/plain; charset=utf-8";
        out.body=ok?text.toString():error;return true;
    }
    if(path=="/api/net/bench"){
        if(verb!="GET" && !post)return json("{}",405);
        if(post && !startSdioBench())return json(R"({"ok":false,"message":"SDIO 忙或未就绪"})",409);
        if(post)noteDeviceEvent("开始 SDIO 回环测试");
        return json(sdioBenchStatus(),post?202:200);
    }
    if(path=="/api/mode"){
        if(verb!="GET")return json(R"({"ok":false,"message":"仅支持 GET"})",405);
        return json(String(R"({"mode":"ap","egress":"c5","wifi":)")+wifiStatus()+"}");
    }
    if(path=="/api/net/routes"){
        if(verb=="GET")return json(RoutePolicy::statusJson());
        if(verb!="POST" && verb!="PUT" && verb!="DELETE")return json(R"({"ok":false,"message":"仅支持 GET/POST/PUT/DELETE"})",405);
        String host=bodyValue(body,"host");
        if(host.isEmpty())host=formValue(query,"host");
        if(host.isEmpty())return json(R"({"ok":false,"message":"缺少 host"})",400);
        const String egress=bodyValue(body,"egress");
        const bool clear=verb=="DELETE" || egress.isEmpty() || egress=="clear";
        String why;
        if(clear){
            if(!RoutePolicy::clearRule(host,&why))return json(String(R"({"ok":false,"message":")")+PortalPages::jsonEscape(why)+R"("})",why.indexOf("host")>=0?400:500);
            noteDeviceEvent("删除出口规则");
            return json(String(R"({"ok":true,"message":"规则已删除","routes":)")+RoutePolicy::statusJson()+"}");
        }
        if(!RoutePolicy::setRule(host,egress,&why)){
            const bool invalid=why.startsWith("egress") || why.startsWith("host");
            return json(String(R"({"ok":false,"message":")")+PortalPages::jsonEscape(why)+R"("})",invalid?400:500);
        }
        noteDeviceEvent("设置出口规则");
        return json(String(R"({"ok":true,"message":"规则已保存","routes":)")+RoutePolicy::statusJson()+"}");
    }
    if(path=="/api/net/probe"){
        if(verb!="GET" && verb!="POST")return json(R"({"ok":false,"message":"仅支持 GET/POST"})",405);
        String url=formValue(query,"url");if(url.isEmpty())url=bodyValue(body,"url");
        if(url.isEmpty())return json(R"({"ok":false,"message":"缺少 url"})",400);
        String want=formValue(query,"egress");if(want.isEmpty())want=bodyValue(body,"egress");
        if(want.isEmpty())want="auto";
        String rawBytes=formValue(query,"bytes");if(rawBytes.isEmpty())rawBytes=bodyValue(body,"bytes");
        uint32_t maxBytes=rawBytes.isEmpty()?384:static_cast<uint32_t>(rawBytes.toInt());
        if(maxBytes==0)maxBytes=384;
        if(maxBytes>4096)maxBytes=4096;
        const bool headersOnly=formValue(query,"full")!="1" && bodyValue(body,"full")!="1";
        const RoutePolicy::ProbeResult result=RoutePolicy::probe(url,want,maxBytes,headersOnly);
        String text=R"({"ok":)";text+=result.ok?"true":"false";
        text+=R"(,"egress":")";text+=routeEgressName(result.used);
        text+=R"(","fell_back":)";text+=result.fellBack?"true":"false";
        text+=R"(,"source":")";text+=PortalPages::jsonEscape(result.source);
        text+=R"(","status":)";text+=static_cast<int>(result.status);
        text+=R"(,"bytes":)";text+=static_cast<unsigned>(result.bytes);
        text+=R"(,"ms":)";text+=static_cast<unsigned>(result.ms);
        text+=R"(,"first_line":")";text+=PortalPages::jsonEscape(result.firstLine);
        text+=R"(","message":")";text+=PortalPages::jsonEscape(result.message);
        text+=R"("})";
        return json(std::move(text));
    }
    if(path=="/api/net/sta"){
        if(verb=="GET")return json(staEgressJson());
        if(verb=="DELETE" || (verb=="POST" && bodyValue(body,"action")=="forget")){
            String text="{\"ok\":";text+=staEgressForget()?"true":"false";
            text+=",\"message\":\"STA 凭据已清除\",\"sta\":";
            text+=staEgressJson();text+="}";
            return json(std::move(text));
        }
        if(verb!="POST" && verb!="PUT")return json(R"({"ok":false,"message":"仅支持 GET/POST/PUT/DELETE"})",405);
        const String ssid=bodyValue(body,"ssid");
        String password=bodyValue(body,"password");if(password.isEmpty())password=bodyValue(body,"pass");
        if(ssid.isEmpty())return json(R"({"ok":false,"message":"缺少 ssid"})",400);
        String why;
        const bool ok=staEgressConfigure(ssid,password,&why);
        String text="{\"ok\":";text+=ok?"true":"false";
        text+=",\"message\":\"";text+=PortalPages::jsonEscape(ok?"已保存 STA 凭据，正在连接":why);
        text+="\",\"sta\":";text+=staEgressJson();text+="}";
        return json(std::move(text),ok?202:400);
    }
    if(path=="/api/net/domain"){
        // Optional whitelist mode.  The controls are administrator-only
        // (policy::control, not policy::member) and persist in NVS.
        if(verb=="GET")return json(DomainPolicy::statusJson());
        if(verb!="POST" && verb!="PUT" && verb!="DELETE")
            return json(R"({"ok":false,"message":"only GET/POST/PUT/DELETE"})",405);
        String action=bodyValue(body,"action");if(action.isEmpty())action=formValue(query,"action");
        String domain=bodyValue(body,"domain");if(domain.isEmpty())domain=formValue(query,"domain");
        String enabled=bodyValue(body,"enabled");if(enabled.isEmpty())enabled=formValue(query,"enabled");
        bool ok=false;
        int status=200;
        const char* message="";
        if(action=="clear"){
            ok=DomainPolicy::clear();
            message=ok?"domain rules cleared":"failed to persist domain rules";
            if(!ok)status=500;
        }else if(!domain.isEmpty() && (verb=="DELETE" || action=="remove")){
            ok=DomainPolicy::remove(domain);
            message=ok?"domain removed":"domain not found";
            if(!ok)status=404;
        }else if(!domain.isEmpty()){
            ok=DomainPolicy::add(domain);
            message=ok?"domain saved":"invalid or full domain list";
            if(!ok)status=400;
        }else{
            bool on=enabled=="1" || enabled=="true" || enabled=="on" || action=="enable";
            bool off=enabled=="0" || enabled=="false" || enabled=="off" || action=="disable";
            if(!on && !off){
                ok=false;status=400;message="provide domain or enabled=0/1";
            }else{
                ok=DomainPolicy::setEnabled(on);
                message=ok?(on?"domain policy enabled":"domain policy disabled"):"failed to persist policy state";
                if(!ok)status=500;
            }
        }
        String text="{\"ok\":";text+=ok?"true":"false";
        text+=",\"message\":\"";text+=PortalPages::jsonEscape(message);
        text+="\",\"policy\":";text+=DomainPolicy::statusJson();text+="}";
        return json(std::move(text),status);
    }
    if(path=="/api/net/route"){
        if(verb!="GET")return json(R"({"ok":false,"message":"仅支持 GET"})",405);
        String text="{\"mode\":\"ap\",\"egress\":\"c5\",\"wifi\":";text+=wifiStatus();
        text+=",\"routes\":";text+=RoutePolicy::statusJson();text+="}";
        return json(std::move(text));
    }
    if(path=="/api/c5/probe"){
        if(post){
            std::unique_lock lock(linkMutex,std::try_to_lock);
            if(!lock)return json("{}",503);
            auto& link=C5Link::instance();
            if(link.ready()){link.requestStats();link.requestState();link.requestIpInfo();}
            else if(formValue(query,"mode")=="reset"){link.end();link.retrySoon();}
        }
        return json(linkStatus());
    }
    if(path=="/api/log" || path=="/api/clear"){
        if(!diagnostics)return json(R"({"ok":false,"message":"日志不可用"})",503);
        if(path=="/api/clear"){
            if(!post)return json("{}",405);
            diagnostics->clear();return json(R"({"ok":true})");
        }
        return json(PortalPages::logJson(*diagnostics));
    }
    if(path=="/api/wipe"){
        if(!post || formValue(body,"confirm")!="CLEAR")return json(R"({"ok":false,"message":"需要确认清除页面、聊天室、图片和当前 Agent 会话"})",400);
        if(modelWorkerActive() || AiClient::runBusy())return json(R"({"ok":false,"message":"请等模型运行结束"})",409);
        PageStore::clear();gChat.clear();ImageStore::clear();AgentSession::clear(formValue(query,"s"), UserService::currentUser());
        noteDeviceEvent("管理员清理页面、聊天和图片");return json(R"({"ok":true})");
    }
    return false;
}
