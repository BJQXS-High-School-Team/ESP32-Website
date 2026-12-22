#include "Config.h"
#include "lan_signal.h"
static LanSignal pairing;
#include "ap_router.h"
#include "update.h"
#include "music_service.h"
#include "http_metrics.h"
#include "esp_https_server.h"
#include "esp_app_desc.h"
#include "mbedtls/platform_util.h"
#include <bitset>
#include "device_routes.h"
#include "native_stream.h"
#include "capture_service.h"
#include "PortalHost.h"
#include "WebProxy.h"
#include "CapturePortal.h"
#include "DomainPolicy.h"
#include "sta_egress.h"
#include "native_io.h"
#include "AiClient.h"
#include "AiKey.h"
#include "AgentSession.h"
#include "AgentTools.h"
#include "ImageStore.h"
#include "Cloud.h"
#include "CloudSync.h"
#include "SystemMonitor.h"
#include "PortalPages.h"
#include "http_stats_core.h"
#include "esp_http_server.h"
#include "esp_wifi.h"
#include "esp_netif_sntp.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include "link_service.h"
#include "PortalRoutes.h"
#include "policy.h"
#include "completion.h"
#include "EventBus.h"
#include "UserService.h"
#include "StorageService.h"
#include "ChatStore.h"
#include "PageStore.h"
#include "WorkflowStore.h"
#include "WorkspaceStore.h"
#include "KnowledgeStore.h"
#include "AppManager.h"
#include "HarnessStore.h"
#include "BackupStore.h"
#include "SkillService.h"
#include "SyncStore.h"
#include "SessionStore.h"

