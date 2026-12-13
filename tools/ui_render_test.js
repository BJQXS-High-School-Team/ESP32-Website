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
// A recording 2D context: enough of the surface for the chart code to run, and
// every call kept so a test can say WHICH work happened (one stroke for one new
// point) rather than only that something was drawn.
let NO_CANVAS = false;
const CANVASES = [];
function makeCanvasCtx(canvas) {
  const ops = [];
  const st = { ops, canvas, fillStyle: '', strokeStyle: '', lineWidth: 1, lineJoin: '',
    lineCap: '', font: '', textAlign: '', textBaseline: '', globalCompositeOperation: 'source-over' };
  ['clearRect', 'fillRect', 'strokeRect', 'beginPath', 'moveTo', 'lineTo', 'stroke', 'fill', 'arc',
    'save', 'restore', 'clip', 'closePath', 'drawImage', 'fillText', 'translate', 'scale',
    'setTransform', 'rect'].forEach((k) => {
    st[k] = function () { ops.push([k].concat(Array.prototype.slice.call(arguments))); };
  });
  st.measureText = (t) => ({ width: String(t).length * 6 });
  st.count = (k) => ops.filter((o) => o[0] === k).length;
  return st;
}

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
  if (String(tag).toLowerCase() === 'canvas') {
    CANVASES.push(n);
    n.width = 0;
    n.height = 0;
    n.getContext = (kind) => {
      if (NO_CANVAS || kind !== '2d') return null;
      n.__ctx = n.__ctx || makeCanvasCtx(n);
      return n.__ctx;
    };
  }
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

// The page-level helper keeps panel state in localStorage; the fake one is a
// plain map so the test can prove a repaint/reopen comes back to the same values.
const store = {};
window.localStorage = {
  getItem: (k) => (Object.prototype.hasOwnProperty.call(store, k) ? store[k] : null),
  setItem: (k, v) => { store[k] = String(v); },
  removeItem: (k) => { delete store[k]; },
};

const ctx = { window, document, console, localStorage: window.localStorage };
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
  return Object.assign({ v: 1, root }, extra || {});
}
function render(d) { const h = host(); const why = UIRender.render(d, h); return { why, h }; }
function textOf(n) { return n.textContent; }

