// Drives the real /ui.js text (extracted from src/UiRuntime.cpp, so the test
// runs what the board serves) inside a fake DOM. The point is not to check the
// CSS: it is that every component in the whitelist produces a node, that the
// caps fire, and that model text can never become markup.
const fs = require('fs');
const vm = require('vm');

const src = fs.readFileSync('src/UiRuntime.cpp', 'utf8');
const start = src.indexOf('R"JS(');
const end = src.indexOf(')JS";');
if (start < 0 || end < 0) throw new Error('kScript literal not found');
const js = src.slice(start + 5, end);

// ---- fake DOM -----------------------------------------------------------
let nextId = 1;
function makeNode(tag) {
  const n = {
    nodeType: 1,
    tagName: String(tag).toUpperCase(),
    childNodes: [],
    parentNode: null,
    style: { cssText: '' },
    _text: '',
    _attrs: {},
    _listeners: {},
    className: '',
    hidden: false,
    appendChild(c) {
      if (c && c.__frag) { c.childNodes.forEach((k) => n.appendChild(k)); c.childNodes.length = 0; return c; }
      n.childNodes.push(c);
      c.parentNode = n;
      return c;
    },
    removeChild(c) {
      const i = n.childNodes.indexOf(c);
      if (i >= 0) n.childNodes.splice(i, 1);
      return c;
    },
    insertBefore(c) { return n.appendChild(c); },
    setAttribute(k, v) { n._attrs[k] = String(v); },
    getAttribute(k) { return k in n._attrs ? n._attrs[k] : null; },
    addEventListener(name, fn) { (n._listeners[name] = n._listeners[name] || []).push(fn); },
    dispatchEvent(ev) {
      (n._listeners[ev.type] || []).forEach((fn) => fn(ev));
      return true;
    },
    querySelectorAll(sel) {
      const want = sel.toUpperCase();
      const out = [];
      (function walk(x) {
        x.childNodes.forEach((c) => {
          if (c.nodeType === 1 && c.tagName === want) out.push(c);
          if (c.nodeType === 1) walk(c);
        });
      })(n);
      return out;
    },
    get textContent() {
      if (!n.childNodes.length) return n._text;
      return n._text + n.childNodes.map((c) => c.textContent || '').join('');
    },
    set textContent(v) {
      n._text = v == null ? '' : String(v);
      n.childNodes.length = 0;
    },
  };
  return n;
}

const byId = {};
const document = {
  head: makeNode('head'),
  documentElement: makeNode('html'),
  createElement: (t) => makeNode(t),
  createTextNode: (t) => { const n = makeNode('#text'); n.nodeType = 3; n._text = String(t); return n; },
  createDocumentFragment: () => { const n = makeNode('#frag'); n.__frag = true; return n; },
  getElementById: (id) => byId[id] || null,
  createEvent: () => ({ initCustomEvent(t2, b, c, d) { this.type = t2; this.detail = d; } }),
  addEventListener() {},
};
const window = { document, CustomEvent: function (t, o) { this.type = t; this.detail = o && o.detail; } };

// The runtime asks for <style id="uir-css"> once; keep it findable.
const origCreate = document.createElement;
document.createElement = (t) => {
  const n = origCreate(t);
  const realSet = n.setAttribute;
  n.setAttribute = (k, v) => { realSet.call(n, k, v); if (k === 'id') byId[v] = n; };
  if (t === 'style') { n.id = 'uir-css'; byId['uir-css'] = n; }
  return n;
};

const ctx = { window, document, console };
ctx.globalThis = ctx;
vm.createContext(ctx);
vm.runInContext(js, ctx);
const UIRender = ctx.window.UIRender;
if (!UIRender) throw new Error('UIRender missing');

let failures = 0;
let checks = 0;
function check(cond, what) {
  checks++;
  if (!cond) { failures++; console.log('  FAIL ' + what); }
}
function host() { return makeNode('div'); }
function doc(root, extra) {
  return Object.assign({ v: 1, title: 't', root }, extra || {});
}
function render(d) { const h = host(); const why = UIRender.render(d, h); return { why, h }; }
function textOf(n) { return n.textContent; }

