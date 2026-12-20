#pragma once

#include "BuiltinGames.h"
#include "NativeText.h"

namespace PlayPage {

// 街机厅统一壳层：只取内置街机厅 <main> 的游戏列表，套上公共 UiKit。
String hub(const BuiltinGame& hub);

// 内置游戏仍按原来的全屏样式运行，统一壳层只包在容器里，用 iframe 隔离
// 游戏自己的全局样式、键盘/触屏事件和 100dvh 布局。
String frame(const BuiltinGame& game);

// 404 也回到统一壳层，不再单独维护一套深色页面。
String notFound(const String& name);

}  // namespace PlayPage
