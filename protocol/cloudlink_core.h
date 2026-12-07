// 云同步的纯逻辑：把云端的回包读成一张表，并说清这一步该做什么。
//
// 板子和 esp32.zuoqirun.top 之间隔着 HTTP，但这一层不碰网络，它只吃字符串。
// 切成两半的理由很实际：回包的形状（哈希是 64 位十六进制、墓碑的 hash 是空串、
// 409 把远端的版本塞在 remote 里、同内容重写回 unchanged）是可以写测试的部分；
// socket、TLS、超时不是。契约见 docs/CLOUD-SYNC-PROTOCOL.md。
//
// 三条规矩写死在代码里：
//   1. 读不懂就整份拒绝，绝不"尽量解析"。半截的清单比没有更危险：它会让板上
//      以为云端少了几条，然后把自己那份重新推上去，把云上的新版盖掉。
//   2. 决定不在这里重写。cl_plan() 把云端这一条摊成 sync_record_t，交给
//      sync_decide()——决定表只能有一份，两份就会在两台设备上给出不同答案。
//   3. 云端给的数字一律当不可信输入：count 只用来对账，绝不拿来分配；数字溢出
//      就封顶；名字先过 cl_key_ok 才能进这张表。
#ifndef PROTOCOL_CLOUDLINK_CORE_H
#define PROTOCOL_CLOUDLINK_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sync_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// 名字上限和板子的存储层一致（protocol/storage_core.c 的 STORAGE_NAME_MAX）。
// 云端自己收 96 字节：多出来的那一段板子存不下，所以宁可整份拒绝，也不静默丢掉
// ——丢掉的那条在同步看来就是"云端没有"，会被本地那份推回去（见 cl_parse_list）。
#define CL_KEY_MAX 48
// 400 = cloud/service.py 的 LIST_LIMIT，也就是服务器一页会给的条数。这两个数本来不一样
// （原来是两个 96），2026-12-08 在板上撞到了：云端一个账号攒到 97 个对象（含墓碑与别的设备
// 写的），板子直接拒绝整轮同步，而"删掉 32 个多余键"之后**墓碑仍在清单里**，还是 97。
// 清单是"云端有什么"，表是"板子跟踪什么"，前者天然更大：抬到服务器一页的上限，别让
// 别人账号里的历史把这块板子挡在门外。
#define CL_REMOTE_MAX 400     // 一次能装下的对象条数：对齐服务器的 LIST_LIMIT
#define CL_WHY_MAX 96         // 一句中文拒绝理由的缓冲
#define CL_URL_MAX 256        // 调用方拼 URL 的缓冲：key 编码后最长 3 * CL_KEY_MAX，再加路径和查询参数

// 云端清单里的一条。hash 是从云端的 sha256 十六进制折下来的 32 位（见 cl_parse_list），
// 0 专门留给"没有这一条"和墓碑，所以它永远不可能是 0。
typedef struct {
  bool used;
  char key[CL_KEY_MAX + 1];
  uint32_t hash;      // 云端 sha256（64 位十六进制）折成 32 位；0 = 已删除/没有
  uint32_t bytes;
  int32_t version;    // 0 = 云端从来没有过这一条
  uint32_t mtime;
  bool deleted;
} cl_remote_t;

typedef struct {
  cl_remote_t items[CL_REMOTE_MAX];
  uint16_t count;
  uint32_t objects_used, objects_max;
  uint64_t bytes_used, bytes_max;
  bool quota_known;   // quota_known=false 表示这次回包没带配额，不是"配额是 0"
} cl_list_t;

typedef enum { CL_OK = 0, CL_ERR_FORMAT, CL_ERR_FULL, CL_ERR_NAME, CL_ERR_SIZE } cl_status_t;

// 清空。解析函数在拒绝时也会调用它：半截的东西比没有更危险。
void cl_init(cl_list_t* l);

const char* cl_status_name(cl_status_t s);  // "ok" / "format" / "full" / "name" / "size"
const char* cl_status_text(cl_status_t s);  // 一句中文，可以直接给用户看

