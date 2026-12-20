#pragma once

#include "NativeText.h"

#include "CaptureLog.h"
#include "appmgr_core.h"

// 应用管理（Phase 6.4）：把"这个应用占了多少、最近错在哪"变成能查的东西。
//
// 和 5.x 的分工：工作区负责"有什么文件"，`appdata` 负责"存了什么值"，这一层只负责
// 把两边的数字汇总成一份统计，并记下出错的原因。它不重复实现任何一条存取路径——
// 统计是每次请求重新走一遍索引得来的，因为一个会漂移的计数器比走 24 个文件更危险。
//
// 错误只留在 RAM 里：一个每次重绘都抛错的应用会把 flash 用自己的噪音填满，而重启后
// 噪音消失正是想要的结果——真的故障一分钟内会再报一次。
namespace AppManager {

bool begin(CaptureLog* log);
bool ready();

// 从工作区索引与 appdata 重新算一遍统计。返回写了几个应用。
size_t refresh();

// 记一条错误。`app` 是项目名；不认识的项目会被自动建一条记录（错误比统计更重要，
// 不能因为"还没统计过"就把它丢掉）。
void noteError(const char* app, apmgr_kind_t kind, const char* text, size_t len);

// 给 HTTP 层用：应用列表（含统计与最后一条错误）与单个应用的错误记录。
String appsJson();
String errorsJson(const char* app);

// 把一个应用的记录从表里删掉（项目还在也删）。项目被删掉之后，一条“有过错误”的
// 记录会故意留着——那正是这一页最该看的——代价是它一直占着 APMGR_MAX_APPS 的一个
// 槽位。这个函数给管理接口和自检脚本一个收尾的办法。
bool forget(const char* name);

// 把“项目已经不存在”的记录全删掉，返回删了几条。
size_t forgetStale();

}  // namespace AppManager
