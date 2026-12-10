#pragma once

#include <stddef.h>

// mbedTLS 的内存来源。
//
// 这块板子上有两种堆：内部堆（约 45 KB 空闲，最大连续块 30 KB 上下）和
// PSRAM（8 MB）。ESP-IDF 预编译的 sdkconfig 里 `CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC`
// 是 1，也就是 mbedTLS 只从内部堆拿内存 —— 一次 TLS 握手要 in 16 KB + out 4 KB
// 的连续记录缓冲，加上上下文与证书，内部堆在"页面、SDIO 链路、agent 的栈"都
// 活着的时候凑不出来，于是 connect 在 200 ms 内就回
// `SSL - Memory allocation failed`，而且这句话不会告诉你是谁要的。
//
// 这里换掉那个分配器：小的分配（≤ 512 B，mbedTLS 的上下文、状态机、握手缓冲）
// 仍然走内部堆 —— 硬件 AES/SHA 的 DMA 只认内部内存；大的分配（记录缓冲、
// 证书链）先试 PSRAM，失败再退回内部堆。PSRAM 有 8 MB，握手再也不会因为
// 内部堆碎片而失败。
namespace TlsMem {

// 装一次就够（幂等）。必须在任何 TLS 连接之前调用 —— main.cpp 的 setup()。
void install();

struct Stats {
  unsigned live;      // 当前活着的块数
  unsigned bytes;     // 当前占用字节
  unsigned peakBytes; // 峰值占用
  unsigned failures;  // 分配失败次数（每次都会在串口留一行）
};

Stats stats();

}  // namespace TlsMem