namespace {
constexpr char ip[]="192.168.4.1";
char ssid[32];
bool hidden=false;
bool storageReady;
bool securePortal;
httpd_handle_t plainHttpd=nullptr,secureHttpd=nullptr;
std::bitset<FD_SETSIZE> tracked,served;
static_assert(C5LINK_ENABLED && C5LINK_AUTOSTART && UPLINK_VIA_C5);
static_assert(CONFIG_LWIP_TCPIP_CORE_LOCKING);
static_assert(CONFIG_LWIP_IP_FORWARD && CONFIG_LWIP_IPV4_NAPT);
bool portalAddress(int fd,char* address=nullptr);
using PortalRoutes::Response;

void startAp() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    auto* ap = esp_netif_create_default_wifi_ap();
    ESP_ERROR_CHECK(ap ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(startApRouter(ap));
    auto* sta = esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(sta ? ESP_OK : ESP_FAIL);
    staEgressSetNetif(sta);
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    String saved=deviceSetting("ap_name");
    strlcpy(ssid,saved.isEmpty()?factorySsid().c_str():saved.c_str(),sizeof ssid);
    hidden=deviceSetting("hidden")=="1";
    wifi_config_t cfg{};
    strcpy((char*)cfg.ap.ssid,ssid);
    cfg.ap.authmode=WIFI_AUTH_WPA2_PSK;
    cfg.ap.channel=6;cfg.ap.ssid_hidden=hidden;
    cfg.ap.max_connection=6;
    nvs_handle_t nv;
    ESP_ERROR_CHECK(nvs_open("desktop",NVS_READWRITE,&nv));
    auto pass=(char*)cfg.ap.password;
    size_t cap=sizeof(cfg.ap.password);
    esp_err_t rc=nvs_get_str(nv,"ap_key",pass,&cap);
    if(rc==ESP_ERR_NVS_NOT_FOUND){
        snprintf(pass,cap,"%08lx%08lx",(unsigned long)esp_random(),(unsigned long)esp_random());
        ESP_ERROR_CHECK(nvs_set_str(nv,"ap_key",pass));
        ESP_ERROR_CHECK(nvs_commit(nv));
        printf("First boot Wi-Fi password: %s\n",pass);
    } else ESP_ERROR_CHECK(rc);
    nvs_close(nv);
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP,&cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    staEgressStart();
    wifi_mode_t mode = WIFI_MODE_NULL;
    ESP_ERROR_CHECK(esp_wifi_get_mode(&mode));
    ESP_ERROR_CHECK(mode == WIFI_MODE_APSTA ? ESP_OK : ESP_ERR_INVALID_STATE);
}

bool loadStores(){
    if(!initDeviceLog() || !StorageService::instance().begin() || !UserService::begin(deviceLog()))return false;
    if(!EventBus::begin())return false;
    gChat.begin();gChat.restore();PageStore::begin();PageStore::restore();
    return SessionStore::begin(deviceLog()) && HarnessStore::begin(deviceLog()) && SkillService::begin(deviceLog()) &&
           KnowledgeStore::begin(deviceLog()) && WorkspaceStore::begin(deviceLog()) && SyncStore::begin(deviceLog()) &&
           WorkflowStore::begin(deviceLog()) && AppManager::begin(deviceLog()) && BackupStore::begin(deviceLog());
}

void status(Response& out){
    const auto stats=httpMetrics();
    char buf[1536];
    constexpr uint32_t ram=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
    auto& fs=StorageService::instance();
    const auto& model=AiProvider::fallbackDefault();
    int clients=stationCount();
    snprintf(buf,sizeof buf,R"({"firmware":"S3-IDF","radio_mode":"ap+sta","sta_enabled":true,"uplink":"c5_sdio","uptime_ms":%lld,"uptime":%lu,"requests":%lu,"clients":%d,"heap":{"free":%u,"min":%u,"block":%u,"psram":%u,"psram_total":%u},"psram_largest":%u,"dma":%u,"http_stack_free":%u,"storage":{"available":true,"mounted":true,"free":%u,"total":%u},"http":{"requests":%lu,"conns":%lu,"live":%d,"p50":%lu,"p95":%lu,"p99":%lu,"errors":%lu,"reused":%lu},"ap":{"ip":"192.168.4.1","channel":6,"clients":%d,"on":true,"hidden":%s,"ssid":")",
        esp_timer_get_time()/1000,(unsigned long)(millis()/1000),(unsigned long)stats.requests,clients,
        heap_caps_get_free_size(ram),heap_caps_get_minimum_free_size(ram),heap_caps_get_largest_free_block(ram),
        heap_caps_get_free_size(MALLOC_CAP_SPIRAM),heap_caps_get_total_size(MALLOC_CAP_SPIRAM),
        heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),heap_caps_get_free_size(MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL),
        (unsigned)uxTaskGetStackHighWaterMark(nullptr),fs.freeBytes(),fs.totalBytes(),(unsigned long)stats.requests,
        (unsigned long)stats.conns,httpLive.load(),(unsigned long)http_stats_percentile(&stats,50),
        (unsigned long)http_stats_percentile(&stats,95),(unsigned long)http_stats_percentile(&stats,99),
        (unsigned long)stats.errors,(unsigned long)stats.reused,clients,hidden?"true":"false");
    out.contentType="application/json";
    auto& json=out.body;json.reserve(3200);json=buf;json+=PortalPages::jsonEscape(ssid);
    json+=R"("},"ai":{"model":")";json+=PortalPages::jsonEscape(AiProvider::defaultModel(model));
    json+=R"(","ready":)";json+=AiProvider::ready(model)?"true":"false";
    json+=R"(,"providers":)";json+=AiProvider::listJson();
    if(UserService::role(UserService::currentUser())==AUTH_ROLE_ADMIN){
        json+=R"(,"source":")";json+=AiProvider::keySource(model);json+=R"(","base":)";json+=AiProvider::baseUrlJson();
    }
    char elfSha[65]{};esp_app_get_elf_sha256(elfSha,sizeof elfSha);
    json+=R"(},"build":{"elf_sha256":")";json+=elfSha;
    json+=R"(","version":")";json+=PortalPages::jsonEscape(esp_app_get_description()->version);
    json+=R"("},"workers":)";json+=httpWorkerStatus();
    json+=R"(,"c5link":)";json+=linkStatus();json+=R"(,"sta":)";json+=wifiStatus();
    json+=R"(,"s3sta":)";json+=staEgressJson();json+="}";
}

