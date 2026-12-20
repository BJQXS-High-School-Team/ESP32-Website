#pragma once
#include "esp_http_server.h"
esp_err_t updateFirmware(httpd_req_t* request);
void confirmFirmware(bool healthy);
