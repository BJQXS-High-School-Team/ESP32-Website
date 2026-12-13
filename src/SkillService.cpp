#include "SkillService.h"

#include <esp_random.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "Config.h"
#include "StorageService.h"
#include "harness_core.h"
#include "skills_core.h"

namespace {

CaptureLog* gLog = nullptr;
bool gReady = false;
skill_state_t gState;

// ---------------------------------------------------------------- the catalog
//
// Keywords are the whole matching mechanism: each hit is worth the same, and a
// skill's priority only breaks ties (see skills_core.c). That is deliberate —
// a board cannot run a classifier, and an operator reading a transcript needs
// to be able to predict the pick from the question. Summaries are what the model
// sees in the system prompt, so they say what the skill DOES, not what it is.

const char* const kWebWords[] = {"html", "css", "网页", "页面", "布局", "样式", "响应式", nullptr};
const char* const kStudyWords[] = {"解释", "为什么", "原理", "讲一下", "概念", "复习", nullptr};
const char* const kDocWords[] = {"总结", "摘要", "分析", "文档", "报告", "长文", "提炼", nullptr};
const char* const kChartWords[] = {"图表", "可视化", "画图", "chart", "plot", "曲线", nullptr};
const char* const kPublishWords[] = {"发布", "托管", "看板", "dashboard", "挂在板上", "内网", nullptr};
const char* const kDeviceWords[] = {"设备", "状态", "抓包", "日志", "连不上", "rssi", "内存", "重启", nullptr};
const char* const kResearchWords[] = {"查一下", "搜一下", "最新", "官网", "引用", "来源", nullptr};
// 界面类的问题和"画个图"重叠（都想要看得见的东西），但落点不同：图是给人读的，
// 界面是给人用的。所以这里的词是"能点、能调"的那些（开关、滑块、面板），
// 不是"图表、曲线"。
const char* const kUiWords[] = {"界面", "看板", "仪表盘", "面板", "控制面板", "卡片",
                                "开关", "滑块", "交互", "设置页", "示意图", "画图", "绘图", "图表", "dashboard", "ui", nullptr};

// Tool bits, named so the catalog below reads as a sentence.
constexpr uint16_t T_DEVICE = 1u << HARNESS_TOOL_DEVICE_STATUS;
constexpr uint16_t T_CAPTURE = 1u << HARNESS_TOOL_CAPTURE_RECENT;
constexpr uint16_t T_LOG_CLEAR = 1u << HARNESS_TOOL_LOG_CLEAR;
constexpr uint16_t T_WRITE = 1u << HARNESS_TOOL_PAGE_WRITE;
constexpr uint16_t T_PAGE_LIST = 1u << HARNESS_TOOL_PAGE_LIST;
constexpr uint16_t T_FETCH = 1u << HARNESS_TOOL_FETCH_URL;
constexpr uint16_t T_SEARCH = 1u << HARNESS_TOOL_WEB_SEARCH;
constexpr uint16_t T_UI = 1u << HARNESS_TOOL_UI_RENDER;

const skill_def_t kCatalog[] = {
    // id, name, summary (what the model sees), keywords, tools, priority
    {"page-publish", "板上发布", "用 page_write 发单页，给出可点开的链接", kPublishWords,
     T_WRITE | T_PAGE_LIST, 3},
    {"web-development", "网页制作", "单页 HTML，内联样式，无外部依赖", kWebWords, T_WRITE | T_PAGE_LIST, 2},
    {"device-ops", "设备排障", "先看 device_status 与抓包，再下结论", kDeviceWords,
     T_DEVICE | T_CAPTURE | T_LOG_CLEAR, 2},
    {"study-assistant", "学习助手", "先给结论，再讲原理，最后给一个例子", kStudyWords, 0, 1},
    {"document-analysis", "长文分析", "先列要点，再给结构，标注出处", kDocWords, T_FETCH, 1},
    {"scientific-visualization", "科研图表", "用 SVG 画坐标轴齐全的图", kChartWords, T_WRITE, 1},
    {"web-research", "联网核实", "先 web_search，再 fetch_url 原文", kResearchWords,
     T_SEARCH | T_FETCH, 1},
    // Keep catalog order stable: the persisted enable mask and body keys use indices.
    {"intelligent-ui", "智能界面", "用 OpenUI Lang 或 CopilotKit 生成交互面板、图表和示意图",
     kUiWords, T_UI, 2},
};

constexpr size_t kCatalogSize = sizeof(kCatalog) / sizeof(kCatalog[0]);

// Bodies live in flash and are fetched one at a time by skill_load. Kept short
// on purpose: 400-700 bytes is enough to change how a model answers, and a
// 3 KB body would cost more prompt than the answer usually saves.
const char kBodyPublish[] =
    "在板上发布一个页面：\n"
    "1. 先想清楚这一页要回答谁的什么问题，一页只做一件事。\n"
    "2. 用单个 HTML 文件，CSS 内联，不引用任何外部脚本、字体或图片 URL"
    "（板子在内网，外部资源大概率加载不出来）。\n"
    "3. 调用 page_write 时 name 用小写字母、数字和连字符，content 传完整 HTML。\n"
    "4. 发布后用 page_list 确认，并把 /p/<name> 链接给用户，不要只说\"已发布\"。\n"
    "5. 覆盖同名页面会直接替换旧内容，删掉之前的版本要主动说明。";

const char kBodyWeb[] =
    "写一个能直接打开的网页：\n"
    "- 结构：<header> 一句话说明这页是什么，<main> 放内容，<footer> 放生成时间。\n"
    "- 样式：<style> 内联，深色底配浅色字足够；系统字体栈（system-ui）不要用 webfont。\n"
    "- 布局：max-width: 68ch 居中，行高 1.6；窄屏靠 max-width 自适应，不要写死 px 宽度。\n"
    "- 交互：只在确实需要时写几行原生 JS，不引入框架。\n"
    "- 无外部请求、无追踪、无自动播放；图片用内联 SVG 或 CSS 渐变代替。\n"
    "- 写完自己读一遍：标签闭合、中文标点、移动端不横向滚动。";

const char kBodyDevice[] =
    "排查板子本身的问题：\n"
    "1. device_status：内存、PSRAM、Wi-Fi、C5 链路、存储挂载，先看有没有明显异常。\n"
    "2. capture_recent：看最近的抓包与日志；过滤 host 只看关心的子系统"
    "（如 c5link、auth、ai）。\n"
    "3. 结论要分清\"看到的现象\"和\"推断的原因\"；没有证据就说不确定，不要编。\n"
    "4. log_clear 会清掉别人的证据，除非用户明确要求，否则不要调用。";

const char kBodyStudy[] =
    "回答学习类问题：\n"
    "- 第一句直接给答案或结论，不要先铺垫背景。\n"
    "- 第二段讲为什么：机制、因果、边界条件。\n"
    "- 第三段给一个最小可验证的例子（能算出来或能跑起来的那种）。\n"
    "- 术语第一次出现时用一句话解释，之后直接用。\n"
    "- 不确定的地方明说\"这点我不确定\"，不要为了完整而编造细节。";

const char kBodyDoc[] =
    "分析长文或文档：\n"
    "- 先给 3-5 条要点，每条一行，按重要性排序。\n"
    "- 再给结构：这份材料在回答什么问题，用了哪几段论证。\n"
    "- 引用原文时标出章节或小节名，不要改写后再加引号。\n"
    "- 材料没说的，明确写\"文中未提及\"。\n"
    "- 需要原文时用 fetch_url 取全文，不要凭标题猜内容。";

const char kBodyChart[] =
    "画数据图表：\n"
    "- 用内联 SVG，viewBox 固定，坐标轴、刻度、单位齐全。\n"
    "- 一条曲线一个颜色，颜色之外再加线型或标记区分（考虑色盲）。\n"
    "- 轴标签写清单位和量级（KB / ms / %），不要只写数字。\n"
    "- 数据点少于 8 个时用柱状图，连续量用折线；不要用饼图。\n"
    "- 图下面用一行字说明数据来源与时间范围。\n"
    "- 附上生成这张图所用的数值，方便核对。";

const char kBodyResearch[] =
    "联网核实信息：\n"
    "- 先 web_search 找候选，看清楚 title/summary 再决定读哪个。\n"
    "- 用 fetch_url 读原文后再下结论；只有摘要时，答案里要说明依据是摘要。\n"
    "- 时间敏感的问题（价格、版本、人事）必须看页面日期。\n"
    "- 给出结论时附上来源 URL；找不到可靠来源就说没找到，不要用常识填空。\n"
    "- 同一条事实最好两个来源，冲突时把冲突讲出来。";

// Shared by the pinned chat skill and the agent's on-demand skill.
const char kBodyUi[] =
    "看板、对比、教学示意图和交互工具用 OpenUI Lang。每行一个赋值，root 为入口，所有引用都要有定义，"
    "参数按顺序，可省略末尾可选参数。直接输出程序；混合 Markdown 时用 ```openui 围栏。不要 v1 JSON 或 JSX。\n"
    "root = Col([Title(\"参数\"),Slider($n,0,10,1,\"数量\"),Button(\"加一\",@Set($n,$n+1)),Text(\"值 \" + $n)])\n$n = 2\n"
    "常用 Col([子项],gap)、Row、Card、Grid([子项],列数,最小宽度,gap)、Badge、Markdown、Math、Input、Select、Timer、Flashcard。"
    "Chart(\"line\",[{x:1,y:2},{x:2,y:5}],\"x\",[\"y\"]) 支持 bar/area/line/pie/donut/scatter。\n"
    "示意图 Svg([Line(10,30,130,30,\"#16a34a\",3),SvgText(\"D+\",70,20,14,\"ink\",\"middle\")],\"0 0 140 50\",\"电平\")。"
    "支持 Rect、Circle、G、Path、Polyline 等。图形坐标可读 $变量。需要时若有 ui_render 工具，用 {} 查询位置参数表，程序仍要写入最终回答。\n"
    "需要自定义脚本时用 ```open-generative-ui 围栏，例 {\"html\":[\"<button>开始</button>\"],\"css\":\"button{padding:8px}\"}。"
    "脚本放 jsFunctions 字符串和 jsExpressions 字符串数组。沙箱中禁止外部依赖。";

const char* bodyFor(uint8_t index) {
  switch (index) {
    case 0: return kBodyPublish;
    case 1: return kBodyWeb;
    case 2: return kBodyDevice;
    case 3: return kBodyStudy;
    case 4: return kBodyDoc;
    case 5: return kBodyChart;
    case 6: return kBodyResearch;
    case 7: return kBodyUi;
    default: return nullptr;
  }
}

// ------------------------------------------------------- edited bodies (2026-12-09)
//
// 一个技能一份正文，存在 LittleFS 的一个值里：`skb<index>`。用序号而不是 id 做名字，
// 这样改 id 不会失去已编辑的正文；读取时长度说了算（存储里不保证有结尾 0），
// 上限用 SKILL_BODY_MAX 兜住 —— 页面上挡住一次，这里再挡一次，因为 /api 是能被
// 直接调的。
//
// 为什么不把正文放进系统提示：`skill_load` 一次只取一份，索引里每条约 70 字节。
// 改正文不会改这个结构，所以"编辑"只是一次 flash 写入，不需要重启、不需要重建目录。

void bodyName(char* out, size_t cap, uint8_t index) {
  snprintf(out, cap, "skb%u", static_cast<unsigned>(index));
}

bool readOverride(uint8_t index, String& out) {
  StorageService& store = StorageService::instance();
  if (!store.mounted()) return false;
  char name[8];
  bodyName(name, sizeof(name), index);
  // 1.8 KB 的缓冲不放栈上：这条路径跑在 http 任务里，栈只有几 KB。
  char* buf = static_cast<char*>(malloc(SKILL_BODY_MAX + 1));
  if (buf == nullptr) return false;
  size_t got = 0;
  const storage_status_t st = store.get(name, buf, SKILL_BODY_MAX, &got);
  const bool ok = (st == STORAGE_OK && got > 0);
  if (ok) out = String(buf, static_cast<unsigned>(got));
  free(buf);
  return ok;
}

bool resolveBody(uint8_t index, String& out) {
  if (readOverride(index, out)) return true;
  const char* builtin = bodyFor(index);
  if (builtin == nullptr) return false;
  out = String(builtin);
  return true;
}

// 开机扫一遍：列表页要显示"这份正文是改过的、多大"，但列表不该每读一次就翻一遍 flash。
bool gEdited[SKILLS_MAX];
uint16_t gEditedBytes[SKILLS_MAX];

void scanOverrides() {
  for (size_t i = 0; i < SKILLS_MAX; ++i) {
    gEdited[i] = false;
    gEditedBytes[i] = 0;
  }
  for (size_t i = 0; i < kCatalogSize; ++i) {
    String body;
    if (!readOverride(static_cast<uint8_t>(i), body)) continue;
    gEdited[i] = true;
    gEditedBytes[i] = static_cast<uint16_t>(body.length() > 0xFFFFu ? 0xFFFFu : body.length());
  }
}

// ------------------------------------------------------------- persistence
//
// One settings value, one line: "v1|<mask>". A mask rather than a name list so a
// renamed skill does not lose its setting, and a version prefix so a future
// format can be told apart instead of misparsed.
constexpr const char* kStoreName = "skills";
constexpr const char* kStoreVersion = "v1|";

void logLine(const char* fmt, ...) {
  if (gLog == nullptr) return;
  char buf[160];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  gLog->add(CAP_HTTP, String("skill"), String("skills"), 0, String(buf), 0);
}

void persist() {
  StorageService& store = StorageService::instance();
  if (!store.mounted()) return;
  char text[16];
  const int n = snprintf(text, sizeof(text), "%s%u", kStoreVersion,
                         (unsigned)gState.enabled);
  if (n <= 0) return;
  const storage_status_t st = store.put(kStoreName, text, (size_t)n);
  if (st != STORAGE_OK) logLine("mask not saved: %s", storage_status_name(st));
}

void load() {
  skills_state_init(&gState);
  StorageService& store = StorageService::instance();
  if (!store.mounted()) return;
  char text[32] = {0};
  size_t got = 0;
  if (store.get(kStoreName, text, sizeof(text) - 1, &got) != STORAGE_OK || got == 0) return;
  text[got] = '\0';
  const size_t versionLen = strlen(kStoreVersion);
  if (strncmp(text, kStoreVersion, versionLen) != 0) {
    logLine("unknown format, keeping the default mask");
    return;
  }
  unsigned mask = 0;
  if (sscanf(text + versionLen, "%u", &mask) != 1) {
    logLine("mask not readable, keeping the default");
    return;
  }
  // Only the bits this build actually has: a mask written by a firmware with
  // more skills must not silently enable bits that mean something else here.
  skills_state_from_mask(&gState, (uint8_t)(mask & 0xFFu));
}

String jsonEscape(const String& text) {
  String out;
  out.reserve(text.length() + 8);
  for (size_t i = 0; i < text.length(); ++i) {
    const char c = text[i];
    switch (c) {
      case '"': out += F("\\\""); break;
      case '\\': out += F("\\\\"); break;
      case '\n': out += F("\\n"); break;
      case '\r': break;
      case '\t': out += F(" "); break;
      default:
        if (static_cast<uint8_t>(c) < 0x20) {
          out += ' ';
        } else {
          out += c;
        }
        break;
    }
  }
  return out;
}

}  // namespace