esp_err_t reply(httpd_req_t* req,Response& out){
    char line[96];
    snprintf(line,sizeof line,"%d %s",out.code,(out.code>=400 && !strcmp(out.reason,"OK"))?"Error":out.reason);
    httpd_resp_set_status(req,line);
    httpd_resp_set_type(req,out.contentType.c_str());
    httpd_resp_set_hdr(req,"X-Content-Type-Options","nosniff");
    httpd_resp_set_hdr(req,"X-Frame-Options","SAMEORIGIN");
    const bool requestTls=req->handle==secureHttpd;
    if(requestTls && out.extraHeader.indexOf("Set-Cookie: sid=")>=0)
        out.extraHeader.replace("; HttpOnly", "; Secure; HttpOnly");
    bool cache=false;
    for(char* h=out.extraHeader.data();*h;){
        char* e=strstr(h,"\r\n");
        if(e)*e=0;
        char* v=strchr(h,':');
        if(!v)return ESP_FAIL;
        *v++=0;
        while(*v==' ')++v;
        if(!strcasecmp(h,"Cache-Control"))cache=true;
        if(httpd_resp_set_hdr(req,h,v)!=ESP_OK)return ESP_FAIL;
        if(!e)break;
        h=e+2;
    }
    if(!cache)httpd_resp_set_hdr(req,"Cache-Control","no-store");
    if(out.rawLen)return httpd_resp_send(req,out.raw,out.rawLen);
    return httpd_resp_send(req,out.body.c_str(),out.body.length());
}

struct Identity {
    ~Identity(){UserService::setCurrentUser(-1);UserService::setCurrentToken("");}
};

