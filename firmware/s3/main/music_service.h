#pragma once
#include "esp_http_server.h"
bool startMusic();
esp_err_t serveMusicAudio(httpd_req_t* req, const char* query);