namespace SkillService {

bool begin(CaptureLog* log) {
  gLog = log;
  load();
  scanOverrides();
  gReady = true;
  unsigned edited = 0;
  for (size_t i = 0; i < kCatalogSize; ++i) {
    if (gEdited[i]) ++edited;
  }
  logLine("%u skills, mask 0x%04llX, %u edited body", static_cast<unsigned>(kCatalogSize),
          static_cast<unsigned long long>(gState.enabled), edited);
  return true;
}

bool ready() { return gReady; }

bool persistent() { return StorageService::instance().mounted(); }

size_t count() { return kCatalogSize; }

uint8_t enabledMask() { return skills_enabled_mask(&gState); }

String promptBlock(const String& question) {
  if (!gReady || question.length() == 0) return String();
  skill_plan_t plan;
  skills_plan(kCatalog, kCatalogSize, &gState, question.c_str(), question.length(), &plan);
  char index[SKILLS_INDEX_MAX + 1];
  skills_index(kCatalog, kCatalogSize, &gState, &plan, index, sizeof(index));
  return String(index);
}

bool enabledEntry(size_t i, const char*& id, const char*& name) {
  if (!gReady || i >= kCatalogSize || !skills_is_enabled(&gState, i)) return false;
  id = kCatalog[i].id;
  name = kCatalog[i].name;
  return true;
}

static String loadError(const char* reason) {
  String out;
  out.reserve(420);
  out = F("{\"ok\":false,\"error\":\"");
  out += reason;
  out += F("\",\"available_ids\":[");
  const char* first = nullptr;
  for (size_t i = 0; i < kCatalogSize; ++i) {
    if (!skills_is_enabled(&gState, i)) continue;
    if (first) out += ',';
    else first = kCatalog[i].id;
    out += '"';
    out += kCatalog[i].id;
    out += '"';
  }
  out += F("],\"message\":\"");
  if (first) {
    out += F("只用 available_ids 中的完整 ID。没有合适技能就继续回答，不要猜别名。\",\"example\":{\"id\":\"");
    out += first;
    out += F("\"}}");
  } else {
    out += F("没有启用的技能，请直接回答，不要重试。\"}");
  }
  return out;
}

String bodyJson(const String& id, size_t maxBytes) {
  if (!id.length()) return loadError("缺少字符串参数 id");
  const int index = skills_load_index(kCatalog, kCatalogSize, id.c_str(), id.length());
  if (index < 0) {
    return loadError("没有这个技能");
  }
  const uint8_t at = static_cast<uint8_t>(index);
  if (!skills_is_enabled(&gState, at)) {
    return loadError("这个技能被停用了");
  }
  String body;
  if (!resolveBody(at, body)) return String(F("{\"ok\":false,\"message\":\"技能正文缺失\"}"));
  const size_t bodyLen = body.length();
  const size_t keep = (maxBytes > 0 && bodyLen > maxBytes) ? maxBytes : bodyLen;

  String out;
  out.reserve(keep + 160);
  out += F("{\"ok\":true,\"id\":\"");
  out += skills_id(kCatalog, kCatalogSize, at);
  out += F("\",\"name\":\"");
  out += skills_name(kCatalog, kCatalogSize, at);
  out += F("\",\"tools\":\"");
  char names[128];
  harness_mask_names(kCatalog[at].tools, names, sizeof(names));
  out += names;
  out += F("\",\"body\":\"");
  // The body is written by hand with real newlines; escaping it here keeps the
  // writer readable and means one mistake cannot break the JSON.
  out += jsonEscape(body.substring(0, keep));
  out += F("\"}");
  return out;
}

String listJson() {
  String out;
  out.reserve(1200);
  out += F("[");
  for (size_t i = 0; i < kCatalogSize; ++i) {
    if (i > 0) out += ',';
    const uint8_t at = static_cast<uint8_t>(i);
    out += F("{\"id\":\"");
    out += skills_id(kCatalog, kCatalogSize, at);
    out += F("\",\"name\":\"");
    out += skills_name(kCatalog, kCatalogSize, at);
    out += F("\",\"summary\":\"");
    out += jsonEscape(kCatalog[i].summary == nullptr ? "" : String(kCatalog[i].summary));
    out += F("\",\"enabled\":");
    out += skills_is_enabled(&gState, at) ? F("true") : F("false");
    out += F(",\"edited\":");
    out += gEdited[i] ? F("true") : F("false");
    out += F(",\"bytes\":");
    const size_t bodyBytes = gEdited[i]
                                 ? static_cast<size_t>(gEditedBytes[i])
                                 : (bodyFor(at) == nullptr ? 0 : strlen(bodyFor(at)));
    out += String(static_cast<unsigned>(bodyBytes));
    out += F(",\"tools\":\"");
    char names[128];
    harness_mask_names(kCatalog[i].tools, names, sizeof(names));
    out += names;
    out += F("\"}");
  }
  out += F("]");
  return out;
}

bool setEnabled(const String& id, bool on, char* why, size_t whyCap) {
  if (why != nullptr && whyCap > 0) why[0] = '\0';
  const int index = skills_find(kCatalog, kCatalogSize, id.c_str(), id.length());
  if (index < 0) {
    if (why != nullptr && whyCap > 0) {
      snprintf(why, whyCap, "%s", "没有这个技能");
    }
    return false;
  }
  if (!skills_set_enabled(&gState, static_cast<uint8_t>(index), on)) return false;
  persist();
  logLine("%s %s", on ? "enabled" : "disabled", skills_id(kCatalog, kCatalogSize, (uint8_t)index));
  return true;
}

bool setBody(const String& id, const String& text, char* why, size_t whyCap) {
  if (why != nullptr && whyCap > 0) why[0] = '\0';
  const int index = skills_find(kCatalog, kCatalogSize, id.c_str(), id.length());
  if (index < 0) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个技能");
    return false;
  }
  if (text.length() == 0) {
    if (why != nullptr && whyCap > 0) {
      snprintf(why, whyCap, "%s", "正文不能是空的；要恢复内置正文请点「恢复内置」");
    }
    return false;
  }
  if (text.length() > SKILL_BODY_MAX) {
    if (why != nullptr && whyCap > 0) {
      snprintf(why, whyCap, "正文太长：%u 字节，上限 %u 字节", static_cast<unsigned>(text.length()),
               static_cast<unsigned>(SKILL_BODY_MAX));
    }
    return false;
  }
  StorageService& store = StorageService::instance();
  if (!store.mounted()) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "存储没挂上，改了也存不住");
    return false;
  }
  char name[8];
  bodyName(name, sizeof(name), static_cast<uint8_t>(index));
  const storage_status_t st = store.put(name, text.c_str(), text.length());
  if (st != STORAGE_OK) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", storage_status_name(st));
    return false;
  }
  gEdited[index] = true;
  gEditedBytes[index] = static_cast<uint16_t>(text.length());
  logLine("body of %s saved (%u B)", skills_id(kCatalog, kCatalogSize, static_cast<uint8_t>(index)),
          static_cast<unsigned>(text.length()));
  return true;
}