// ---- every whitelisted component renders --------------------------------
const cases = [
  ['card', { t: 'card', props: { title: '概览' }, children: [{ t: 'text', props: { text: '正文' } }] }],
  ['row', { t: 'row', children: [{ t: 'text', props: { text: 'a' } }, { t: 'text', props: { text: 'b' } }] }],
  ['column', { t: 'column', children: [{ t: 'text', props: { text: 'a' } }] }],
  ['grid', { t: 'grid', props: { cols: 3 }, children: [{ t: 'text', props: { text: 'a' } }] }],
  ['tabs', { t: 'tabs', props: { tabs: ['一', '二'] }, children: [
    { t: 'text', props: { text: 'pane1' } }, { t: 'text', props: { text: 'pane2' } }] }],
  ['accordion', { t: 'accordion', children: [
    { t: 'title', props: { text: '第一节' } }, { t: 'text', props: { text: '内容' } }] }],
  ['timeline', { t: 'timeline', children: [
    { t: 'text', props: { text: '上线', time: '09:00' } }] }],
  ['form', { t: 'form', props: { submit: '保存' }, children: [{ t: 'input', props: { label: '名字' } }] }],
  ['title', { t: 'title', props: { text: '标题' } }],
  ['text', { t: 'text', props: { text: '一段话' } }],
  ['markdown', { t: 'markdown', props: { text: '**粗** 和 `码`' } }],
  ['codeblock', { t: 'codeblock', props: { code: 'x=1', lang: 'c' } }],
  ['table', { t: 'table', props: { columns: ['A', 'B'], rows: [['1', '2'], ['3', '4']] } }],
  ['metric', { t: 'metric', props: { label: '堆', value: '93', unit: 'KB' } }],
  ['progress', { t: 'progress', props: { label: '用了', value: 30, max: 100 } }],
  ['badge', { t: 'badge', props: { text: '正常', tone: 'ok' } }],
  ['button', { t: 'button', props: { text: '点我' } }],
  ['slider', { t: 'slider', props: { label: '音量', min: 0, max: 10, value: 4 } }],
  ['input', { t: 'input', props: { label: '名字', value: 'a' } }],
  ['textarea', { t: 'textarea', props: { label: '备注', value: 'b' } }],
  ['select', { t: 'select', props: { label: '选', options: ['x', 'y'] } }],
  ['checkbox', { t: 'checkbox', props: { label: '同意', value: true } }],
  ['radiogroup', { t: 'radiogroup', props: { label: '组', options: ['p', 'q'] } }],
  ['segmented', { t: 'segmented', props: { options: ['日', '周'] } }],
  ['datepicker', { t: 'datepicker', props: { label: '日期', value: '2026-01-02' } }],
];
cases.forEach(([name, root]) => {
  const r = render(doc(root));
  check(!r.why, name + ' renders (got: ' + r.why + ')');
  check(r.h.childNodes.length === 1, name + ' produced one panel');
  check(r.h.childNodes.length && r.h.childNodes[0].className === 'uir', name + ' panel carries .uir');
});

// ---- content actually lands -------------------------------------------
check(textOf(render(doc({ t: 'text', props: { text: '中文内容' } })).h).indexOf('中文内容') >= 0,
  'text content is present');
const mdH = render(doc({ t: 'markdown', props: { text: '**粗** 与 `码`' } })).h;
check(textOf(mdH).indexOf('粗') >= 0, 'markdown bold text present');
check(mdH.childNodes[0].childNodes.length === 1, 'markdown produced a container');
const tbl = render(doc({ t: 'table', props: { columns: ['A'], rows: [['值']] } })).h;
check(textOf(tbl).indexOf('值') >= 0, 'table cell present');
const met = render(doc({ t: 'metric', props: { label: '堆', value: '93', unit: 'KB' } })).h;
check(textOf(met).indexOf('KB') >= 0 && textOf(met).indexOf('93') >= 0, 'metric value and unit');
const prog = render(doc({ t: 'progress', props: { value: 25, max: 100 } })).h;
check(textOf(prog).indexOf('25%') >= 0, 'progress percentage');
const codeH = render(doc({ t: 'codeblock', props: { code: 'int x;', lang: 'c' } })).h;
check(textOf(codeH).indexOf('int x;') >= 0, 'codeblock keeps the code');

