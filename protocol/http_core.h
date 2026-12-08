#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// 一个响应头会不会"自己结束"？
//
// 云端（cloud/service.py）说的是 HTTP/1.1 并且每条响应都带 Content-Length，
// 所以一个 TCP/TLS 连接上可以接着发第二个请求。但这不是白拿的：只有在能确定
// 正文正好读到哪儿结束时才算数 —— 否则下一个请求会从上一个正文的中间开始读，
// 症状是"第一次同步成功、第二次回一个看不懂的错误"。
//
// 判定放在这里而不是写在 src/Cloud.cpp 里，是因为它全是字符串规矩、不碰网络，
// 可以在宿主机上把边角情况全部试一遍（tests/host/http_core_test.cpp）。
//
// `head` 是状态行加上所有头部（到空行为止），不要求以空行结尾。
// `chunked` / `content_length` 两个出参告诉调用方正文该按什么方式读，即使
// 返回 false 也照样填好 —— 调用方读正文时要靠它们。
//
// 返回 true 的条件（缺一不可）：
//   · 状态行是 HTTP/1.1，或者状态行是 HTTP/1.0 但显式说了 `Connection: keep-alive`
//   · 没有任何 `Connection: close`
//   · 有 Content-Length，且是个能解析的十进制数
//   · 不是 chunked（这块代码读 chunked 时不接尾部的 trailer，连不上就别连）
bool http_may_keep_alive(const char* head, size_t len, bool* chunked, size_t* content_length);

#ifdef __cplusplus
}
#endif
