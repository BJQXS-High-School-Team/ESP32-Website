#pragma once
#include <mutex>
#include "esp_http_server.h"
#include "PortalRoutes.h"
esp_err_t sendReply(httpd_req_t*,PortalRoutes::Response&);
esp_err_t serveAsync(httpd_req_t*,const String&,const String&,const String&,String&&,const char*,bool reused=false,const String& captureHost=String(),bool secure=false);
bool modelWorkerActive();

// Serialize use of the sync manifest across the cloud worker and scheduler.
extern std::mutex cloudSyncGate;

String httpWorkerStatus();
