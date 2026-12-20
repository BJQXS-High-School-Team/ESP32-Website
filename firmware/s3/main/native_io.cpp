#include "native_io.h"
#include "C5Link.h"
#include "C5Netif.h"
#include "RoutePolicy.h"
#include "esp_crt_bundle.h"
#include "esp_mac.h"
#include "lwip/sockets.h"
#include "mbedtls/ssl.h"
#include <fcntl.h>
#include <errno.h>
#include <netdb.h>

NetManager deviceNet;
std::atomic<int> httpLive{},tlsLive{};
String NvsStrings::getString(const char* field,const char* fallback){
    size_t n=0;
    if(nvs_get_str(handle,field,nullptr,&n)!=ESP_OK || !n || n>2048)return fallback;
    String s;s.resize(n);
    if(nvs_get_str(handle,field,s.data(),&n)!=ESP_OK)return fallback;
    s.resize(n-1);return s;
}
size_t NvsStrings::putString(const char* field,const String& value){
    if(value.length()>2047 || value.length()!=strlen(value.c_str()) || strpbrk(value.c_str(),"\r\n"))return 0;
    return nvs_set_str(handle,field,value.c_str())==ESP_OK && nvs_commit(handle)==ESP_OK?value.length():0;
}
bool NvsStrings::remove(const char* field){
    auto rc=nvs_erase_key(handle,field);
    return rc==ESP_ERR_NVS_NOT_FOUND || (rc==ESP_OK && nvs_commit(handle)==ESP_OK);
}
String deviceSetting(const char* field){NvsStrings n;return n.begin("desktop",true)?n.getString(field):String();}
bool saveSetting(const char* field,const String& value){NvsStrings n;return n.begin("desktop",false) && (value.isEmpty()?n.remove(field):n.putString(field,value)>0);}
String deviceMac(){uint8_t m[6]{};esp_read_mac(m,ESP_MAC_WIFI_SOFTAP);char s[18];snprintf(s,sizeof s,MACSTR,MAC2STR(m));return s;}
NetManager::Uplink NetManager::uplink(bool)const{
    Uplink u;
    const auto state=uplinkSnapshot();
    u.ready=state.ready;u.heap=state.heap;u.connected=state.connected;
    u.channel=state.channel;u.rssi=state.rssi;u.ssid=state.ssid;
    if(u.connected){char ip[16];inet_ntop(AF_INET,&state.ip,ip,sizeof ip);u.ip=ip;}
    return u;
}
void TlsStream::stop(){
    if(fd>=0)--tlsLive;
    if(conn)esp_tls_conn_destroy(conn);
    else if(fd>=0)close(fd);
    free(buf);buf=nullptr;pos=end=0;fd=-1;conn=nullptr;chunked=bodyDone=false;
}
bool TlsStream::connect(const char* host,int port,int ms,bool tls){
    stop();err=0;
    if(!host || !*host || strpbrk(host,"\r\n /@"))return false;
    if(tls && time(nullptr)<1700000000)return false;
    if(!tls){
        buf=(uint8_t*)ps_malloc(4096);
        if(!buf)return false;
        addrinfo hints{},*result=nullptr;
        hints.ai_family=AF_INET;hints.ai_socktype=SOCK_STREAM;
        if(getaddrinfo(host,nullptr,&hints,&result)!=0 || !result){stop();return false;}
        int sock=socket(result->ai_family,result->ai_socktype,result->ai_protocol);
        if(sock<0){freeaddrinfo(result);stop();return false;}
        sockaddr_in remote{};memcpy(&remote,result->ai_addr,sizeof remote);remote.sin_port=htons(port);
        freeaddrinfo(result);
        if(!RoutePolicy::bindSocket(sock,RoutePolicy::egressFor(host,static_cast<uint16_t>(port)),nullptr,0)){
            close(sock);stop();return false;
        }
        int flags=fcntl(sock,F_GETFL,0);
        if(flags<0 || fcntl(sock,F_SETFL,flags|O_NONBLOCK)<0){close(sock);stop();return false;}
        int rc=::connect(sock,reinterpret_cast<sockaddr*>(&remote),sizeof remote);
        if(rc<0 && errno==EINPROGRESS){
            fd_set set;FD_ZERO(&set);FD_SET(sock,&set);
            timeval wait{ms/1000,(ms%1000)*1000};
            if(select(sock+1,nullptr,&set,nullptr,&wait)<=0){close(sock);stop();return false;}
            int error=0;socklen_t length=sizeof error;
            if(getsockopt(sock,SOL_SOCKET,SO_ERROR,&error,&length)!=0 || error!=0){close(sock);stop();return false;}
        }else if(rc<0){close(sock);stop();return false;}
        fd=sock;++tlsLive;
        timeval tv{static_cast<long>(timeout/1000),0};
        setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof tv);
        return true;
    }
    esp_tls_cfg_t cfg{};cfg.crt_bundle_attach=esp_crt_bundle_attach;cfg.timeout_ms=ms;
    conn=esp_tls_init();buf=(uint8_t*)ps_malloc(4096);
    int sock=-1;
    if(!conn || !buf || esp_tls_conn_new_sync(host,strlen(host),port,&cfg,conn)!=1 || esp_tls_get_conn_sockfd(conn,&sock)!=ESP_OK){stop();return false;}
    // After the verified handshake, partial TLS records must never block a poll.
    int flags=fcntl(sock,F_GETFL,0);
    if(flags<0 || fcntl(sock,F_SETFL,flags|O_NONBLOCK)<0){stop();return false;}
    fd=sock;++tlsLive;
    timeval tv{(long)(timeout/1000),0};
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof tv);
    return true;
}
int TlsStream::available(){
    if(pos<end)return end-pos;
    if(bodyDone){stop();return 0;}
    if(fd<0)return 0;
    fd_set f; FD_ZERO(&f); FD_SET(fd,&f); timeval zero{};
    if(conn && esp_tls_get_bytes_avail(conn)<=0 && select(fd+1,&f,nullptr,nullptr,&zero)<=0)return 0;
    if(!conn && select(fd+1,&f,nullptr,nullptr,&zero)<=0)return 0;
    int n=conn?esp_tls_conn_read(conn,buf,4096):recv(fd,buf,4096,0);
    if(conn && (n==ESP_TLS_ERR_SSL_WANT_READ || n==ESP_TLS_ERR_SSL_WANT_WRITE))return 0;
    if(!conn && n<0 && (errno==EAGAIN || errno==EWOULDBLOCK))return 0;
    if(!conn && n==0){stop();return 0;}
    if(n<=0){err=n;stop();return 0;}
    pos=0;end=n;
    if(chunked && !decodeBody())return 0;
    return end-pos;
}
bool TlsStream::decodeBody(){
    size_t input=pos, output=0;
    while(input<end){
        size_t used=0,n=0;const uint8_t* data=nullptr;
        int result=http_chunk_read(&chunks,buf+input,end-input,&used,&data,&n);
        input+=used;
        if(result<0){err=ESP_ERR_INVALID_RESPONSE;stop();return false;}
        if(n){memmove(buf+output,data,n);output+=n;}
        if(result==2){bodyDone=true;break;}
        if(!used)break;
    }
    pos=0;end=output;return true;
}
bool TlsStream::beginBody(bool transferChunked){
    chunked=transferChunked;bodyDone=false;http_chunk_init(&chunks);
    return !chunked || decodeBody();
}
int TlsStream::read(uint8_t* out,size_t len){
    size_t n=std::min<size_t>(available(),len);
    if(n){memcpy(out,buf+pos,n);pos+=n;}return n;
}
size_t TlsStream::write(const uint8_t* data,size_t len){
    uint32_t started=millis();size_t done=0;
    while(fd>=0 && done<len){
        int n=conn?esp_tls_conn_write(conn,data+done,std::min<size_t>(4096,len-done)):
            send(fd,data+done,std::min<size_t>(4096,len-done),0);
        if(n>0)done+=n;
        else if((conn && (n==ESP_TLS_ERR_SSL_WANT_WRITE || n==ESP_TLS_ERR_SSL_WANT_READ)) ||
                (!conn && (errno==EAGAIN || errno==EWOULDBLOCK)))delay(1);
        else{err=n;stop();break;}
        if(millis()-started>timeout){stop();break;}
    }
    return done;
}
size_t TlsStream::printf(const char* fmt,...){
    char* s=nullptr;va_list args;va_start(args,fmt);int n=vasprintf(&s,fmt,args);va_end(args);
    if(n<=0){free(s);return 0;}
    size_t sent=write((const uint8_t*)s,n);free(s);return sent;
}

std::atomic<uint32_t> restartAt{};
void requestApRestart(){restartAt=millis()+1500;}
String factorySsid(){
    uint8_t mac[6]{};esp_read_mac(mac,ESP_MAC_WIFI_SOFTAP);
    char s[32];snprintf(s,sizeof s,"ESP-Desk-%02X%02X%02X",mac[3],mac[4],mac[5]);return s;
}
