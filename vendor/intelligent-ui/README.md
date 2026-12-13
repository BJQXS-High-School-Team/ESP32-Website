# Intelligent UI 浏览器资源

来源均为 MIT，原许可及打包依赖的声明见 LICENSE.* 和 NOTICE.txt。

- [Thesys open-intelligent-ui](https://github.com/thesysdev/open-intelligent-ui/tree/068982d3135664386641faab7f2c31feebb1969f) 的应用组件库、预览入口、主题、SearchImage、复制动作。使用上游锁定的 React Lang 和 Intelligent UI Library。移除 Map、MapMarker、路线服务和演示数据。维基图片请求改由浏览器直接发出，受网络与跨域限制。模型用的精简参数表来自该提交的 src/generated/system-prompt.txt。
- [CopilotKit OpenIntelligentUI](https://github.com/CopilotKit/OpenIntelligentUI/tree/a8bb8e3df242056ce5990a52c9429bd305fa04d7) 的 open-generative-ui 内容类型、frame-content、设计系统与高度测量。去掉 CDN 导入和行程动画，沿用板端 SSE，在完整回答到达后执行脚本。未引入两个项目的 Next.js 服务或模型中间件。

## 重建

在此目录运行以下命令。固件通过 PlatformIO 嵌入已提交的 gzip 文件，普通编译不需要 Node.js。

```sh
npm ci --legacy-peer-deps --ignore-scripts
npm run build
```

更新依赖后同时检查 NOTICE.txt、src/AgentTools.cpp 的 ui_render 参数表和 src/UiRuntime.cpp 的资源缓存版本。在仓库根目录运行 node tools/answer_browser_test.js，需要 Playwright 和 Chromium。

## 运行边界

首次遇到面板时，浏览器按版本 URL 读取本地 HTTP 缓存。未命中时从板子下载。每个页面复用一份静态 OpenUI Blob 文档，关闭页面时由浏览器释放。图文混排时第一段 OpenUI 声明可以流式显示。上游 Code 和 Markdown 自带代码块。仅在底层组件确实调用 Prism 时才注册高亮语法，所有依赖仍在同一个离线包里。两种面板使用只有 allow-scripts 的独立 iframe。OpenUI 程序经 postMessage 传入，父页按消息源匹配面板。CopilotKit HTML 只进入沙箱 srcdoc。沙箱限制访问父页面和外部资源，不能限制脚本 CPU 和内存消耗。OpenUI 的模型工具调用、任意外链跳转、剪贴板等能力受宿主和浏览器权限限制。声明示例见 [UI-SCHEMA](../../docs/UI-SCHEMA.md)。