bool resetBody(const String& id, char* why, size_t whyCap) {
  if (why != nullptr && whyCap > 0) why[0] = '\0';
  const int index = skills_find(kCatalog, kCatalogSize, id.c_str(), id.length());
  if (index < 0) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "没有这个技能");
    return false;
  }
  StorageService& store = StorageService::instance();
  if (!store.mounted()) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", "存储没挂上，没有可恢复的正文");
    return false;
  }
  char name[8];
  bodyName(name, sizeof(name), static_cast<uint8_t>(index));
  const storage_status_t st = store.erase(name);
  if (st != STORAGE_OK && st != STORAGE_ERR_NOT_FOUND) {
    if (why != nullptr && whyCap > 0) snprintf(why, whyCap, "%s", storage_status_name(st));
    return false;
  }
  gEdited[index] = false;
  gEditedBytes[index] = 0;
  logLine("body of %s back to built-in", skills_id(kCatalog, kCatalogSize, static_cast<uint8_t>(index)));
  return true;
}

String bodyTextJson(const String& id) {
  const int index = skills_find(kCatalog, kCatalogSize, id.c_str(), id.length());
  if (index < 0) return String(F("{\"ok\":false,\"message\":\"没有这个技能\"}"));
  const uint8_t at = static_cast<uint8_t>(index);
  String body;
  if (!resolveBody(at, body)) return String(F("{\"ok\":false,\"message\":\"技能正文缺失\"}"));
  String out;
  out.reserve(body.length() + 200);
  out += F("{\"ok\":true,\"id\":\"");
  out += skills_id(kCatalog, kCatalogSize, at);
  out += F("\",\"name\":\"");
  out += skills_name(kCatalog, kCatalogSize, at);
  out += F("\",\"edited\":");
  out += gEdited[at] ? F("true") : F("false");
  out += F(",\"bytes\":");
  out += String(static_cast<unsigned>(body.length()));
  out += F(",\"max\":");
  out += String(static_cast<unsigned>(SKILL_BODY_MAX));
  out += F(",\"body\":\"");
  out += jsonEscape(body);
  out += F("\"}");
  return out;
}

}  // namespace SkillService
