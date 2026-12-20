#pragma once
#include "PortalRoutes.h"
bool deviceRoutes(const String& verb,const String& path,const String& query,const String& body,PortalRoutes::Response& out);
void noteDeviceEvent(const char* message);

class CaptureLog;
bool initDeviceLog();
CaptureLog* deviceLog();
