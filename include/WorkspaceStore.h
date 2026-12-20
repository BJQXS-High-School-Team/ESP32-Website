#pragma once

#include "NativeText.h"

#include "CaptureLog.h"
#include "PsramString.h"
#include "workspace_core.h"
#include "appdata_core.h"

// 工作区的落盘层：把 protocol/workspace_core 那份纯逻辑接到 storage_core 上。
//
// 为什么文件正文按内容寻址（`wsb<8 hex>`），而不是按路径存：
//  - 同一份内容存两次只占一份地方，页面模板、图标、重复的样式表都是这种；
//  - 版本只记形状，正文不动，所以"回滚"只是把索引指回旧的 hash，不必复制；
//  - 名字短：storage_core 的名字上限是 48 字节，路径拼进去迟早超。
//
// 为什么一个文件就是一条 storage 值、不再分块：STM32 侧的值上限是 64 KB，
// 工作区的单文件上限 `WS_FILE_MAX`（48 KB）比它小，所以一条值装得下；多了就
// 得处理"写到一半断电"的多条值，而那正是版本系统最容易骗人的地方。
//
// 为什么先写正文再写索引：正文没有索引引用只是垃圾，可以事后清；索引指向一个
// 不存在的正文，就是一个打不开的应用。
namespace WorkspaceStore {

// 一个文件的上限。比 storage_core 的 64 KB 值上限小一半，留出 JSON 转义的余量：
// 一个 32 KB 的 HTML 写成 JSON 字符串（引号、换行都要转义）大约是 40 KB，
// 正好落进 WS_HTTP_BODY_MAX。再大就得改成分块写入，而分块写入要处理
// "三条值写了两条"的状态——现在不值得。
constexpr size_t kFileMax = 32 * 1024;

bool begin(CaptureLog* log);
bool ready();
bool persistent();

// 读一次索引。失败时保留磁盘内容，随后访问时重试。
bool reload();

// 项目
int create(const String& name, const String& title, const String& root, char* why, size_t why_cap);
bool remove(int index, char* why, size_t why_cap);
bool setTitle(int index, const String& title, char* why, size_t why_cap);
bool setRoot(int index, const String& root, char* why, size_t why_cap);

// 文件
bool listFiles(int index, String* outJson, char* why, size_t why_cap);
bool readFile(int index, const String& path, PsramString* out, char* why, size_t why_cap);

// 读"用户现在该看到的那一份"：项目发布过，就从发布版本的清单里取正文——那是
// 当时的内容，之后改文件不该改变这个 URL；没发布过就退回当前文件，让草稿也能
// 点开看。`drafted` 告诉调用方看到的是哪一种，因为"我改的东西哪去了"和"这个
// 链接为什么还是旧的"是两个完全不同的困惑。
bool readPublished(int index, const String& path, PsramString* out, bool* drafted,
                   char* why, size_t why_cap);
bool writeFile(int index, const String& path, const char* data, size_t len, bool* changed,
               char* why, size_t why_cap, bool createOnly = false);
bool removeFile(int index, const String& path, char* why, size_t why_cap);
bool renameFile(int index, const String& from, const String& to, char* why, size_t why_cap);
// 局部修改：oldText 必须恰好出现一次，替换成 newText。
bool patchFile(int index, const String& path, const String& oldText, const String& newText,
               unsigned* hits, bool* changed, char* why, size_t why_cap);

// 版本与发布
bool snapshot(int index, const String& label, String* outId, char* why, size_t why_cap);
bool publish(int index, const String& versionId, char* why, size_t why_cap);
// 把一个旧版本的内容装回工作区（不是重新上线）：按清单重建文件表，清单里没有的
// 文件从工作区删掉。正文按 hash 寻址，所以这一步不动 blob、只改索引。给
// workspace_rollback 用；上线仍然要再调 publish()。
bool restoreVersion(int index, const String& versionId, char* why, size_t why_cap);
String projectJson(int index);
String projectsJson();
// 发布出来的应用用这一条找：名字 → 项目下标，找不到返回 -1。
int findProject(const String& name);

// 应用数据（5.5）：沙箱把应用和门户隔开之后，这是它唯一能存东西的地方。
// 令牌按项目一个，存在 `wst<项目>` 里，`/a/` 发页面时把 `__APP_TOKEN__` 换掉，
// 所以应用 A 拿不到应用 B 的令牌，也就动不了 B 的数据。
String appToken(int index);
bool appDataSet(int index, const String& key, const char* data, size_t len,
                char* why, size_t why_cap);
bool appDataGet(int index, const String& key, PsramString* out, char* why, size_t why_cap);
bool appDataRemove(int index, const String& key, char* why, size_t why_cap);
// 带版本号的写/删（5.5）：`hasRev` 为真时先比版本号，对不上回
// APPDATA_ERR_CONFLICT 并把当前版本号放进 `revOut`；成功时 `revOut` 是新版本号。
// 和 appDataPatch 一样，版本比较与落盘在同一把锁里，所以不存在"检查完又被插一刀"。
appdata_status_t appDataSetRev(int index, const String& key, const char* data, size_t len,
                               bool hasRev, const char* revText, size_t revLen, uint32_t* revOut,
                               char* why, size_t why_cap);
appdata_status_t appDataRemoveRev(int index, const String& key, bool hasRev, const char* revText,
                                  size_t revLen, uint32_t* revOut, char* why, size_t why_cap);
String appDataJson(int index);

// 每个应用带一个版本号，每次改动成功就 +1。读的人拿着版本号来写，别人先写了就
// 拒绝（409），而不是让后到的那一下静悄悄盖掉新的值——两个访客同时开着一个已发布
// 的页面时，"后写的赢"就是其中一个人看到自己从没写过的数字。
uint32_t appDataRev(int index);

// 一次改多个键：**先算完再写**，任何一条不合法（键名、8 KB、配额、数量）就一个
// 都不动。`dels` 是逗号分隔的键名（可以为空），删除先执行，所以同一个键既写又删
// 时留下的是写入的值。`hasRev` 为真时先比版本号，不一致直接返回 false 并把
// APPDATA_ERR_CONFLICT 的说明写进 `why`，此时 `revOut` 是当前的版本号。
// 写入过程中 flash 失败会中止并如实报告已经写进去几个（`written`/`removed`）。
// 返回 APPDATA_OK、APPDATA_ERR_CONFLICT（版本号对不上）或者别的 appdata_status_t。
appdata_status_t appDataPatch(int index, const char* body, size_t len, const String& dels,
                              bool hasRev, const char* revText, size_t revLen, size_t* written,
                              size_t* removed, uint32_t* revOut, char* why, size_t why_cap);

// 只算数量：应用管理页要显示"几个键、占多少"，不需要把每个值读进内存再丢掉。
bool appDataStats(int index, uint16_t* keys, uint32_t* bytes);

// core() 返回的是内存里那张表，不会去 flash 读一次：调用方要是从没碰过工作区，
// 拿到的就是空的。统计这类“第一次就整表遍历”的地方，先调 ensureLoaded()。
bool ensureLoaded();
const ws_state_t* core();
// 索引变过以后调一次。落盘失败只记日志，不把内存里的改动回滚——
// 回滚会让用户刚打出来的东西凭空消失，而这正是"保存失败"最不该做的事。
void persist(const char* why);

}  // namespace WorkspaceStore
