#pragma once
#include "esp_http_server.h"
#include "NativeText.h"
int serveHtml(httpd_req_t*,const String&);
