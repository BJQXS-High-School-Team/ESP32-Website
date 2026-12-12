// Drive the /skills page script against a fake DOM. Written as a file (the write
// tool keeps UTF-8) because the CJK in the question is part of what is tested:
// a GBK round trip through the console turns it into "???".
//
// The page is a raw string literal in src/SkillsPage.cpp, so the script is
// extracted from the source rather than from a build artefact: what is tested is
// exactly what gets compiled.
const fs = require('fs');
const vm = require('vm');

const src = fs.readFileSync('src/SkillsPage.cpp', 'utf8');
const open = src.indexOf('R"PAGE(');
const close = src.indexOf(')PAGE"', open);
const page = src.slice(open + 'R"PAGE('.length, close);
const i = page.lastIndexOf('<script>');
const j = page.indexOf('</script>', i);
const js = page.slice(i + '<script>'.length, j);
const code = js.replace(/\}\)\(\);\s*$/, 'globalThis.__t={load:load,preview:preview};\n})();');

const nodes = {};
function mk(tag) {
  const n = {
    tag, children: [], textContent: '', className: '', hidden: false, disabled: false,
    value: '', attrs: {}, listeners: [],
    appendChild(c) { this.children.push(c); return c; },
    setAttribute(k, v) { this.attrs[k] = v; },
    addEventListener(k, f) { (this.listeners[k] = this.listeners[k] || []).push(f); },
    get innerHTML() { return ''; },
    set innerHTML(v) { if (v === '') this.children.length = 0; },
  };
  return n;
}
['list', 'msg', 'out', 'foot', 'q', 'preview', 'skid', 'sktext', 'skcount',
 'skSave', 'skReset'].forEach(k => { nodes[k] = mk('div'); });

function reply(o) {
  return { ok: o.ok !== false, status: o.status || 200, text: () => Promise.resolve(JSON.stringify(o)) };
}

const SKILLS = [
  { id: 'page-publish', name: '板上发布', summary: '用 page_write 发单页', bytes: 491, tools: 'page_write, page_list', enabled: true },
  { id: 'web-development', name: '网页制作', summary: '单页 HTML', bytes: 602, tools: '无', enabled: false },
];

let putBody = null;
const ctx = {
  console, setTimeout, JSON, encodeURIComponent,
  document: { getElementById: id => nodes[id] || null, createElement: t => mk(t) },
  fetch(url, opt) {
    if (opt && opt.method === 'PUT') { putBody = opt.body; return Promise.resolve(reply({ ok: true, id: 'page-publish', enabled: false })); }
    if (url.indexOf('?q=') >= 0) {
      return Promise.resolve(reply({ ok: true, matched: true, block: '可用技能（需要时用 skill_load）：\n- page-publish 板上发布：用 page_write 发单页' }));
    }
    return Promise.resolve(reply({ ok: true, persistent: true, skills: SKILLS }));
  },
};
ctx.window = ctx;
vm.createContext(ctx);
vm.runInContext(code, ctx);
const t = ctx.__t;

(async function () {
  const fails = [];
  const check = (cond, what) => { if (!cond) fails.push(what); };

  await t.load();
  const rows = nodes.list.children;
  check(rows.length === 2, 'two rows');
  check(rows[0].children[0].children[0].textContent === '板上发布', 'row0 name');
  check(rows[0].children[0].children[3].textContent === '491 B 正文 · 工具：page_write, page_list', 'row0 meta');
  check(rows[0].children[1].textContent === '已启用', 'row0 switch on');
  check(rows[1].children[1].textContent === '已停用', 'row1 switch off');
  check(rows[1].className.indexOf('off') > 0, 'row1 dimmed');
  check(nodes.foot.textContent.indexOf('LittleFS') >= 0, 'foot mentions the filesystem');

  await rows[0].children[1].listeners.click[0]();
  check(putBody === '{"id":"page-publish","enabled":false}', 'PUT payload: ' + putBody);
  check(nodes.msg.textContent === '板上发布 已停用', 'toggle message: ' + JSON.stringify(nodes.msg.textContent));
  check(nodes.msg.className === 'msg ok', 'toggle is a success message');

  nodes.q.value = '帮我用 html 做一个页面并发到板上';
  await t.preview();
  check(nodes.out.hidden === false, 'preview revealed');
  check(nodes.out.textContent.indexOf('skill_load') > 0, 'preview block: ' + JSON.stringify(nodes.out.textContent.slice(0, 30)));
  check(nodes.msg.textContent === '会注入上面这些条目', 'preview message');

  console.log('page', page.length, 'bytes, script', js.length, 'bytes');
  if (fails.length) { console.log('FAILED:', fails.join(' | ')); process.exitCode = 1; }
  else console.log('SKILLS DOM OK');
})();
