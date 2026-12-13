#pragma once

#include <Arduino.h>

// 统一的外观：一份 CSS、一段壳层脚本、一套由固件生成出来的导航。
//
// 为什么放在固件里而不是构建产物：这个项目没有打包器，页面就是 C++ 里的字面量，
// 由 HTTP 层直接从 flash 交给浏览器。/ui.css 与 /ui.js 走 `out.raw`（PSRAM/flash
// 指针直发），一个字节的堆都不占；页面里的 `@@SHELL@@` 由 `shell()` 在拼接时填好，
// 所以没有 JS 也能看到完整的侧栏与标题，脚本只负责折叠、抽屉和主题。
namespace UiKit {

// 设计 tokens + 组件样式，服务在 /ui.css。
const char* css();
size_t cssLength();

// 主题（自动/深/浅）、侧栏折叠、窄屏抽屉。服务在 /shell.js。
const char* script();
size_t scriptLength();

// `@@UIHEAD@@` 的内容：在 <head> 里先把 data-theme 定下来，避免刷新时闪一下白。
String head();
// 只写视口与主题初始化。桌面直接把公共 CSS 写进 HTML。
String themeHead();
void icon(String& out, const char* name);

// `@@SHELL@@` 的内容：侧栏 + 顶栏 + <main> 的开头。页面自己负责收尾
// （`</main></div></div>` 与 `/shell.js`），这样每页的正文都不用改结构。
//
// `active` 是 / 开头的路径（用于 aria-current 与面包屑），`title` 是页面名，
// `subtitle` 放在标题下面一行；`actions` 是顶栏右侧的按钮 HTML（可以为空）。
String shell(const String& active, const String& title, const String& subtitle, const String& actions);

}  // namespace UiKit