// 名字规则：1..CL_KEY_MAX 字节，可打印 ASCII（0x21..0x7e，空格不在内），
// 不含 '/' '\\' '*'，不以 '.' 开头，不含 ".."。和 protocol/storage_core.c 同一套，
// 因为"板子存得下的名字"和"云上存得下的名字"必须是同一个集合。
bool cl_key_ok(const char* key, size_t len);

// 解析 GET /api/v1/sync 的回包。
//
// 成功返回 true，out 里是清单，why 是空串。任何拒绝都返回 false，并且 out 一定是
// 空的（cl_init 过）、why 里有一句能看懂的话——调用方可以原样写进日志或页面。
//
// 拒绝的情形：不是 JSON 对象、ok:false、没有 objects、objects 是空数组、条目读了一半、
// 条目里有不认识的字段、名字过不了 cl_key_ok（含比 CL_KEY_MAX 长）、超过
// CL_REMOTE_MAX 条、哈希不是 64 位十六进制、有正文却没给哈希、配图形状不对、
// 服务器说 truncated:true（一页装不下的清单不能拿来决定谁该动）。
// 注意：cl_parse_list 只回 bool，"清单太长"和"格式不对"的区别看 why 的说法
// （cl_status_text 为这两种情况分别写好了句子）。
//
// count 字段一律不信：和数组长度不一致是允许的，数组才是事实。
// 顶层多出来的字段（server / now / truncated / account…）跳过，不拒绝：信封可以
// 长，对象里的形状不能长。
bool cl_parse_list(const char* json, size_t len, cl_list_t* out, char* why, size_t why_cap);

// 按名字找一条。命中返回表里的那一格，没有返回 NULL。大小写敏感。
const cl_remote_t* cl_find(const cl_list_t* l, const char* key, size_t len);

// 把名字百分号编码进 out（NUL 结尾），返回 strlen；装不下返回 0 并把 out 清空
// ——半截的 URL 比没有更危险。不检查名字是否合法，那是 cl_key_ok 的事。
size_t cl_encode_key(const char* key, size_t len, char* out, size_t cap);

// 从 409 回包里取出远端的版本号：{"ok":false,"conflict":true,"remote":{…,"version":7}}
// → 7。remote 是 null、没有 version、整份读不懂都返回 -1（"不知道"）。
int32_t cl_parse_remote_version(const char* json, size_t len);

// 解析 PUT 的回包。true = 云端说写成了：*version 是写完之后云端的版本号（0 表示
// 这一条从来没存在过），*unchanged 表示内容本来就和云端一样、没有烧版本号。
// false = 没写成，why 里是原因（优先用云端自己给的 message）。失败时 *version=0、
// *unchanged=false：调用方不该拿着半份信息去推下一次。
bool cl_parse_put_reply(const char* json, size_t len, int32_t* version, bool* unchanged, char* why,
                        size_t why_cap);

// 这一步该做什么：返回 sync_action_t（用 uint8_t 装，因为别的 protocol 层都这么返回）。
// local 是板子这边的记录（可以为 NULL），remote 是云端这一条（不在清单里就传 NULL）。
// 云端那一边的 remote_hash / remote_mtime / remote_deleted 以 remote 为准，本地的
// 那一半原样搬进 sync_record_t，然后交给 sync_decide()——不在这里重写决定表。
uint8_t cl_plan(const sync_record_t* local, const cl_remote_t* remote);

// 解析配额。两种回包都认：GET /api/v1/quota 的平铺形状
// {"objects":12,"bytes":10293,"objectsMax":2000,"bytesMax":67108864}，以及 413/507
// 把配额塞在 "quota" 里的形状。四个数缺一个就返回 false 并把输出全清成 0
// ——"配额未知"和"配额是 0"是两件事，不能混。
bool cl_parse_quota(const char* json, size_t len, uint32_t* objects_used, uint32_t* objects_max,
                    uint64_t* bytes_used, uint64_t* bytes_max);

#ifdef __cplusplus
}
#endif

#endif  // PROTOCOL_CLOUDLINK_CORE_H
