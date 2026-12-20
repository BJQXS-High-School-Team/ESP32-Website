// BackupStore —— 备份的"搬箱子"那一半。
//
// 决定"哪些名字值得备份"是这一层的事，格式与校验是 backup_core 的事。
// 分开的理由和 6.2 一样：核心不碰 flash，就能在宿主上把每一种拒绝都测一遍。
//
// 三条硬规则：
// 1. 恢复是"换成备份里的那一份"，不是"合并"。看不看得清由用户在预演里决定。
// 2. 上传的包先进 RAM，校验通过才动 flash —— 半个包不能变成半个板子。
// 3. 真要写盘时，索引类对象（wsp / wfstate / kbi…）最后写。中途断电的话，
//    结果是"多了一些没人指着的正文"，而不是"索引指向不存在的正文"。
#pragma once

#include "NativeText.h"

#include "PsramString.h"
#include "backup_core.h"

class CaptureLog;

namespace BackupStore {

bool begin(CaptureLog* log);

bool ready();

// 这份对象是不是备份的一部分。syncstate 不在里面：它是"另一边现在有什么"的画像，
// 恢复它会让下一次同步以为远端已经拿到了东西。
bool backupable(const char* name, size_t len);

// 打一份包，返回的指针指向内部 PSRAM 缓冲，下一次导出会覆盖它。
// 传 nullptr 表示只想知道大小（不会真的打包）。
const char* exportBundle(size_t* len, size_t* entries, size_t* leftOut, char* why, size_t whyCap);

// 上传：ofs == 0 开始新的一包，之后必须接着当前长度往下写（防止乱序拼出一个假包）。
bool uploadAppend(const char* data, size_t len, size_t ofs, size_t* filled, char* why, size_t whyCap);
size_t uploadSize();
void uploadCancel();

// dryRun 只统计不写盘。
bool apply(bool dryRun, size_t* added, size_t* overwritten, size_t* skipped, size_t* refused, char* why,
           size_t whyCap);

String statusJson();

}  // namespace BackupStore
