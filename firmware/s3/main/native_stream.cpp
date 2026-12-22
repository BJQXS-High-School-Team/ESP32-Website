#include "native_stream.h"
#include "model_worker.h"
#include "native_io.h"
#include "music_service.h"
#include "device_routes.h"
#include "http_metrics.h"
#include "update.h"
#include "html_store.h"
#include "AiClient.h"
#include "AiMemory.h"
#include "AiServer.h"
#include "AgentServer.h"
#include "EventBus.h"
#include "UserService.h"
#include "PortalPages.h"
#include "CapturePortal.h"
#include "WebProxy.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include <new>

std::mutex cloudSyncGate;
namespace {
enum Kind { MODEL, EVENTS, CLOUD, MUSIC, AUDIO, GENERAL, CAPTURE, HTML, KINDS };
std::atomic<unsigned> active[KINDS]{};
std::atomic<unsigned> totalActive{};
std::atomic<unsigned> rejectedMemory{},rejectedLimit{},lastModelStack{};
std::atomic<unsigned> lastFlashStack{},lastFlashCalls{};
struct Job {
    Kind kind;
    int user;
    String token,path,verb,query,body,ssid;
    httpd_req_t* req=nullptr;
    uint32_t last=0,started=millis();
    bool reused=false;
    bool secure=false;
    String host;
    WebProxy::ClientInfo info;
};
struct Chunks final : StreamSink {
    httpd_req_t* req;
    bool ok=true;
    int code=200;
    char status[64]{};
    explicit Chunks(httpd_req_t* r):req(r){}
    void start(int code,const char* reason,const char* mime) override {
        this->code=code;
        snprintf(status,sizeof status,"%d %s",code,reason);
        httpd_resp_set_status(req,status);
        httpd_resp_set_type(req,mime);
        httpd_resp_set_hdr(req,"Cache-Control","no-store");
    }
    bool alive()const override {return ok;}
    size_t write(const uint8_t* data,size_t n) override {
        if(n && ok)ok=httpd_resp_send_chunk(req,(const char*)data,n)==ESP_OK;
        return ok?n:0;
    }
    void finish(){if(ok)ok=httpd_resp_send_chunk(req,nullptr,0)==ESP_OK;}
};
// WebProxy streams directly with chunked framing. This is deliberately a
// different type from the AI StreamSink above: the web gateway has explicit
// begin/write/end phases and a status line, while model/SSE streams are text
// frames over an already-started response.
struct GatewayChunks final : WebProxy::StreamSink {
    httpd_req_t* req;
    bool ok=true;
    int code=200;
    bool began=false;
    // ESP-IDF borrows these pointers until the first chunk is sent.
    char line[96]{};
    String headers,contentType;
    explicit GatewayChunks(httpd_req_t* r):req(r){}
    bool begin(int status,const String& reason,const String& type,const String& extraHeader) override {
        if(began)return false;
        began=true;code=status;
        contentType=type;
        snprintf(line,sizeof line,"%d %s",status,reason.c_str());
        if(httpd_resp_set_status(req,line)!=ESP_OK ||
           httpd_resp_set_type(req,contentType.c_str())!=ESP_OK ||
           httpd_resp_set_hdr(req,"X-Content-Type-Options","nosniff")!=ESP_OK ||
           httpd_resp_set_hdr(req,"X-Frame-Options","SAMEORIGIN")!=ESP_OK){ok=false;return false;}
        headers=extraHeader;
        bool cache=false;
        for(char* h=headers.data();*h;){
            char* e=strstr(h,"\r\n");
            if(e)*e=0;
            char* v=strchr(h,':');
            if(!v){ok=false;return false;}
            *v++=0;
            while(*v==' ')++v;
            if(!strcasecmp(h,"Cache-Control"))cache=true;
            // httpd_resp_send_chunk frames with Transfer-Encoding: chunked.
            // Advertising a fixed Content-Length alongside it would corrupt the
            // browser's view of a 206 stream, so omit only that header.
            if(!strcasecmp(h,"Content-Length")){
                // Keep the upstream length out of the response; Content-Range
                // still tells media clients exactly which bytes they received.
            } else if(httpd_resp_set_hdr(req,h,v)!=ESP_OK){ok=false;return false;}
            if(!e)break;
            h=e+2;
        }
        if(!cache && httpd_resp_set_hdr(req,"Cache-Control","no-store")!=ESP_OK)ok=false;
        return ok;
    }
    bool write(const uint8_t* data,size_t n) override {
        if(n && ok)ok=httpd_resp_send_chunk(req,(const char*)data,n)==ESP_OK;
        return ok;
    }
    void abortStream() override {ok=false;}
    void end() override {
        if(ok)ok=httpd_resp_send_chunk(req,nullptr,0)==ESP_OK;
    }
};
void events(Job& job,Chunks& sink){
    // pump() may run on either subscriber task. Queue only IDs and topics,
    // never expose another user's payload or write sockets under the bus lock.
    struct Notice {uint32_t seq;uint8_t topic;};
    auto queue=xQueueCreate(EVENTBUS_MAX_EVENTS,sizeof(Notice));
    bool reset=job.last && !EventBus::canResume(job.last);
    auto push=[](void* ctx,const eventbus_event_t* e){
        Notice n{e->seq,e->topic};
        return xQueueSend((QueueHandle_t)ctx,&n,0)==pdTRUE;
    };
    uint8_t sub=queue?EventBus::subscribe(EVENT_TOPIC_ALL,reset?0:job.last,push,queue):0;
    if(!sub){
        if(queue)vQueueDelete(queue);
        sink.start(503,"Busy","application/json");sink.print("{}");return;
    }
    sink.start(200,"OK","text/event-stream; charset=utf-8");
    sink.print(reset?"event: restart\ndata: {}\n\n":": connected\n\n");
    uint32_t checked=millis();
    while(sink.alive()){
        EventBus::pump();
        Notice n{};
        while(sink.alive() && xQueueReceive(queue,&n,0)==pdTRUE){
            char line[96];
            int len=snprintf(line,sizeof line,"id: %lu\nevent: %s\ndata: {}\n\n",(unsigned long)n.seq,eventbus_topic_name((eventbus_topic_t)n.topic));
            sink.write((const uint8_t*)line,len);
        }
        if(millis()-checked>=12000){
            char why[64]{};
            if(UserService::check(job.token,why,sizeof why)!=job.user)break;
            checked=millis();sink.print(": keepalive\n\n");
        }
        if(sink.alive() && !EventBus::backlogFor(sub))EventBus::waitForWork(500);
    }
    EventBus::unsubscribe(sub);vQueueDelete(queue);
}
int process(Job& j){
    char why[160]{};
    Chunks sink(j.req);
    UserService::setCurrentUser(j.user);UserService::setCurrentToken(j.token);
    if(j.user<0 || UserService::check(j.token,why,sizeof why)!=j.user){
        sink.start(401,"Unauthorized","application/json");sink.print("{}");
    }
    if(sink.code!=401 && j.kind==HTML){
        int result=serveHtml(j.req,j.query);
        if(result>=400)shutdown(httpd_req_to_sockfd(j.req),SHUT_RDWR);
        UserService::setCurrentUser(-1);UserService::setCurrentToken("");
        return result;
    }
    if(sink.code!=401 && j.path!="/api/ota" && j.req->content_len && j.body.isEmpty()){
        j.body.resize(j.req->content_len);
        size_t pos=0;
        while(pos<j.body.length() && millis()-j.started<7000){
            int n=httpd_req_recv(j.req,j.body.data()+pos,j.body.length()-pos);
            if(n<=0)break;
            pos+=n;
        }
        if(pos!=j.body.length()){
            sink.start(408,"Request Timeout","application/json");sink.print("{}");
            sink.finish();shutdown(httpd_req_to_sockfd(j.req),SHUT_RDWR);
            UserService::setCurrentUser(-1);UserService::setCurrentToken("");return 408;
        }
    }
    if(sink.code==401){}
    else if(j.path=="/api/ota"){
        sink.ok=updateFirmware(j.req)==ESP_OK;
        sink.code=sink.ok?200:500;
    } else if(j.path=="/api/echo" && j.verb=="POST"){
        httpd_resp_set_type(j.req,"application/octet-stream");
        sink.ok=httpd_resp_send(j.req,j.body.c_str(),j.body.length())==ESP_OK;
    } else if(j.kind==AUDIO){
        sink.ok=serveMusicAudio(j.req,j.query.c_str())==ESP_OK;
    } else if(j.kind==CAPTURE){
        // Authenticated gateway/proxy responses run outside the short HTTP
        // receive window. Media requests are streamed before any buffered
        // rewrite/allocation; everything else uses the gateway or path proxy.
        PortalRoutes::Response out;
        bool streamed=false;
        if(WebProxy::wantsStream(j.verb,j.path,j.query,j.info)){
            GatewayChunks chunks(j.req);
            if(WebProxy::tryStream(j.verb,j.path,j.query,j.secure,j.host,j.token,j.info,chunks)){
                sink.code=chunks.code;sink.ok=chunks.ok;streamed=true;
            }
        }
        if(!streamed){
            CapturePortal::localRoute(j.verb,j.path,j.query,j.body,j.secure,out,
                                      j.host,j.token,j.info);
            sink.code=out.code;
            sink.ok=sendReply(j.req,out)==ESP_OK;
        }
    } else if(j.kind==CLOUD || j.kind==MUSIC || j.kind==GENERAL){
        PortalRoutes::Response out;
        std::unique_lock lock(cloudSyncGate,std::defer_lock);
        if(j.kind==CLOUD && !lock.try_lock()){
            sink.start(503,"Sync busy","application/json");
            sink.print(R"({"ok":false,"message":"同步中，请稍后重试"})");
        } else {
        PortalRoutes::resolve(j.verb,j.path,j.query,j.body,"192.168.4.1",j.ssid,out);
        if(lock.owns_lock())lock.unlock();
        sink.code=out.code;
        sink.ok=sendReply(j.req,out)==ESP_OK;
        }
    } else if(j.kind==EVENTS)events(j,sink);
    else if(!UserService::beginRun(why,sizeof why)){
        sink.start(429,"Busy","application/json");
        sink.print(String("{\"message\":\"")+PortalPages::jsonEscape(why)+"\"}");
    } else if(j.path=="/api/ai")AiServer::stream(sink,j.verb,j.body,&deviceNet);
    else AgentServer::stream(sink,j.verb,j.body,&deviceNet);
    if(sink.status[0])sink.finish();
    UserService::setCurrentUser(-1);UserService::setCurrentToken("");
    if(!sink.ok || sink.code==401)shutdown(httpd_req_to_sockfd(j.req),SHUT_RDWR);
    return sink.ok?sink.code:500;
}
int modelRequest(Job& job){
    struct Request { Job& job; int code; } request{job,503};
    ModelWorker::Stats stats;
    if(!ModelWorker::run([](void* arg){
        auto& r=*static_cast<Request*>(arg);
        r.code=process(r.job);
    },&request,stats)){
        ++rejectedMemory;
        httpd_resp_set_status(job.req,"503 Busy");
        httpd_resp_set_type(job.req,"application/json");
        httpd_resp_set_hdr(job.req,"Connection","close");
        httpd_resp_sendstr(job.req,R"({"ok":false,"reason":"memory","message":"模型任务创建失败，请检查 PSRAM 和内部堆"})");
        shutdown(httpd_req_to_sockfd(job.req),SHUT_RDWR);
    }
    lastModelStack=stats.modelStackFree;
    lastFlashStack=stats.flashStackFree;
    lastFlashCalls=stats.flashCalls;
    return request.code;
}
void worker(void* arg){
    auto j=static_cast<Job*>(arg);
    const int code=j->kind==MODEL ? modelRequest(*j) : process(*j);
    recordHttpRequest(millis()-j->started,code>=500,j->reused);
    // IDF 5.5 excludes async sockets from select(). Completing the request
    // clears the flag but doesn't wake that select. Signal its control socket
    // so a lone keep-alive client can immediately issue the next request.
    const auto server=j->req->handle;
    // Browser pages open several resource requests at once. Capture work is
    // network-bound, not an ISR/flash writer, so keep its 24 KiB stacks in the
    // 8 MiB PSRAM instead of consuming the small internal-heap TLS/TCB reserve.
    // Free through the allocator matching xTaskCreatePinnedToCoreWithCaps.
    const bool external=j->kind==EVENTS || j->kind==CAPTURE;
    httpd_req_async_handler_complete(j->req);
    --active[j->kind];--totalActive;delete j;
    httpd_queue_work(server,[](void*){},nullptr);
    if(external)vTaskDeleteWithCaps(nullptr);
    else vTaskDelete(nullptr);
}
}
String httpWorkerStatus(){
    char out[448];
    snprintf(out,sizeof out,R"({"active":%u,"limit":6,"model":%u,"events":%u,"cloud":%u,"music":%u,"audio":%u,"general":%u,"capture":%u,"reject_memory":%u,"reject_limit":%u,"last_model_stack_free":%u,"last_flash_stack_free":%u,"last_flash_calls":%u})",
        totalActive.load(),active[MODEL].load(),active[EVENTS].load(),active[CLOUD].load(),
        active[MUSIC].load(),active[AUDIO].load(),active[GENERAL].load(),active[CAPTURE].load(),
        rejectedMemory.load(),rejectedLimit.load(),lastModelStack.load(),lastFlashStack.load(),lastFlashCalls.load());
    return out;
}
bool modelWorkerActive(){return active[MODEL].load()!=0;}
String headerCopy(httpd_req_t* r,const char* name,size_t max=2048){
    const size_t len=httpd_req_get_hdr_value_len(r,name);
    if(len==0 || len>max)return {};
    String out;out.resize(len+1);
    if(httpd_req_get_hdr_value_str(r,name,out.data(),len+1)!=ESP_OK)return {};
    out.resize(len);
    return out;
}
esp_err_t serveAsync(httpd_req_t* r,const String& verb,const String& path,const String& query,String&& body,const char* ssid,bool reused,bool secure){
    Kind kind=path=="/api/html"?HTML:path=="/api/events"?EVENTS:
        (path=="/api/ai" || path=="/api/agent")?MODEL:
        path=="/api/music/file"?AUDIO:path.startsWith("/api/music/")?MUSIC:
        (path=="/cloud" || path.startsWith("/cloud/") || path=="/api/cloud" || path.startsWith("/api/cloud/") || path=="/api/ai/ping" || path=="/api/ai/verify-key" || path=="/web/r" || path=="/api/c5/fetch")?CLOUD:GENERAL;
    const bool localProxy=path=="/web" || path=="/web/" || path=="/web/r" ||
                          WebProxy::matches(path) || CapturePortal::isGatewayPath(path);
    if(localProxy)kind=CAPTURE;
    auto busy=[&](httpd_req_t* req,bool memory=false){
        if(memory)++rejectedMemory;else ++rejectedLimit;
        recordHttpRequest(0,true,reused);
        httpd_resp_set_status(req,"503 Busy");httpd_resp_set_type(req,"application/json");
        httpd_resp_set_hdr(req,"Retry-After","1");
        httpd_resp_set_hdr(req,"Connection","close");
        httpd_resp_sendstr(req,memory?
            R"({"ok":false,"reason":"memory","message":"连续内存不足，请先关闭下载或其他任务"})":
            kind==MODEL?R"({"ok":false,"reason":"model","message":"已有 AI 任务正在运行，请等待完成"})":
            R"({"ok":false,"reason":"capacity","message":"并发请求已满，请稍后重试"})");
        // An unread request body cannot be reused as the next request.
        return ESP_FAIL;
    };
    if(totalActive.fetch_add(1)>=6){--totalActive;return busy(r);}
    const unsigned limit=kind==HTML?2u:(kind==EVENTS || kind==AUDIO)?2u:(kind==CAPTURE?3u:1u);
    if(active[kind].fetch_add(1)>=limit){--active[kind];--totalActive;return busy(r);}
    const uint32_t stack=kind==HTML?12288:kind==MODEL?AiMemory::flashStack:(kind==EVENTS || kind==AUDIO)?6144:24576;
    constexpr auto caps=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
    const bool externalStack=kind==EVENTS || kind==CAPTURE;
    const uint32_t internalStack=externalStack?0:stack;
    // Preserve the existing guard for other request types.
    AiMemory::Budget needed{internalStack+24*1024,internalStack,true};
    if(kind==MODEL){
#if CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC
        constexpr bool externalTls=true;
#else
        constexpr bool externalTls=false;
#endif
        needed=AiMemory::beforeWorker(externalTls,heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    }
    if(!needed.accepts(heap_caps_get_free_size(caps),heap_caps_get_largest_free_block(caps))){
        --active[kind];--totalActive;return busy(r,true);
    }
    WebProxy::ClientInfo info;
    String host;
    if(kind==CAPTURE){
        info.contentType=headerCopy(r,"Content-Type");
        info.accept=headerCopy(r,"Accept");
        info.authorization=headerCopy(r,"Authorization");
        info.range=headerCopy(r,"Range");
        info.ifRange=headerCopy(r,"If-Range");
        host=headerCopy(r,"Host",255);
    }
    auto j=new(std::nothrow) Job{kind,UserService::currentUser(),UserService::currentToken(),path,verb,query,std::move(body),ssid,nullptr,0,millis(),reused,secure,std::move(host),std::move(info)};
    char last[16]{};
    if(j && kind==EVENTS && httpd_req_get_hdr_value_str(r,"Last-Event-ID",last,sizeof last)==ESP_OK)j->last=strtoul(last,nullptr,10);
    if(!j || httpd_req_async_handler_begin(r,&j->req)!=ESP_OK){--active[kind];--totalActive;delete j;return busy(r,true);}
    const auto created=externalStack
        ? xTaskCreatePinnedToCoreWithCaps(worker,kind==EVENTS?"events":"capture_req",stack,j,3,nullptr,1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)
        : xTaskCreatePinnedToCore(worker,kind==MODEL?"model_flash":kind==AUDIO?"music_tx":kind==MUSIC?"music_req":"portal_req",
           stack,j,3,nullptr,1);
    if(created!=pdPASS){
        busy(j->req,true);httpd_sess_trigger_close(j->req->handle,httpd_req_to_sockfd(j->req));
        httpd_req_async_handler_complete(j->req);--active[kind];--totalActive;delete j;
    }
    return ESP_OK;
}