esp_err_t handle(httpd_req_t* req){
    const int fd=httpd_req_to_sockfd(req);
    const bool reused=fd>=0 && fd<FD_SETSIZE && served[fd];
    if(fd>=0 && fd<FD_SETSIZE)served.set(fd);
    struct Timing {
        uint32_t start=millis();
        bool reused,error=false,transferred=false;
        explicit Timing(bool reuse):reused(reuse){}
        ~Timing(){if(!transferred)recordHttpRequest(millis()-start,error,reused);}
    } timing(reused);
    auto error=[&](const char* code,const char* msg){
        timing.error=code[0]=='5';
        httpd_resp_set_status(req,code);
        httpd_resp_set_type(req,"application/json");
        httpd_resp_set_hdr(req,"Cache-Control","no-store");
        httpd_resp_set_hdr(req,"Connection","close");
        httpd_resp_sendstr(req,msg);
        return ESP_FAIL;
    };
    char address[16]{};
    if(!portalAddress(fd,address))return ESP_FAIL;
    char host[128]={},origin[64]={};
    if(httpd_req_get_hdr_value_str(req,"Host",host,sizeof host)!=ESP_OK)return error("400 Bad Request","{}");
    const bool requestTls=req->handle==secureHttpd;
    // www.iflytek.com and 192.168.4.x are names for this same portal. They do
    // not select a proxy landing page: every path goes through the normal
    // account and role checks below, exactly like the AP address.
    const auto hostKind=PortalHost::classify(host,address,requestTls);
    if(hostKind==PortalHost::Kind::Invalid && !requestTls && DomainPolicy::enabled()){
        // Optional whitelist mode: an allowlisted HTTP hostname resolves to
        // the AP. Send that navigation to the same-origin gateway on the
        // portal's persistent alias instead of trying to serve its markup as
        // our own root. HTTPS never reaches here unencrypted; it is either
        // relayed unchanged by the SNI sniffer or left to the browser.
        String domainHost(host);
        const int colon=domainHost.indexOf(':');
        if(colon>=0){
            if(domainHost.substring(colon+1)!="80")return error("400 Bad Request","{}");
            domainHost=domainHost.substring(0,colon);
        }
        domainHost.toLowerCase();
        if(DomainPolicy::allowed(domainHost)){
            if(req->method!=HTTP_GET && req->method!=HTTP_HEAD)
                return error("405 Method Not Allowed","{}");
            const String target=String("http://")+domainHost+String(req->uri);
            const String location=String("http://www.iflytek.com")+WebProxy::gatewayFor(target);
            httpd_resp_set_status(req,"302 Found");
            httpd_resp_set_hdr(req,"Location",location.c_str());
            httpd_resp_set_hdr(req,"Cache-Control","no-store");
            httpd_resp_set_hdr(req,"Connection","close");
            return httpd_resp_send(req,nullptr,0);
        }
    }
    if(hostKind==PortalHost::Kind::Invalid)return error("400 Bad Request","{}");
    const char* q=strchr(req->uri,'?');
    String path(req->uri,q?size_t(q-req->uri):strlen(req->uri));
    bool appdata=path=="/api/appdata";
    if(req->method!=HTTP_GET && httpd_req_get_hdr_value_len(req,"Origin")){
        const bool read=httpd_req_get_hdr_value_str(req,"Origin",origin,sizeof origin)==ESP_OK;
        const bool expected=read && PortalHost::sameOrigin(origin,host,requestTls);
        if(!expected && !(appdata && read && !strcmp(origin,"null")))return error("403 Forbidden","{}");
    }
    if(req->method==HTTP_OPTIONS && !appdata)return httpd_resp_send(req,nullptr,0);
    const char* verb = req->method==HTTP_GET ? "GET" : req->method==HTTP_HEAD ? "HEAD" : req->method==HTTP_POST ? "POST" : req->method==HTTP_PUT ? "PUT" : req->method==HTTP_PATCH ? "PATCH" : req->method==HTTP_DELETE ? "DELETE" : "OPTIONS";
    if(strcmp(address,ip) && path=="/api/setup")return error("403 Forbidden",R"({"message":"首次设置仅限热点"})");
    if(!storageReady)return error("503 Unavailable",R"({"message":"存储或账户初始化失败，管理入口已锁定"})");
    char cookies[768]={};
    if(httpd_req_get_hdr_value_str(req,"Cookie",cookies,sizeof cookies)!=ESP_OK)cookies[0]=0;
    String token(policy::session(cookies));
    char why[96]={};
    int user=token.isEmpty()?-1:UserService::check(token,why,sizeof why);
    if(!appdata && !policy::guest(path.c_str())){
        if(user<0){
            if(path.startsWith("/api/") || req->method!=HTTP_GET)return error("401 Unauthorized",R"({"need_login":true})");
            httpd_resp_set_status(req,"303 See Other");httpd_resp_set_hdr(req,"Location","/login");
            return httpd_resp_send(req,nullptr,0);
        }
        if(!policy::member(path.c_str()) && UserService::role(user)!=AUTH_ROLE_ADMIN)return error("403 Forbidden","{}");
    }
    if(path=="/api/lan"){
        if(strcmp(address,ip)||req->method!=HTTP_POST||req->content_len>18128||!req->content_len)
            return error("400 Bad Request","{}");
        if(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)<196608)return error("503 Busy","{}");
        std::string data(req->content_len,'\0');
        for(size_t off=0;off<data.size();){
            int n=httpd_req_recv(req,data.data()+off,data.size()-off);
            if(n<=0||millis()-timing.start>3000)return error("408 Request Timeout","{}");
            off+=n;
        }
        auto result=pairing.run(data,user,millis());
        httpd_resp_set_type(req,"text/plain");
        httpd_resp_set_hdr(req,"Cache-Control","no-store");
        return httpd_resp_send(req,result.data(),result.size());
    }
    if(path=="/api/html"){
        if(req->method!=HTTP_GET && UserService::role(user)!=AUTH_ROLE_ADMIN)return error("403 Forbidden","{}");
        if(req->content_len>(req->method==HTTP_PUT?2097152u:0u))return error("413 Payload Too Large","{}");
        UserService::setCurrentUser(user);UserService::setCurrentToken(token);
        Identity clear;
        timing.transferred=true;
        return serveAsync(req,verb,path,q?q+1:"",String(),ssid,reused,requestTls);
    }
    const bool ota=path=="/api/ota" && req->method==HTTP_POST;
    const bool proxyPath=WebProxy::matches(path) || path=="/web" || path.startsWith("/web/") ||
                         CapturePortal::isGatewayPath(path);
    // Gateway forms and API calls can legitimately be larger than a local
    // settings write. Media uploads use the streaming path and never come this
    // far with a body. Keep a finite cap to protect the portal worker's heap.
    const size_t bodyCap=path=="/api/image"?320u*1024:(proxyPath?262144u:65536u);
    if(!ota && req->content_len>bodyCap)return error("413 Payload Too Large","{}");
    if(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM)<(ota?0:req->content_len)+131072)return error("503 Unavailable","{}");
    Identity identity;
    UserService::setCurrentUser(user);UserService::setCurrentToken(user<0?String():token);
    const bool model=path=="/api/ai" || path=="/api/agent";
    if(model && req->method!=HTTP_POST)return error("405 Method Not Allowed","{}");
    if((path=="/api/events" || path=="/api/music/file") && req->method!=HTTP_GET)
        return error("405 Method Not Allowed","{}");
    // Short control writes only validate a small body, update NVS or enqueue one
    // command. Keeping them on the synchronous HTTP task prevents a page poll or
    // another long request from making a valid Wi-Fi save look like a generic
    // "device busy" response from the async worker admission gate.
    const bool fastControl=policy::control(path.c_str());
    if(fastControl && req->content_len>4096)return error("413 Payload Too Large","{}");
    const bool slow=ota || model || path=="/web/r" || path=="/api/c5/fetch" || proxyPath || path=="/api/net/probe" ||
        path=="/api/events" || path=="/api/ai/ping" || path=="/api/ai/verify-key" || path.startsWith("/api/music/") ||
        path=="/cloud" || path.startsWith("/cloud/") || path=="/api/cloud" || path.startsWith("/api/cloud/") ||
        (user>=0 && req->content_len>0 && !fastControl);
    if(slow){
        timing.transferred=true;
        return serveAsync(req,verb,path,q?q+1:"",String(),ssid,reused,requestTls);
    }
    String body;body.resize(req->content_len);
    for(size_t pos=0;pos<body.length();){
        int n=httpd_req_recv(req,body.data()+pos,body.length()-pos);
        if(n<=0 || millis()-timing.start>5000)return error("408 Request Timeout","{}");
        pos+=n;
    }
    Response out;
    if(path=="/api/status")status(out);
    else PortalRoutes::resolve(verb,path,q?q+1:"",body,address,ssid,out);
    timing.error=out.code>=500;
    return reply(req,out);
}

