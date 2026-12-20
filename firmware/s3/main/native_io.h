#pragma once
#include "NativeText.h"
#include "link_service.h"
#include "esp_tls.h"
#include "http_chunk_core.h"
#include "nvs.h"
#include <atomic>

class NvsStrings {
    nvs_handle_t handle=0;
public:
    ~NvsStrings(){end();}
    bool begin(const char* name,bool ro){end();return nvs_open(name,ro?NVS_READONLY:NVS_READWRITE,&handle)==ESP_OK;}
    void end(){if(handle)nvs_close(handle);handle=0;}
    String getString(const char* field,const char* fallback="");
    size_t putString(const char* field,const String& value);
    bool remove(const char* field);
};
String deviceSetting(const char* field);
bool saveSetting(const char* field,const String& value);
String deviceMac();
class NetManager {
public:
    struct Uplink {
        bool connected=false,ready=false;
        String ip,ssid;
        int channel=0,rssi=0;
        unsigned heap=0;
        bool hasSignal()const{return connected && channel>0;}
        const char* band()const{return channel>=32?"5":"2.4";}
        const char* source()const{return "c5";}
    };
    Uplink uplink(bool=false) const;
    bool uplinkUp()const{return uplink().connected;}
    const char* staStateText()const{return "offline";}
};
extern NetManager deviceNet;
extern std::atomic<int> httpLive,tlsLive;
// Buffer TLS records in PSRAM. SSE line readers never call mbedTLS per byte.
class TlsStream {
    esp_tls_t* conn=nullptr;
    int fd=-1,err=0;
    uint8_t* buf=nullptr;
    size_t pos=0,end=0;
    uint32_t timeout=15000;
    http_chunk_t chunks{};
    bool chunked=false, bodyDone=false;
    bool decodeBody();
public:
    TlsStream()=default;
    TlsStream(const TlsStream&)=delete;
    ~TlsStream(){stop();}
    void setTimeout(unsigned seconds){timeout=seconds*1000;}
    bool connect(const char*,int,int ms=15000,bool tls=true);
    void stop();
    bool connected()const{return fd>=0;}
    int available();
    bool beginBody(bool transferChunked);
    int read(){return available()?buf[pos++]:-1;}
    int read(uint8_t*,size_t);
    size_t write(const uint8_t*,size_t);
    int getWriteError()const{return err;}
    size_t print(const String& s){return write((const uint8_t*)s.c_str(),s.length());}
    size_t printf(const char*,...) __attribute__((format(printf,2,3)));
};

// Keep prompts, answers and provider error bodies out of production logs.
inline void deviceTrace(const char*,...){}

String factorySsid();
void requestApRestart();
extern std::atomic<uint32_t> restartAt;
