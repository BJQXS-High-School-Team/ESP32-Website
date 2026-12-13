#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""智能界面（Intelligent UI）的对比度闸门。

渲染器用 `color-mix(in srgb,currentColor …)` 和页面主题变量上色，只看样式表读不出
最终像素；同一个控件还必须同时活在深色（`--bg:#111a20`）与浅色（`--bg:#edf3f2`）两套
调色板上。所以这里在真 Chrome 里把 25 个白名单组件渲染两遍，然后沿着祖先链把半透明
背景和 opacity 复合出来，按 WCAG 公式算：

  正文      >= 4.5:1
  大字号    >= 3:1      （>= 24 px，或 >= 18.66 px 粗体）
  控件边缘  >= 3:1      （WCAG 1.4.11，控件本身得看得出来）

调色板直接从 `src/UiKit.cpp` 的 `:root` 与 `html[data-theme="light"]` 里读，改了主题
这里自动跟上；`src/UiRuntime.cpp` 的 CSS 与 `UIRender` 脚本也是现场提取，跑的就是
浏览器拿到的那份字节。

    python -X utf8 tools/uir_contrast_check.py
    python -X utf8 tools/uir_contrast_check.py --chrome "C:/Program Files/Google/Chrome/Application/chrome.exe"

通过时打印 PASS；有低于 AA 的配对就逐条打印选择器、两种颜色和比值，退出码 1。
`tools/after_run_check.py` 把它当成静态检查的一步（--static 那组）。
"""
import argparse
import asyncio
import json
import os
import pathlib
import re
import sys
import tempfile
import urllib.request

import websockets

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import pages_browser_check as PBC  # noqa: E402  (path set above)
from pages_browser_check import (  # noqa: E402
    DevTools, free_port, new_target, start_chrome, wait_for_devtools,
)

ROOT = pathlib.Path(HERE).parent
RUNTIME = ROOT / "src" / "UiRuntime.cpp"
KIT = ROOT / "src" / "UiKit.cpp"

# 每个组件至少出现一次，才能证明它两套配色都读得清。控件一律自带 label —— 渲染器不会
# 替一个没有标题的输入框编名字，缺了 label 的控件在真实页面上也是缺的。
DOC_JS = r"""{
  v: 1,
  root: {
    t: 'column',
    children: [
      { t: 'card', props: { title: '卡片标题' }, children: [
        { t: 'title', props: { text: '一级标题' } },
        { t: 'text', props: { text: '普通正文一行，用来量常规字号的对比度。' } },
        { t: 'markdown', props: { text: '**粗体**、`代码` 和一段段落。' } },
        { t: 'codeblock', props: { code: 'int x = 1;', lang: 'c' } },
        { t: 'badge', props: { text: '正常', tone: 'ok' } },
        { t: 'badge', props: { text: '警告', tone: 'warn' } },
        { t: 'badge', props: { text: '失败', tone: 'bad' } },
        { t: 'table', props: { columns: ['列一', '列二'], rows: [['值一', '值二']] } },
        { t: 'metric', props: { label: '用量', value: '72', unit: '%' } },
        { t: 'progress', props: { value: 40, max: 100, label: '进度' } },
        { t: 'divider', props: { text: '分隔' } },
      ] },
      { t: 'callout', props: { text: '提示正文', tone: 'ok' } },
      { t: 'callout', props: { text: '警告正文', tone: 'warn' } },
      { t: 'callout', props: { text: '错误正文', tone: 'bad' } },
      { t: 'tabs', props: { tabs: ['第一页', '第二页'] }, children: [
        { t: 'text', props: { text: '第一页内容' } },
        { t: 'text', props: { text: '第二页内容' } },
      ] },
      { t: 'accordion', children: [
        { t: 'column', children: [
          { t: 'title', props: { text: '折叠标题' } },
          { t: 'text', props: { text: '折叠里的正文' } },
        ] },
      ] },
      { t: 'timeline', children: [
        { t: 'text', props: { text: '第一步', time: '10:00' } },
        { t: 'text', props: { text: '第二步', time: '10:05' } },
      ] },
      { t: 'field', props: { label: '文本输入' }, children: [
        { t: 'input', props: { placeholder: '请输入内容', value: '' } },
      ] },
      { t: 'field', props: { label: '多行输入' }, children: [
        { t: 'textarea', props: { placeholder: '多行内容' } },
      ] },
      { t: 'field', props: { label: '下拉选择' }, children: [
        { t: 'select', props: { options: ['选项甲', '选项乙'], value: '选项甲' } },
      ] },
      { t: 'checkbox', props: { label: '勾选项', value: true } },
      { t: 'radiogroup', props: { label: '单选组', options: ['甲', '乙'], value: '甲' } },
      { t: 'segmented', props: { options: ['日', '周'], value: '日' } },
      { t: 'slider', props: { label: '滑动条', min: 0, max: 10, value: 5 } },
      { t: 'stepper', props: { label: '步进', min: 0, max: 9, value: 3 } },
      { t: 'switch', props: { label: '开关', value: true } },
      { t: 'datepicker', props: { label: '日期', value: '2026-12-13' } },
      { t: 'chart', props: { type: 'multi', series: '1,3,2,5,4,6;3,2,4,1,5,2;2,2,3,3,2,4', labels: '甲,乙,丙,丁,戊,己', label: '三组序列' } },
      { t: 'button', props: { text: '普通按钮', style: 'primary' } },
      { t: 'button', props: { text: '次要按钮' } },
      { t: 'row', children: [
        { t: 'metric', props: { label: '左', value: '1' } },
        { t: 'metric', props: { label: '右', value: '2' } },
      ] },
      { t: 'grid', props: { cols: 2 }, children: [
        { t: 'text', props: { text: '网格一' } },
        { t: 'text', props: { text: '网格二' } },
      ] },
    ],
  },
}"""

MEASURE_JS = r"""function parse(c) {
  c = String(c || '').trim();
  if (!c || c === 'transparent') return [0, 0, 0, 0];
  let m = c.match(/^rgba?\\(([^)]+)\\)$/);
  if (m) {
    const p = m[1].split(/[,\\s/]+/).filter(Boolean).map(Number);
    return [p[0], p[1], p[2], p.length > 3 ? p[3] : 1];
  }
  m = c.match(/^color\\(srgb ([^)]+)\\)$/);
  if (m) {
    const p = m[1].split(/[\\s/]+/).filter(Boolean).map(Number);
    return [p[0] * 255, p[1] * 255, p[2] * 255, p.length > 3 ? p[3] : 1];
  }
  return [0, 0, 0, 1];
}
function over(fg, bg) {
  const a = fg[3] + bg[3] * (1 - fg[3]);
  if (a <= 0) return [0, 0, 0, 0];
  const mix = (i) => (fg[i] * fg[3] + bg[i] * bg[3] * (1 - fg[3])) / a;
  return [mix(0), mix(1), mix(2), a];
}
function lum(c) {
  const f = (v) => { v /= 255; return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); };
  return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2]);
}
function ratio(a, b) {
  const la = lum(a), lb = lum(b);
  return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05);
}
function opacityChain(el) {
  let o = 1;
  for (let n = el; n && n.nodeType === 1; n = n.parentElement) o *= parseFloat(getComputedStyle(n).opacity || '1');
  return o;
}
function backdrop(el) {
  // Composite from the document root down to el's parent: the true backdrop.
  const chain = [];
  for (let n = el; n && n.nodeType === 1; n = n.parentElement) chain.unshift(n);
  let bg = [255, 255, 255, 1];
  for (const n of chain) bg = over(parse(n ? getComputedStyle(n).backgroundColor : ''), bg);
  return bg;
}
function boundary(el, st) {
  // WCAG 1.4.11 asks that a control be identifiable against the colours around
  // it. A filled button satisfies that with its fill; an outlined one with its
  // border. Either counts, and a native widget (appearance != none) paints
  // itself, so its computed border colour says nothing about the pixels.
  if (st.appearance && st.appearance !== 'none') return { ok: true, native: true };
  const outer = backdrop(el.parentElement || el);
  const own = backdrop(el);
  const fill = ratio(own, outer);
  let border = 0;
  for (const side of ['borderTopColor', 'borderLeftColor']) {
    const e = parse(st[side]);
    if (e[3] < 0.08) continue;
    border = Math.max(border, ratio(over(e, outer), outer), ratio(over(e, own), own));
  }
  return { ok: fill >= 3 || border >= 3, fill: +fill.toFixed(2), border: +border.toFixed(2) };
}
function visible(el) {
  const r = el.getBoundingClientRect();
  const st = getComputedStyle(el);
  return r.width > 0 && r.height > 0 && st.visibility !== 'hidden' && st.display !== 'none';
}
function name(el) {
  let s = el.tagName.toLowerCase();
  if (el.className && typeof el.className === 'string') s += '.' + el.className.trim().split(/\\s+/).join('.');
  return s;
}
function textRuns(el) {
  // Only the element's own text, so a wrapper does not report its child twice.
  let t = '';
  for (const n of el.childNodes) if (n.nodeType === 3) t += n.nodeValue;
  return t.trim();
}
window.audit = function (host) {
  const out = { text: [], edge: [], placeholder: [] };
  const all = host.querySelectorAll('*');
  for (const el of all) {
    if (!visible(el)) continue;
    const st = getComputedStyle(el);
    const bg = backdrop(el);
    const fs = parseFloat(st.fontSize) || 14;
    const bold = (parseInt(st.fontWeight, 10) || 400) >= 700;
    const need = fs >= 24 || (bold && fs >= 18.66) ? 3 : 4.5;
    const run = textRuns(el);
    if (run) {
      const fg = parse(st.color);
      fg[3] *= opacityChain(el);
      const r = ratio(over(fg, bg), bg);
      if (r + 1e-9 < need) out.text.push({ sel: name(el), text: run.slice(0, 24), fg: st.color, fs, need, ratio: +r.toFixed(2) });
    }
    if (el.tagName === 'INPUT' || el.tagName === 'TEXTAREA' || el.tagName === 'SELECT') {
      const ph = el.placeholder || (el.tagName === 'SELECT' && el.options.length ? el.options[0].text : '');
      if (ph && el.tagName !== 'SELECT') {
        const pc = parse(getComputedStyle(el, '::placeholder').color);
        pc[3] *= opacityChain(el);
        const r = ratio(over(pc, bg), bg);
        if (r + 1e-9 < 4.5) out.placeholder.push({ sel: name(el), fg: getComputedStyle(el, '::placeholder').color, ratio: +r.toFixed(2) });
      }
      // The control's own edge must be findable against what is behind it.
      const b = boundary(el, st);
      if (!b.ok) out.edge.push({ sel: name(el), side: 'boundary', fg: 'fill ' + b.fill + ':1 border ' + b.border + ':1', ratio: Math.max(b.fill, b.border) });
    }
    if (el.classList.contains('uir-btn') || el.classList.contains('uir-tab') || el.tagName === 'BUTTON') {
      const b = boundary(el, st);
      if (!b.ok) out.edge.push({ sel: name(el), side: 'boundary', fg: 'fill ' + b.fill + ':1 border ' + b.border + ':1', ratio: Math.max(b.fill, b.border) });
    }
  }
  // Data series are meaningful graphics too: 3:1 against the plot surface.
  const seen = new Set();
  for (const el of host.querySelectorAll('.uir-plot .uir-series')) {
    const st = getComputedStyle(el);
    const ink = st.stroke && st.stroke !== 'none' ? st.stroke : st.fill;
    if (!ink || ink === 'none') continue;
    if (seen.has(ink)) continue;
    seen.add(ink);
    const bgp = backdrop(el.closest('.uir-plot') || el);
    const fg = parse(ink);
    fg[3] *= opacityChain(el);
    const r = ratio(over(fg, bgp), bgp);
    if (r + 1e-9 < 3) out.edge.push({ sel: 'plot series', side: 'series', fg: ink, ratio: +r.toFixed(2) });
  }
  return out;
};
"""

def runtime_script():
    """UIRender 脚本 —— 样式也在里面（渲染器自己往 <head> 里插 <style>）。"""
    src = RUNTIME.read_text(encoding="utf-8")
    js = re.search(r'R"JS\((.*?)\)JS"', src, re.S)
    if not js:
        raise SystemExit("cannot find the UIRender script in src/UiRuntime.cpp")
    return js.group(1)


def palettes():
    """两套主题变量，直接从 UiKit 的样式表里抄，避免两份名单走散。"""
    css = KIT.read_text(encoding="utf-8")
    dark = css[css.index(":root{") : css.index('html[data-theme="light"]')]
    light = css[css.index('html[data-theme="light"]') : css.index("@media (prefers-color-scheme:light)")]
    pick = r"(--[a-z0-9-]+)\s*:\s*(#[0-9a-fA-F]{3,8})"
    out = {"dark": dict(re.findall(pick, dark)), "light": dict(re.findall(pick, light))}
    for name in ("--text", "--surface", "--bg"):
        if name not in out["dark"] or name not in out["light"]:
            raise SystemExit("src/UiKit.cpp no longer defines %s for both themes" % name)
    return out


def build_html(script, themes):
    vars_ = "\n".join(
        ".th-%s{%s}" % (name, ";".join("%s:%s" % kv for kv in pal.items()))
        for name, pal in themes.items()
    )
    return (
        "<!doctype html><meta charset=utf-8><style>"
        "html,body{margin:0;background:#fff}"
        ".host{padding:18px;background:var(--bg);color:var(--text);font:15px/1.6 system-ui}"
        + vars_ +
        "</style><div class=\"host th-dark\" id=\"dark\"></div>"
        "<div class=\"host th-light\" id=\"light\"></div>"
        "<script>" + script + "</script>"
        "</body>"
    )


async def run(args):
    script = runtime_script()
    themes = palettes()
    port = args.port or free_port()
    profile = pathlib.Path(tempfile.mkdtemp(prefix="dsh-uir-"))
    page = pathlib.Path(profile) / "uir.html"
    page.write_text(build_html(script, themes), encoding="utf-8")
    chrome = start_chrome(port, profile)
    problems = []
    try:
        wait_for_devtools(port)
        target = new_target(port)
        async with websockets.connect(target["webSocketDebuggerUrl"], max_size=1 << 24) as ws:
            dev = DevTools(ws)
            for m in ("Page.enable", "Runtime.enable"):
                await dev.call(m)

            async def js(expr):
                res = await dev.call("Runtime.evaluate", expression=expr, returnByValue=True)
                if res.get("exceptionDetails"):
                    raise RuntimeError(str(res["exceptionDetails"])[:300])
                return res.get("result", {}).get("value")

            await dev.call("Page.navigate", url=page.as_uri())
            await dev.drain(1.0)
            if not await js("!!(window.UIRender && window.UIRender.render)"):
                raise RuntimeError("the page did not get window.UIRender")
            await js("window.__doc = " + DOC_JS + "; 1")
            # The verbatim copy above went through a raw string, so every regex
            # literal in it carries a doubled escape; un-double them once here.
            measure = MEASURE_JS.replace("\\\\", "\\")
            await js("window.__audit = (function(){" + measure + "; return window.audit;})(); 1")

            for theme in ("dark", "light"):
                why = await js(
                    "window.UIRender.render(window.__doc, document.getElementById('%s')) || null" % theme
                )
                if why:
                    problems.append("%s: 渲染器拒收这份文档：%s" % (theme, why))
                    continue
                audit = await js("window.__audit(document.getElementById('%s'))" % theme) or {}
                for t in audit.get("text") or []:
                    problems.append(
                        "%s 正文 %.2f:1（需 %s）%s %s 在底色上 —— 「%s」"
                        % (theme, t["ratio"], t["need"], t["sel"], t["fg"], t["text"])
                    )
                for p in audit.get("placeholder") or []:
                    problems.append("%s 占位符 %.2f:1 %s %s" % (theme, p["ratio"], p["sel"], p["fg"]))
                for e in audit.get("edge") or []:
                    problems.append("%s 控件边缘 %.2f:1 %s %s=%s" % (theme, e["ratio"], e["sel"], e["side"], e["fg"]))
    finally:
        chrome.terminate()
        try:
            chrome.wait(timeout=10)
        except Exception:
            chrome.kill()

    if problems:
        print("FAIL uir contrast: %d 对低于 WCAG AA" % len(problems))
        for p in problems:
            print("  " + p)
        return 1
    print("PASS uir contrast: 每个文字段 >= 4.5:1（大字 3:1）、每个控件边缘 >= 3:1，深色 + 浅色")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--chrome", default=None, help="CHROME_PATH（默认用 pages_browser_check 里的搜索）")
    args = ap.parse_args()
    chrome = args.chrome or os.environ.get("CHROME_PATH") or PBC.CHROME
    if not chrome or not os.path.exists(chrome):
        print("SKIP uir contrast: 找不到 Chrome（用 --chrome 或 CHROME_PATH 指定）")
        return 2
    PBC.CHROME = chrome
    return asyncio.run(run(args))


if __name__ == "__main__":
    sys.exit(main())
