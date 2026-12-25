#include "PlayPage.h"

#include <string.h>

#include "PortalPages.h"
#include "UiKit.h"

namespace {

struct GameLabel {
  const char* name;
  const char* title;
};

const GameLabel kLabels[] = {
    {"arcade", "街机厅"},
    {"archers", "弓箭手们"},
    {"neon-drift", "NEON DRIFT"},
    {"orbital-siege", "ORBITAL SIEGE"},
    {"stack-tower", "STACK TOWER"},
    {"block-fall", "BLOCK FALL"},
    {"lantern-run", "LANTERN RUN"},
    {"pulse-grid", "PULSE GRID"},
    {"gravity-well", "GRAVITY WELL"},
    {"crypt-run", "CRYPT RUN"},
    {"neon-break", "NEON BREAK"},
    {"pipe-works", "PIPE WORKS"},
    {"duel-pool", "DUEL POOL"},
    {"duel-c4", "FOUR IN A ROW"},
    {"duel-memory", "MEMORY DUEL"},
    {"duel-tug", "TUG RELAY"},
};

const char* labelFor(const BuiltinGame& game) {
  for (const GameLabel& label : kLabels) {
    if (strcmp(label.name, game.name) == 0) return label.title;
  }
  return game.name;
}

// 只作用于街机厅内容，不覆盖 UiKit 的侧栏、顶栏和其它页面。配色全部走公共
// tokens，所以跟随主题切换；卡片缩略图仍是原来的几何 CSS 画。
const char kArcadeCss[] = R"CSS(
.arcade{width:100%}
.arcade .lead{color:var(--dim);max-width:none;margin:0 0 var(--s-4);
  font-size:var(--fs-sm);line-height:1.75}
.arcade .lead b{color:var(--text);font-weight:600}
.arcade code{font-family:var(--mono);font-size:var(--fs-xs);color:var(--text);
  background:var(--surface-2);border:1px solid var(--line);border-radius:6px;
  padding:1px 5px;word-break:break-word}
.arcade .grid{display:grid;gap:var(--s-3);
  grid-template-columns:repeat(auto-fit,minmax(258px,1fr))}
.arcade .card{position:relative;display:flex;flex-direction:column;gap:var(--s-2);
  border:1px solid var(--line);border-radius:var(--r-lg);padding:var(--s-3) var(--s-3) var(--s-4);
  background:var(--surface);overflow:hidden;box-shadow:var(--shadow);
  transition:border-color .18s,transform .18s}
.arcade .card:hover{border-color:color-mix(in srgb,var(--c) 52%,var(--line));transform:translateY(-2px)}
.arcade .card::after{content:'';position:absolute;inset:auto -30% -58% -30%;height:120px;
  background:radial-gradient(closest-side,var(--c),transparent 72%);opacity:.12;pointer-events:none}
.arcade .art{height:82px;border-radius:var(--r-sm);border:1px solid var(--line);
  position:relative;overflow:hidden;background:#070b14}
.arcade .art i{position:absolute;left:0;right:0;top:0;bottom:0;inset:0;display:block}
.arcade .name{font-size:var(--fs);font-weight:700;letter-spacing:.02em;display:flex;
  align-items:baseline;gap:var(--s-2);color:var(--text)}
.arcade .name em{font-style:normal;font-size:11px;letter-spacing:.16em;font-weight:600;
  margin-left:5px;color:var(--dim);color:color-mix(in srgb,var(--c) 58%,var(--text))}
.arcade .blurb{color:var(--dim);font-size:var(--fs-sm);line-height:1.65;margin:0;min-height:3.3em}
.arcade .meta{display:flex;align-items:center;gap:6px;flex-wrap:wrap;
  font-size:var(--fs-xs);color:var(--dim)}
.arcade .meta b{color:var(--dim);font-weight:500}
.arcade .tag{border:1px solid var(--line);border-radius:var(--r-pill);padding:2px 8px;
  background:var(--surface-2);color:var(--dim)}
.arcade a.play{margin-top:auto;display:inline-flex;align-items:center;gap:7px;
  align-self:flex-start;border:0;border-radius:var(--r-sm);min-height:36px;padding:0 14px;
  font-weight:650;font-size:var(--fs-sm);color:#0b171d;background:var(--c);text-decoration:none}
.arcade a.play:hover{text-decoration:none;filter:brightness(1.06)}
.arcade a.play:active{transform:scale(.98)}
.arcade .sec{display:flex;align-items:baseline;flex-wrap:wrap;gap:var(--s-2);
  font-size:var(--fs-lg);letter-spacing:.02em;color:var(--text);
  margin:var(--s-5) 0 var(--s-3);font-weight:650}
.arcade .sec em{font-style:normal;letter-spacing:.02em;text-transform:none;
  color:var(--dim);font-size:var(--fs-xs);font-weight:400}
.arcade .note{margin:var(--s-5) 0 0;border:1px solid var(--line);border-radius:var(--r);
  padding:var(--s-4);background:var(--surface);color:var(--dim);
  font-size:var(--fs-sm);line-height:1.8}
.arcade .note b{color:var(--text)}
@media(max-height:640px){
  .arcade .lead,.arcade .blurb,.arcade .meta,.arcade .card:after{display:none}
  .arcade .grid{grid-template-columns:repeat(auto-fit,minmax(178px,1fr));gap:8px}
  .arcade .card{padding:8px;gap:4px}
  .arcade .name{font-size:13px;min-height:24px;flex-wrap:wrap}
  .arcade .art{height:42px}
  .arcade .sec{margin:4px 0 8px}
  .arcade a.play{width:100%;min-height:40px;justify-content:center}
}
@media (prefers-reduced-motion:reduce){.arcade .card{transition:none}.arcade .card:hover{transform:none}}
)CSS";

const char kFrameCss[] = R"CSS(
html,body{overscroll-behavior-x:none}
body{overflow:hidden}
.play-stage{position:fixed;left:0;right:44px;top:0;height:var(--view,100vh);background:#04060b}
.play-stage iframe{display:block;width:100%;height:100%;border:0}
.play-exit{position:fixed;right:0;top:0;width:44px;height:var(--view,100vh);display:flex;
  align-items:center;justify-content:center;writing-mode:vertical-rl;letter-spacing:4px;
  background:var(--surface);color:var(--text);text-decoration:none;font-size:14px}
)CSS";

}  // namespace

namespace PlayPage {

String hub(const BuiltinGame& hubGame) {
  const char* begin = hubGame.html;
  const char* end = hubGame.html + hubGame.length;

  // 旧的独立街机厅自带 header 和大标题；统一壳层后只取正文，从说明段落开始，
  // 标题只留在顶栏面包屑里，和站内其它页面保持一致。
  const char* mainTag = strstr(begin, "<main");
  if (mainTag != nullptr && mainTag < end) {
    const char* after = strchr(mainTag, '>');
    if (after != nullptr && after < end) begin = after + 1;
    const char* close = strstr(begin, "</main>");
    if (close != nullptr) end = close;
    const char* lead = strstr(begin, "<p class=\"lead\"");
    if (lead != nullptr && lead < end) begin = lead;
  }

  String out;
  out.reserve(static_cast<size_t>(end - begin) + 10000);
  out += F("<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">");
  out += UiKit::head();
  out += F("<title>街机厅 · IFLYTEK TRACE</title><link rel=\"icon\" href=\"/favicon.svg\">"
           "<style>");
  out += F(kArcadeCss);
  out += F("</style></head><body>");
  out += UiKit::shell("/play", "街机厅", "");
  out += F("<div class=\"arcade\">\n");
  out.concat(begin, static_cast<unsigned int>(end - begin));
  out += F("\n</div></main></div></div><script src=\"/shell.js\"></script></body></html>");
  return out;
}

String frame(const BuiltinGame& game) {
  const char* title = labelFor(game);
  String out;
  out.reserve(2200);
  out += F("<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">");
  out += UiKit::head();
  out += F("<title>");
  out += title;
  out += F(" · 街机厅</title><link rel=\"icon\" href=\"/favicon.svg\"><style>");
  out += F(kFrameCss);
  out += F("</style></head><body>");
  out += F("<a class=\"play-exit\" href=\"/play\">返回街机厅</a>");
  out += F("<div class=\"play-stage\"><iframe src=\"/play/");
  out += game.name;
  out += F("/raw\" title=\"");
  out += title;
  out += F("\" allow=\"autoplay; fullscreen\" allowfullscreen loading=\"eager\"></iframe></div>"
           "<script src=\"/shell.js\"></script></body></html>");
  return out;
}

String notFound(const String& name) {
  String out;
  out.reserve(2600);
  out += F("<!doctype html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">");
  out += UiKit::head();
  out += F("<title>没有这个板载页面 · 街机厅</title><link rel=\"icon\" href=\"/favicon.svg\">"
           "</head><body>");
  out += UiKit::shell("/play", "没有这个板载页面",
                      "<a class=\"btn ghost sm\" href=\"/play\">← 返回街机厅</a>");
  out += F("<div class=\"stack\" style=\"max-width:920px;margin:0 auto\">"
           "<div class=\"card empty\" style=\"padding:var(--s-5)\"><b>没有这个板载页面</b>"
           "<span><code>");
  out += PortalPages::escape(name);
  out += F("</code> 不在固件里。可以玩的页面都在下面，也可以直接回街机厅。</span></div>"
           "<div class=\"card\"><div class=\"row\">");
  for (size_t i = 0; i < BuiltinGames::count(); ++i) {
    const BuiltinGame& item = BuiltinGames::at(i);
    if (strcmp(item.name, "arcade") == 0) continue;
    out += F("<a class=\"btn ghost sm\" href=\"/play/");
    out += item.name;
    out += F("\">");
    out += labelFor(item);
    out += F("</a>");
  }
  out += F("</div></div></div></main></div></div><script src=\"/shell.js\"></script></body></html>");
  return out;
}

}  // namespace PlayPage