static uint32_t ipv4(int fd,bool peer){
    sockaddr_storage addr{};socklen_t len=sizeof addr;
    if((peer?getpeername:getsockname)(fd,(sockaddr*)&addr,&len))return 0;
    if(addr.ss_family==AF_INET)return ntohl(((sockaddr_in*)&addr)->sin_addr.s_addr);
#if CONFIG_LWIP_IPV6
    if(addr.ss_family==AF_INET6){
        auto p=((sockaddr_in6*)&addr)->sin6_addr.s6_addr;
        static const uint8_t mapped[12]={0,0,0,0,0,0,0,0,0,0,255,255};
        uint32_t value=0;
        if(!memcmp(p,mapped,sizeof mapped))memcpy(&value,p+12,sizeof value);
        return ntohl(value);
    }
#endif
    return 0;
}
bool portalAddress(int fd,char* address){
    const auto local=ipv4(fd,false), peer=ipv4(fd,true);
    if(local==0xc0a80401 && (peer>>8)==0xc0a804){
        if(address)strcpy(address,ip);
        return true;
    }
    const auto lease=uplinkSnapshot();
    if(!lease.connected || !policy::lanPeer(local,peer,ntohl(lease.ip),ntohl(lease.netmask)))return false;
    if(address)inet_ntop(AF_INET,&lease.ip,address,16);
    return true;
}
esp_err_t localOnly(httpd_handle_t,int fd){
    if(!portalAddress(fd) || fd<0 || fd>=FD_SETSIZE)return ESP_FAIL;
    tracked.set(fd);++httpLive;
    recordHttpConnection();
    int on=1;
    setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&on,sizeof on);
    return ESP_OK;
}
}

esp_err_t sendReply(httpd_req_t* req,PortalRoutes::Response& out){return reply(req,out);}

