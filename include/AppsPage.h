#pragma once

#include <Arduino.h>

namespace AppsPage {

// 应用管理页（6.4）：统计 + 错误记录。只有管理员能打开——它列的是所有人的应用。
String html(const String& apIp);

}  // namespace AppsPage