// ---- every whitelisted component renders --------------------------------
const cases = [
  ['card', { t: 'card', props: { title: '概览' }, children: [{ t: 'text', props: { text: '正文' } }] }],
  ['row', { t: 'row', children: [{ t: 'text', props: { text: 'a' } }, { t: 'text', props: { text: 'b' } }] }],
  ['column', { t: 'column', children: [{ t: 'text', props: { text: 'a' } }] }],
  ['col', { t: 'col', children: [{ t: 'text', props: { text: '别名' } }] }],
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
// The tool's argument is {"document":{...}}; a model that copies that wrapper into
// the ui fence must still get a panel, not "缺少 root".
{
  const wrapped = UIRender.fromText('{"document":{"v":1,"root":{"t":"text","props":{"text":"包了一层"}}}}',
    host());
  check(wrapped === null, 'a document wrapper is unwrapped, not refused');
}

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

// ---- restricted expressions (4.3) ---------------------------------------
// The grammar is `state.x[.y]` compared to a literal, joined by && / ||.
// Everything below that is not that shape must be refused, not evaluated:
// the runtime has no eval and no computed property access, so the worst a
// document can do is fail.
const ev = (src, state) => UIRender.evalExpr(src, state || {});

check(ev('state.tab == "mem"', { tab: 'mem' }).value === true, 'string equality holds');
check(ev('state.tab == "mem"', { tab: 'cpu' }).value === false, 'string inequality holds');
check(ev('state.n > 3', { n: 4 }).value === true, 'number comparison holds');
check(ev('state.n >= 4', { n: 4 }).value === true, '>= reads a number, not a string');
check(ev('state.n < 4', { n: '10' }).value === false, 'a numeric string is compared as a number');
check(ev('state.n > 4', { n: '10' }).value === true, 'and it compares in the right direction');
check(ev('state.on', { on: true }).value === true, 'a bare state name is its value');
check(ev('state.on', { off: true }).value === undefined, 'an absent state name is undefined');
check(!ev('state.a && state.b', { a: 1, b: 0 }).value, '&& is false when either side is');
check(ev('state.a && state.b', { a: 1, b: 2 }).value === 2, '&& yields the right side when both are');
check(ev('state.a || state.b', { a: 0, b: 2 }).value === 2, '|| yields the right side');
check(ev('state.user.role == "admin"', { user: { role: 'admin' } }).value === true,
  'one field deep is allowed');
check(ev('state.user.role == "admin"', {}).ok === true, 'a missing object is false, not an error');
check(ev("state.s == 'q'", { s: 'q' }).value === true, 'single quotes work too');
check(ev('state.n != 3', { n: 3 }).value === false, '!= is the negation of ==');
// Seven joins is the deepest chain the parser will take, and the board's
// validator enforces the same limit — otherwise it would bless a document this
// runtime has to refuse.
check(ev('state.a && state.a && state.a && state.a && state.a && state.a && state.a && state.a',
  { a: 1 }).value === 1, 'seven joins evaluate');

const refused = [
  ['alert(1)', 'no calls'],
  ['state.a.replace("x","y")', 'no methods'],
  ['state.__proto__.x', '__proto__'],
  ['state.constructor.x', 'constructor'],
  ['state.a.constructor', 'proto via field'],
  ['(function(){return 1})()', 'no function literals'],
  ['window.location', 'no globals'],
  ['document.cookie', 'no document'],
  ['state.a[0]', 'no indexing'],
  ['state.a == b', 'the right side must be a literal'],
  ['1+1', 'no arithmetic'],
  ['state.a + 1', 'no arithmetic on state'],
  ['state.a;alert(1)', 'no statement separator'],
  ['`x${state.a}`', 'no template literals'],
  ['state.a == "x" || alert(1)', 'a refusal is not rescued by ||'],
  ['state.a == "x" && 0 && 0 && 0 && 0 && 0 && 0 && 0 && 0', 'an eighth join'],
  ['state.a == "x" && 0 && 0 && 0 && 0 && 0 && 0 && 0 && 0 && 0 && 0 && 0', 'a very long chain'],
  ['State.a', 'identifier must be lowercase'],
  ['state.1a', 'field must start with a letter'],
  ['state.a = 1', 'no assignment'],
  ['state.a ==', 'nothing to compare with'],
  ['state.a == "unterminated', 'unterminated string'],
  ['state.a\t==\t"x"\u0000', 'NUL byte'],
];
for (const [src, why] of refused) {
  const r = ev(src, { a: 'x', b: 'x' });
  check(r.ok === false, 'refuses ' + why + ' (' + src + ')');
  check(typeof r.why === 'string' && r.why.length > 0, 'refusal carries a reason: ' + why);
}
check(!ev('state.a', Object.create({ a: 1 })).value,
  'inherited properties are not state');
check(ev('state.a', Object.create({ a: 1 })).value !== 1, 'and they never leak a value');
check(ev('x'.repeat(200), {}).ok === false, 'a long expression is refused, not truncated');

// ---- when: conditional rendering ----------------------------------------
const shown = UIRender.render(doc({ t: 'card', children: [
  { t: 'text', props: { text: 'A' }, when: 'state.tab == "a"' },
  { t: 'text', props: { text: 'B' }, when: 'state.tab == "b"' }] }), host(), { tab: 'a' });
check(shown === null, 'a document with when renders');
const shownHost = host();
UIRender.render(doc({ t: 'card', children: [
  { t: 'text', props: { text: 'A' }, when: 'state.tab == "a"' },
  { t: 'text', props: { text: 'B' }, when: 'state.tab == "b"' }] }), shownHost, { tab: 'a' });
check(textOf(shownHost).indexOf('A') >= 0, 'the matching branch is shown');
check(textOf(shownHost).indexOf('B') < 0, 'the other branch is gone');

const bothHost = host();
UIRender.render(doc({ t: 'column', children: [
  { t: 'text', props: { text: 'A' }, when: 'state.show' },
  { t: 'text', props: { text: 'B' } }] }), bothHost, { show: false });
check(textOf(bothHost).indexOf('A') < 0 && textOf(bothHost).indexOf('B') >= 0,
  'when false leaves the sibling alone');

const noStateHost = host();
check(UIRender.render(doc({ t: 'text', props: { text: 'A' }, when: 'state.show' }), noStateHost) === null,
  'no state object is not an error');
check(textOf(noStateHost).indexOf('A') >= 0,
  'with no state at all a when is inert, so nothing disappears unexplained');
const emptyStateHost = host();
UIRender.render(doc({ t: 'text', props: { text: 'A' }, when: 'state.show' }), emptyStateHost, {});
check(textOf(emptyStateHost).indexOf('A') < 0,
  'an explicit empty state means the condition is decided, and it is false');

const badWhen = render(doc({ t: 'card', children: [
  { t: 'text', props: { text: 'A' }, when: 'alert(1)' }] }));
check(badWhen.why && badWhen.why.indexOf('when') >= 0, 'a bad when is a document refusal');
check(badWhen.why.indexOf('when 表达式不合法') === 0, 'the refusal says what is wrong');

const accWhen = host();
UIRender.render(doc({ t: 'accordion', children: [
  { t: 'title', props: { text: '一' }, when: 'state.on' },
  { t: 'title', props: { text: '二' } }] }), accWhen, { on: false });
check(accWhen.querySelectorAll('details').length === 1, 'a hidden accordion child adds no fold');
check(accWhen.querySelectorAll('details')[0].getAttribute('open') !== 'false',
  'the first VISIBLE fold is the one that opens');

const tlWhen = host();
UIRender.render(doc({ t: 'timeline', children: [
  { t: 'text', props: { text: 'A', time: '08:00' }, when: 'state.on' },
  { t: 'text', props: { text: 'B', time: '09:00' } }] }), tlWhen, { on: false });
check(tlWhen.querySelectorAll('time').length === 1, 'a hidden timeline entry adds no time');
check(textOf(tlWhen).indexOf('09:00') >= 0, 'the visible entry keeps its time');

// ---- bindings and the mount controller (4.4) ----------------------------
// A prop written as {bind:'name'} is a reference into state: it is read on every
// paint and written back when the control moves. mount() is the handle that
// makes that observable — render() stays a one-shot.
const mountHost = host();
const ctl = UIRender.mount(doc({ t: 'column', children: [
  { t: 'slider', id: 'vol', props: { label: '\u97f3\u91cf', value: { bind: 'volume' }, min: 0, max: 10 } },
  { t: 'text', props: { text: '\u9ad8' }, when: 'state.volume == 10' },
  { t: 'text', props: { text: '\u4f4e' }, when: 'state.volume < 5' }] }), mountHost, { volume: 3 });
check(ctl.error === '', 'mount paints without an error');
check(mountHost.querySelectorAll('input')[0].value === 3, 'a bound value comes from state');
check(textOf(mountHost).indexOf('\u4f4e') >= 0, 'when follows state on the first paint');
check(textOf(mountHost).indexOf('\u9ad8') < 0, 'the false branch stayed out');

ctl.set('volume', 10);
check(textOf(mountHost).indexOf('\u9ad8') >= 0, 'setting state repaints the panel');
check(mountHost.querySelectorAll('input')[0].value === 10, 'the control shows the new value');

// A control writing back: the state is the truth, so the handler must call set().
let writes = 0;
mountHost.addEventListener('uir-change', () => { writes++; });
const slider = mountHost.querySelectorAll('input')[0];
slider.value = 7;
slider.dispatchEvent({ type: 'input' });
check(ctl.get('volume') === 7, 'moving a bound control writes state');
check(writes === 1, 'the change event still fires for a page that would rather listen');

// set() refuses to invent state names: only the documented shape gets in.
ctl.set('Bad Name', 1);
check(ctl.get('Bad Name') === undefined, 'set() refuses a name the grammar cannot address');

// Typing into a text field persists across a repaint caused by another control.
const formHost = host();
const formCtl = UIRender.mount(doc({ t: 'column', children: [
  { t: 'input', id: 'note', props: { label: '\u5907\u6ce8', value: { bind: 'note' } } },
  { t: 'text', props: { text: 'x' }, when: 'state.volume == 1' }] }), formHost, { note: '', volume: 0 });
formCtl.set('volume', 1);
check(formHost.querySelectorAll('input')[0].value === '', 'a repaint keeps the field it was given');

// A document whose `when` cannot be compiled is refused at mount, and the page
// keeps whatever it was already showing.
const badMountHost = host();
const badCtl = UIRender.mount(doc({ t: 'text', props: { text: 'A' }, when: 'state.a +' }), badMountHost, {});
check(badCtl.error.indexOf('when') >= 0, 'a broken when is reported by mount');
check(badMountHost.querySelectorAll('div').length === 0, 'a refused mount draws nothing');


// ---- charts and formulas (4.5) ------------------------------------------
function chartDoc(props) {
  return doc({ t: 'card', children: [
    { t: 'chart', id: 'cpu', props: Object.assign({ label: 'CPU', series: '1,2,3' }, props || {}) }
  ] });
}
function canvasIn(n) {
  const hit = n.querySelectorAll('canvas');
  return hit.length ? hit[0] : null;
}
function opsAll(name) {
  let n = 0;
  for (const cv of CANVASES) if (cv.__ctx && cv.__ctx.count) n += cv.__ctx.count(name);
  return n;
}
function pathsAll() { return opsAll('moveTo') + opsAll('lineTo'); }

{
  CANVASES.length = 0;
  const r = render(chartDoc({}));
  check(!r.why, 'a chart renders: ' + r.why);
  check(!!canvasIn(r.h), 'a chart is a canvas, not a text block');
  check(opsAll('stroke') > 0, 'the curve is stroked');
  check(pathsAll() >= 3, 'three points move the pen: ' + pathsAll());
  check(opsAll('fillText') === 2, 'min and max are labelled');
  check(opsAll('drawImage') >= 1, 'the drawn bitmap reaches the visible canvas');
  check(textOf(r.h).indexOf('CPU') >= 0, 'the caption is shown');
}

{
  // A replace is a full paint; an append is not. The difference is the whole
  // point of 4.5, so it is counted in operations, not in milliseconds.
  CANVASES.length = 0;
  const h = host();
  const ctl = UIRender.mount(chartDoc({ window: 50 }), h, {});
  const ch = ctl.chart('cpu');
  check(!!ch, 'ctl.chart finds the chart by id');
  const before = ch.size();
  check(before.points === 3, 'the series arrives with the document');
  check(before.lo === 1 && before.hi === 3, 'the range follows the data');

  const draws0 = ch.size().draws;
  const blits0 = opsAll('drawImage');
  const clips0 = opsAll('clip');
  ch.push(2.5);
  check(ch.data().length === 4, 'push appends a point');
  check(ch.size().draws === draws0, 'an in-range push does not repaint the plot');
  check(opsAll('clip') === clips0, 'a partially filled chart leaves older points in place');
  check(opsAll('drawImage') === blits0 + 1, 'an append before the window fills only blits the visible chart');
  check(pathsAll() > 0, 'the shifted bitmap still has a path');
  check(ch.size().points === 4, 'the handle reports the new size');
}

{
  const ctl = UIRender.mount(chartDoc({ series: { bind: 'points' }, window: 5, label: { bind: 'label' } }),
    host(), { points: '1,2,3', label: 'first' });
  const ch = ctl.chart('cpu');
  ctl.set('points', '3,2,1');
  check(ch.data().join(',') === '3,2,1', 'different order repaints even when the series sum matches');
  ch.push(2);
  ctl.set('label', 'second');
  check(ch.data().join(',') === '3,2,1,2', 'repainting a label preserves live samples');
  ch.set('9,7,5');
  check(ch.data().join(',') === '9,7,5', 'set parses numeric strings instead of splitting characters');
  ch.set([7, NaN, 2]);
  check(ch.data().join(',') === '7', 'non-finite samples stop a programmatic series');
}

{
  const ctl = UIRender.mount(chartDoc({ window: 3, min: 0, max: 10 }), host(), {});
  const ch = ctl.chart('cpu');
  const clips = opsAll('clip'), draws = ch.size().draws;
  ch.push(4);
  check(ch.data().join(',') === '2,3,4', 'a full chart rolls forward by one point');
  check(opsAll('clip') === clips + 1 && ch.size().draws === draws,
    'a full chart shifts the plot within its clipping region');
}

{
  // A rolling window: the bitmap shift is what keeps this O(1) in points.
  CANVASES.length = 0;
  const ctl = UIRender.mount(chartDoc({ window: 5 }), host(), {});
  const ch = ctl.chart('cpu');
  for (let i = 0; i < 10; i++) ch.push(10 + i);
  const d = ch.data();
  check(d.length === 5, 'the window keeps five points');
  check(d[4] === 19, 'the window holds the newest point');
  check(d[0] === 15, 'the window dropped the oldest');
}

{
  // A point outside a fixed range changes every y, so it must repaint.
  const ctl = UIRender.mount(chartDoc({ min: 0, max: 10 }), host(), {});
  const ch = ctl.chart('cpu');
  const draws0 = ch.size().draws;
  ch.push(5);
  check(ch.size().draws === draws0, 'a point inside the range does not repaint');
  ch.push(99);
  check(ch.size().hi === 10, 'a fixed max is respected');
  check(ch.size().draws === draws0 + 1, 'a point past the range repaints the plot');
}

{
  // Types differ by the marks they leave, which is how a reader tells them apart.
  CANVASES.length = 0;
  render(chartDoc({ type: 'bar', series: '1,2,3' }));
  check(opsAll('fillRect') >= 3, 'bars are filled rectangles');
  CANVASES.length = 0;
  render(chartDoc({ type: 'scatter', series: '1,2,3' }));
  check(opsAll('arc') >= 3, 'a scatter is dots');
  CANVASES.length = 0;
  render(chartDoc({ type: 'area', series: '1,2,3' }));
  check(opsAll('fill') >= 1, 'an area is filled under the line');
}

{
  // No canvas at all (a text browser, or an old client): say how many points
  // there are instead of leaving an empty box.
  NO_CANVAS = true;
  const r = render(chartDoc({}));
  NO_CANVAS = false;
  check(!r.why, 'a chart without canvas still renders');
  check(textOf(r.h).indexOf('3') >= 0 && textOf(r.h).indexOf('点') >= 0,
    'the text fallback counts the points: ' + textOf(r.h));
}

{
  const math = (p) => textOf(render(doc({ t: 'math', props: p })).h);
  check(math({ expr: 'E=mc^2' }) === 'E=mc2', 'a power keeps base and exponent: ' + math({ expr: 'E=mc^2' }));
  check(math({ expr: '\\alpha' }) === 'α', 'a greek command becomes a letter');
  check(math({ expr: '\\times' }) === '×', 'an operator command becomes a sign');
  check(math({ expr: '\\foo{x}' }) === '\\foox', 'an unknown command is shown, not dropped');
  check(math({ text: 'a+b' }) === 'a+b', 'math falls back to text');
  check(math({ value: 'x' }) === 'x', 'math falls back to value');
  check(math({}) === '(空公式)', 'empty math says so: ' + math({}));

  const fracHost = render(doc({ t: 'math', props: { expr: '\\frac{a}{b}' } })).h;
  const findClass = (n, cls) => {
    if (n.className === cls) return n;
    for (const c of n.childNodes) {
      if (c.nodeType === 1) { const hit = findClass(c, cls); if (hit) return hit; }
    }
    return null;
  };
  const fracEl = findClass(fracHost, 'uir-frac');
  check(!!fracEl, 'a fraction becomes a box');
  check(fracEl && fracEl.childNodes.length === 2, 'the fraction has a numerator and a denominator');
  check(fracEl && fracEl.textContent === 'ab', 'both parts survive');

  const supHost = render(doc({ t: 'math', props: { expr: 'x^2' } })).h;
  check(textOf(supHost) === 'x2', 'a power reads base then exponent: ' + textOf(supHost));
  const findTag = (n, tag) => {
    if (n.tagName === tag) return true;
    for (const c of n.childNodes) if (c.nodeType === 1 && findTag(c, tag)) return true;
    return false;
  };
  check(findTag(supHost, 'SUP'), 'a power uses <sup>');

  const rootHost = render(doc({ t: 'math', props: { expr: '\\sqrt{x}' } })).h;
  check(textOf(rootHost).indexOf('√') === 0, 'a root starts with the radical sign');

  // A formula is never HTML: the same hostile string a text node refuses.
  const hostile = render(doc({ t: 'math', props: { expr: '<img src=x onerror=alert(1)>' } })).h;
  check(hostile.querySelectorAll('IMG').length === 0, 'a formula cannot create elements from text');
  check(textOf(hostile).indexOf('<img') === 0, 'the hostile formula is shown verbatim');
}

// ---- UIPage: the one page-level mount both chat pages use -----------------
// 4.4's ❌ was "two chat pages each implement mountUi". These assertions hold the
// shared one to what the pages need: a saved value reaches the panel's state, an
// interaction writes it back, a button press becomes a message, and a submit
// carries the whole state snapshot.
const UIPage = ctx.window.UIPage;
check(!!UIPage && typeof UIPage.mount === 'function', 'UIPage.mount is exported');
check(typeof UIPage.hash === 'function', 'UIPage.hash is exported');

{
  // A bind is a prop VALUE (`value: {"bind":"level"}`), not a `bind` key:
  // props.bind would be a plain string and no control would adopt it.
  const slider = { v: 1, root: { t: 'slider', props: { value: { bind: 'level' }, min: 0, max: 10 } } };
  const body = JSON.stringify(slider);
  const key = 'uir:s1:' + UIPage.hash(body);
  check(UIPage.hash(body) === UIPage.hash(body), 'the document hash is stable');
  check(key.indexOf('uir:s1:') === 0, 'state key is uir:<session>:<hash>');

  // A saved value has to reach the panel's own state: ask the panel to submit and
  // read the snapshot it sends.
  store[key] = JSON.stringify({ level: 7 });
  const sent = [];
  const h = host();
  check(UIPage.mount(h, body, { session: 's1', send: (t) => sent.push(t) }) === null,
        'a valid document mounts through UIPage (null = no complaint)');
  h.dispatchEvent({ type: 'uir-submit', detail: {} });
  check(sent.length === 1, 'a submit sends one message');
  check(/"level":7/.test(sent[0] || ''), 'the saved value comes back as the panel state');

  // A different session must start from the document's own defaults.
  const sent2 = [];
  const h2 = host();
  UIPage.mount(h2, body, { session: 's2', send: (t) => sent2.push(t) });
  h2.dispatchEvent({ type: 'uir-submit', detail: {} });
  check(!/"level":7/.test(sent2[0] || ''), 'another session does not see the first session value');

  // Interacting writes the state back under the same key.
  delete store[key];
  const h3 = host();
  UIPage.mount(h3, body, { session: 's1', send: () => {} });
  const input = h3.querySelectorAll('INPUT')[0];
  input.value = 5;
  input.dispatchEvent({ type: 'input' });
  input.dispatchEvent({ type: 'change' });
  check(/\"level\":5/.test(store[key] || ''), 'an interaction is written back to localStorage');

  // A button becomes the next message; an action with no name sends nothing.
  const sent3 = [];
  const h4 = host();
  UIPage.mount(h4, body, { session: 's3', send: (t) => sent3.push(t) });
  h4.dispatchEvent({ type: 'uir-action', detail: { action: '刷新一下' } });
  check(sent3.length === 1 && sent3[0] === '刷新一下', 'a button becomes the next message');
  h4.dispatchEvent({ type: 'uir-action', detail: {} });
  check(sent3.length === 1, 'an action with no name sends nothing');

  // A bad document is refused with a sentence, and no panel is built.
  const h5 = host();
  const bad = UIPage.mount(h5, '{oops', { session: 's4', send: () => {} });
  check(/JSON/.test(bad || ''), 'bad JSON is explained, not thrown');
  check(h5.childNodes.length === 0, 'a refused document leaves the box empty');

  // No send callback must not throw: a panel on a page without a chat still renders.
  const h6 = host();
  check(UIPage.mount(h6, body, {}) === null, 'mount works without a send callback');
  h6.dispatchEvent({ type: 'uir-action', detail: { action: 'x' } });
  check(true, 'an action without a send callback is a no-op, not a crash');
}

console.log((failures === 0 ? 'UI RENDER DOM OK ' : 'UI RENDER DOM FAILED ') + checks + ' checks');
process.exit(failures === 0 ? 0 : 1);
