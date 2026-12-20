#ifndef STUDIO_PAGE_H
#define STUDIO_PAGE_H

#include "NativeText.h"

// App Studio：文件树 + 编辑器 + 草稿预览 + 版本/发布，全部走 /api/workspace。
// 页面自己不做任何判断——真假都由板子上的 WorkspaceStore 说了算，页面只负责把
// 它的回答摆出来，这样"页面上看着对、链接里不对"这种分歧不可能发生。
namespace StudioPage {
String html(const String& apIp);
}  // namespace StudioPage

#endif
