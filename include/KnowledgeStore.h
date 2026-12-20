// 知识库的落盘适配：索引一条值，正文按块存。
//
// 为什么分两个层：`protocol/kb_core.c` 只管"该记什么、怎么算分"，它碰不到 flash；
// 这里只管"放哪、怎么读回来"，它不做数学。中间那条线让 BM25 能在 PC 上测，
// 而这一层能在板子上跑。
//
// 索引按账号分开（`kbi<账号>`）：知识库是给人用的，别人的文档不该出现在你的检索结果里。
// 块正文的名字里带账号和文档 id（`kbc<账号><文档 id><两位块号>`），所以删文档时
// 不需要去猜哪些块属于它。
#ifndef INCLUDE_KNOWLEDGESTORE_H_
#define INCLUDE_KNOWLEDGESTORE_H_

#include "NativeText.h"

#include "CaptureLog.h"
#include "PsramString.h"
#include "kb_core.h"

namespace KnowledgeStore {

// 不读文件：第一次用到某个账号的索引才去读。开机时没人登录，没必要为四个
// 账号各读一遍 flash。
bool begin(CaptureLog* log);
bool ready();
void reload();  // 备份恢复之后：丢掉缓存，下次访问重新读索引
bool persistent();

// 把一个文档切成块并落盘。text 是已经解析好的纯文本。
bool addText(int user, const String& id, const String& title, kb_type_t type, const char* text,
             size_t len, char* why, size_t whyCap);
bool removeDoc(int user, const String& id, char* why, size_t whyCap);

String listJson(int user);
// 检索：返回 JSON，里面每一条都带文档 id、标题、块号和一段原文，所以模型引用时
// 有据可依，用户点得开。
String searchJson(int user, const String& query, size_t maxBytes);
size_t docCount(int user);

}  // namespace KnowledgeStore

#endif  // INCLUDE_KNOWLEDGESTORE_H_