// ---- caps --------------------------------------------------------------
let wide = { t: 'column', children: [] };
for (let i = 0; i < 140; i++) wide.children.push({ t: 'text', props: { text: 'x' } });
check(/节点超过/.test(render(doc(wide)).why || ''), 'node cap fires');
let deep = { t: 'text', props: { text: 'x' } };
for (let i = 0; i < 8; i++) deep = { t: 'column', children: [deep] };
check(/层级超过/.test(render(doc(deep)).why || ''), 'depth cap fires');
check(/schema/.test(render({ root: { t: 'text', props: { text: 'x' } } }).why || ''),
  'a document without v:1 is refused');
check(/root/.test(render(doc(null)).why || ''), 'a missing root is refused');
check(/JSON/.test(UIRender.fromText('{oops', host()) || ''), 'bad JSON is reported');

// ---- degradation and safety -------------------------------------------
const unk = render(doc({ t: 'carousel', props: { x: 'a' } })).h;
check(textOf(unk).indexOf('未支持的组件') >= 0, 'unknown component is named');
check(textOf(unk).indexOf('carousel') >= 0, 'unknown component keeps its name');
const evil = render(doc({ t: 'text', props: { text: '<img src=x onerror=alert(1)>' } })).h;
check(evil.childNodes[0].childNodes[0].childNodes.length === 0, 'model text creates no elements');
check(textOf(evil).indexOf('<img') >= 0, 'model text is shown verbatim');

// ---- interactivity is local and signals upward -------------------------
const segHost = host();
UIRender.render(doc({ t: 'segmented', props: { options: ['日', '周'] } }), segHost);
let seen = null;
segHost.addEventListener('uir-change', (e) => { seen = e.detail; });
const segButtons = segHost.querySelectorAll('button');
check(segButtons.length === 2, 'segmented rendered its options');
segButtons[1].dispatchEvent({ type: 'click' });
check(seen && seen.value === '周', 'segmented reports the chosen value');

const tabHost = host();
UIRender.render(doc({ t: 'tabs', props: { tabs: ['一', '二'] }, children: [
  { t: 'text', props: { text: 'p1' } }, { t: 'text', props: { text: 'p2' } }] }), tabHost);
const tabButtons = tabHost.querySelectorAll('button');
check(tabButtons.length === 2, 'tabs rendered two buttons');
check(tabButtons[0].getAttribute('aria-selected') === 'true', 'first tab starts selected');

// accordion: the title child becomes the summary, and it is not printed twice
const accHost = host();
UIRender.render(doc({ t: 'accordion', children: [
  { t: 'title', props: { text: '第一节' } },
  { t: 'column', children: [{ t: 'text', props: { text: '内容' } }] }] }), accHost);
const summaries = accHost.querySelectorAll('summary');
check(summaries.length === 2, 'accordion made one details per child');
check(summaries[0].textContent === '第一节', 'accordion summary is the title text');
check(accHost.querySelectorAll('details')[0].getAttribute('open') !== 'false', 'first panel starts open');
check(textOf(accHost).indexOf('内容') >= 0, 'accordion keeps the other panel body');

// timeline: a child carrying props.time gets a <time> in front of it
const tlHost = host();
UIRender.render(doc({ t: 'timeline', children: [
  { t: 'text', props: { text: '上线', time: '09:00' } }] }), tlHost);
check(tlHost.querySelectorAll('time').length === 1, 'timeline emitted a <time>');
check(textOf(tlHost).indexOf('09:00') >= 0, 'timeline keeps the timestamp');

// a title-only accordion must not leave an empty body behind
const onlyTitles = host();
UIRender.render(doc({ t: 'accordion', children: [
  { t: 'title', props: { text: '只有标题' } }] }), onlyTitles);
check(onlyTitles.querySelectorAll('details')[0].childNodes.length === 1,
  'a title child does not repeat inside the body');

console.log((failures === 0 ? 'UI RENDER DOM OK ' : 'UI RENDER DOM FAILED ') + checks + ' checks');
process.exit(failures === 0 ? 0 : 1);
