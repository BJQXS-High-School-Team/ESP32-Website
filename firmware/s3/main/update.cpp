#include "update.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/base64.h"
#include "native_io.h"
#include "native_stream.h"
#include "AiClient.h"
#include "CloudSync.h"
#include "device_routes.h"

void confirmFirmware(bool healthy){
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    esp_ota_img_states_t state;
    if(esp_ota_get_state_partition(esp_ota_get_running_partition(),&state)==ESP_OK && state==ESP_OTA_IMG_PENDING_VERIFY){
        if(healthy)ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
        else ESP_ERROR_CHECK(esp_ota_mark_app_invalid_rollback_and_reboot());
    }
#endif
}

#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
namespace {
// Authenticate the expected digest before erasing a slot. Only the public
// signing key is stored on the device, provisioned outside the web portal.
bool signedDigest(httpd_req_t* r,uint8_t (&digest)[32]){
    String pem=deviceSetting("ota_pub");
    if(pem.isEmpty())return false;
    uint8_t signature[128];size_t n=0;
    char digest64[48]{},signature64[180]{};
    if(httpd_req_get_hdr_value_str(r,"X-Image-SHA256",digest64,sizeof digest64)!=ESP_OK ||
       httpd_req_get_hdr_value_str(r,"X-Image-Signature",signature64,sizeof signature64)!=ESP_OK ||
       mbedtls_base64_decode(digest,sizeof digest,&n,(uint8_t*)digest64,strlen(digest64)) || n!=sizeof digest ||
       mbedtls_base64_decode(signature,sizeof signature,&n,(uint8_t*)signature64,strlen(signature64)))return false;
    mbedtls_pk_context pk;mbedtls_pk_init(&pk);
    bool ok=!mbedtls_pk_parse_public_key(&pk,(const uint8_t*)pem.c_str(),pem.length()+1) &&
        mbedtls_pk_can_do(&pk,MBEDTLS_PK_ECDSA) && mbedtls_pk_get_bitlen(&pk)==256 &&
        !mbedtls_pk_verify(&pk,MBEDTLS_MD_SHA256,digest,sizeof digest,signature,n);
    mbedtls_pk_free(&pk);return ok;
}
}
#endif
esp_err_t updateFirmware(httpd_req_t* r){
    httpd_resp_set_type(r,"application/json");
    auto fail=[&](const char* code,const char* msg){
        httpd_resp_set_status(r,code);httpd_resp_set_hdr(r,"Connection","close");
        httpd_resp_sendstr(r,msg);return ESP_FAIL;
    };
#if CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
    std::unique_lock syncLock(cloudSyncGate,std::try_to_lock);
    if(!syncLock)return fail("409 Busy",R"({"error":"sync_busy"})");
    const auto* part=esp_ota_get_next_update_partition(nullptr);
    if(!part || r->content_len<1024 || r->content_len>part->size)return fail("413 Invalid size",R"({"error":"size"})");
    if(restartAt || AiClient::runBusy() || modelWorkerActive() || CloudSync::running())return fail("409 Busy",R"({"error":"busy"})");
    uint8_t expected[32],actual[32];
    if(!signedDigest(r,expected))return fail("403 Invalid signature",R"({"error":"signature"})");
    esp_ota_handle_t h=0;
    if(esp_ota_begin(part,OTA_WITH_SEQUENTIAL_WRITES,&h)!=ESP_OK)return fail("500 OTA begin",R"({"error":"begin"})");
    mbedtls_sha256_context hash;mbedtls_sha256_init(&hash);
    uint8_t buf[4096];
    size_t remaining=r->content_len;uint32_t start=millis();
    bool ok=!mbedtls_sha256_starts(&hash,0);
    while(ok && remaining && millis()-start<120000){
        int n=httpd_req_recv(r,(char*)buf,std::min(remaining,sizeof buf));
        ok=n>0 && !mbedtls_sha256_update(&hash,buf,n) && esp_ota_write(h,buf,n)==ESP_OK;
        if(ok)remaining-=n;
    }
    ok=ok && !remaining && !mbedtls_sha256_finish(&hash,actual) && !memcmp(expected,actual,sizeof actual);
    mbedtls_sha256_free(&hash);
    if(!ok){esp_ota_abort(h);return fail("400 Incomplete image",R"({"error":"data"})");}
    esp_app_desc_t desc{};const auto* current=esp_app_get_description();
    if(esp_ota_end(h)!=ESP_OK || esp_ota_get_partition_description(part,&desc)!=ESP_OK ||
       strncmp(desc.project_name,current->project_name,sizeof desc.project_name) || desc.secure_version<current->secure_version ||
       esp_ota_set_boot_partition(part)!=ESP_OK)return fail("400 Invalid image",R"({"error":"image"})");
    noteDeviceEvent("已验证更新镜像");requestApRestart();
    return httpd_resp_sendstr(r,R"({"ok":true,"restart":true})");
#else
    return fail("410 USB only",R"({"ok":false,"message":"单槽固件，请通过 USB 更新"})");
#endif
}
