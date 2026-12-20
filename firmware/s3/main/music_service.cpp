#include "music_service.h"
#include "MusicApi.h"
#include "native_io.h"
#include "PortalRoutes.h"
#include "http_range_core.h"
#include "UserService.h"
#include "lwip/sockets.h"
#include "esp_log.h"

bool startMusic(){
    MusicApi::begin();
    return xTaskCreatePinnedToCoreWithCaps([](void*){
        for(;;){
            bool busy=MusicApi::poll();
            vTaskDelay(pdMS_TO_TICKS(busy?1:20));
        }
    },"music_rx",12288,nullptr,2,nullptr,1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)==pdPASS;
}
esp_err_t serveMusicAudio(httpd_req_t* req,const char* query){
    httpd_resp_set_type(req,"audio/mpeg");
    httpd_resp_set_hdr(req,"Accept-Ranges","bytes");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    httpd_resp_set_hdr(req,"X-Content-Type-Options","nosniff");
    auto fail=[&](const char* status){
        httpd_resp_set_status(req,status);
        return httpd_resp_send(req,nullptr,0);
    };
    String id=PortalRoutes::formValue(query,"id");
    auto view=MusicApi::audioView(id);
    if(!view.data || !view.total)return fail("409 Cache unavailable");
    char range[96]{};
    size_t from=0,to=0;
    int partial=0;
    const size_t rangeSize=httpd_req_get_hdr_value_len(req,"Range");
    if(rangeSize && (rangeSize>=sizeof range ||
       httpd_req_get_hdr_value_str(req,"Range",range,sizeof range)!=ESP_OK)) partial=-1;
    else partial=http_range_parse(range,view.total,&from,&to);
    if(partial<0){
        char value[48];snprintf(value,sizeof value,"bytes */%u",(unsigned)view.total);
        httpd_resp_set_hdr(req,"Content-Range",value);
        return fail("416 Range Not Satisfiable");
    }
    // A bounded range lets the browser start while the CDN download continues.
    // Each view owns its buffer across a cache replacement (no use after free).
    if(partial && to-from>=128*1024)to=from+128*1024-1;
    const uint32_t generation=view.generation,started=millis();
    uint32_t checked=started;
    while(to>=view.received){
        if(millis()-started>=90000)return fail("504 Audio Timeout");
        char byte;
        int result=recv(httpd_req_to_sockfd(req),&byte,1,MSG_PEEK|MSG_DONTWAIT);
        if(result==0)return ESP_FAIL;
        if(millis()-checked>=12000){
            char why[64]{};
            if(UserService::check(UserService::currentToken(),why,sizeof why)!=UserService::currentUser())
                return fail("401 Unauthorized");
            checked=millis();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
        view=MusicApi::audioView(id);
        if(!view.data || view.generation!=generation)return fail("409 Cache changed");
    }
    char contentRange[96];
    if(partial){
        httpd_resp_set_status(req,"206 Partial Content");
        snprintf(contentRange,sizeof contentRange,"bytes %u-%u/%u",(unsigned)from,(unsigned)to,(unsigned)view.total);
        httpd_resp_set_hdr(req,"Content-Range",contentRange);
    }
    return httpd_resp_send(req,(const char*)view.data.get()+from,to-from+1);
}