extern "C" void app_main(){
    ESP_ERROR_CHECK(nvs_flash_init());
    startAp();
    storageReady=loadStores();
    if(!storageReady)ESP_LOGE("desk","storage or account initialization failed");
    noteDeviceEvent("启动本地门户");
    startLink();
    if(storageReady){
        AgentTools::begin(deviceLog(),&deviceNet);AgentSession::begin();ImageStore::begin();
        Cloud::begin();CloudSync::begin(deviceLog());
        if(!startMusic())ESP_LOGE("desk","music task allocation failed");
        ESP_ERROR_CHECK(SystemMonitor::begin(&deviceNet)?ESP_OK:ESP_ERR_NO_MEM);
    }
    esp_sntp_config_t sync=ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sync.start=false; // Wait for the C5 default route.
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sync));
    httpd_config_t cfg=HTTPD_DEFAULT_CONFIG();
    cfg.open_fn=localOnly;
    cfg.close_fn=[](httpd_handle_t,int fd){
        if(fd>=0 && fd<FD_SETSIZE && tracked[fd]){tracked.reset(fd);served.reset(fd);--httpLive;}
        close(fd);
    };
    cfg.core_id=1;cfg.stack_size=28672;cfg.max_open_sockets=8;cfg.lru_purge_enable=true;
    cfg.recv_wait_timeout=2;cfg.send_wait_timeout=3;cfg.max_resp_headers=12;
    cfg.uri_match_fn=httpd_uri_match_wildcard;
    // The local desktop always has a plain listener. A dedicated,
    // offline-provisioned namespace adds a second, native TLS listener on 443.
    // Native TLS owns 443 when provisioned, so the embedded capture portal
    // stays off that port and the HTTPS admin service is never downgraded.
    ESP_ERROR_CHECK(httpd_start(&plainHttpd,&cfg));
    nvs_handle_t tls;
    esp_err_t result=nvs_open("portal_tls",NVS_READONLY,&tls);
    if(result!=ESP_ERR_NVS_NOT_FOUND){
        ESP_ERROR_CHECK(result);
        securePortal=true;
        auto readPem=[&](const char* field){
            size_t size=0;
            ESP_ERROR_CHECK(nvs_get_str(tls,field,nullptr,&size));
            ESP_ERROR_CHECK(size>1 && size<=8192 ? ESP_OK : ESP_ERR_INVALID_SIZE);
            String text; text.resize(size);
            ESP_ERROR_CHECK(nvs_get_str(tls,field,text.data(),&size));
            return text;
        };
        String cert=readPem("cert"),key=readPem("key");
        nvs_close(tls);
        httpd_ssl_config_t ssl=HTTPD_SSL_CONFIG_DEFAULT();
        ssl.httpd=cfg;
        ssl.httpd.ctrl_port=cfg.ctrl_port+1;
        ssl.servercert=(const uint8_t*)cert.data();ssl.servercert_len=cert.length();
        ssl.prvtkey_pem=(const uint8_t*)key.data();ssl.prvtkey_len=key.length();
        result=httpd_ssl_start(&secureHttpd,&ssl);
        mbedtls_platform_zeroize(key.data(),key.length());
        ESP_ERROR_CHECK(result);
    }
    ESP_LOGI("desk","%s http://%s/ active",ssid,ip);
    if(securePortal)ESP_LOGI("desk","%s https://%s/ active",ssid,ip);
    auto mount=[](httpd_handle_t server){
        for(auto method:{HTTP_GET,HTTP_HEAD,HTTP_POST,HTTP_PUT,HTTP_PATCH,HTTP_DELETE,HTTP_OPTIONS}){
            httpd_uri_t route{};route.uri="/*";route.method=method;route.handler=handle;
            ESP_ERROR_CHECK(httpd_register_uri_handler(server,&route));
        }
    };
    mount(plainHttpd);
    if(secureHttpd)mount(secureHttpd);
    if(!startCaptureServices(String(ssid),!securePortal))
        ESP_LOGE("capture","capture stack did not start; local portal remains available");
    if(storageReady && xTaskCreatePinnedToCore([](void*){
        for(;;){
            {std::unique_lock lock(cloudSyncGate,std::try_to_lock);if(lock)CloudSync::poll();}
            Cloud::idle();vTaskDelay(pdMS_TO_TICKS(1000));
        }
    },"cloud_sync",16384,nullptr,1,nullptr,1)!=pdPASS)ESP_LOGE("desk","cloud task allocation failed");
    constexpr auto ram=MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT;
    ESP_LOGI("desk","startup internal=%u largest=%u psram=%u",heap_caps_get_free_size(ram),
             heap_caps_get_largest_free_block(ram),heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    confirmFirmware(storageReady);
    bool timeUplink=false;
    uint32_t timeLease=0;
    while(storageReady){
        pairing.expire(millis());
        vTaskDelay(pdMS_TO_TICKS(1000));
        if(restartAt && (int32_t)(millis()-restartAt.load())>=0)esp_restart();
        const auto upstream=uplinkSnapshot();
        if(upstream.connected && (!timeUplink || upstream.ip!=timeLease))
            ESP_ERROR_CHECK(esp_netif_sntp_start());
        timeUplink=upstream.connected;timeLease=upstream.ip;
        staEgressTick();
        WorkflowStore::tick();
    }
}
