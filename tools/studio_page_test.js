// Drive the /studio page script against a fake DOM. The page is a raw string
// literal in src/StudioPage.cpp, so the script is taken from the source: what is
// tested is exactly what the board serves.
const fs = require('fs');
const vm = require('vm');

const src = fs.readFileSync('src/StudioPage.cpp', 'utf8');
const open = src.indexOf('R"PAGE(');
const close = src.indexOf(')PAGE"', open);
const page = src.slice(open + 'R"PAGE('.length, close);
const i = page.lastIndexOf('<script>');
const j = page.indexOf('</script>', i);
let code = page.slice(i + '<script>'.length, j);
code = code.replace(/\}\)\(\);\s*$/,
  'globalThis.__t={loadProjects:loadProjects,loadFiles:loadFiles,open:open,save:save,' +
  'snapshot:snapshot,publishVersion:publishVersion,publishLatest:publishLatest,' +
  'createFile:createFile,refreshPreview:refreshPreview,renderVersions:renderVersions,' +
  'get current(){return current;},get openFile(){return openFile;}};\n})();');

const nodes = {};
function mk(tag) {
  const n = {
    tag, children: [], _text: '', className: '', hidden: false, disabled: false,
    value: '', attrs: {}, listeners: [], style: {}, classList: null,
    appendChild(c) { this.children.push(c); return c; },
    querySelectorAll(selector) {
      if (selector !== '.f span') throw new Error('unsupported selector ' + selector);
      return this.children.filter(c => c.classList.contains('f')).map(c => c.firstChild);
    },
    setAttribute(k, v) { this.attrs[k] = v; },
    removeAttribute(k) { delete this.attrs[k]; },
    addEventListener(k, f) { (this.listeners[k] = this.listeners[k] || []).push(f); },
    onclick: null,
    get firstChild() { return this.children.length ? this.children[0] : null; },
    get textContent() { return this._text; },
    set textContent(v) { this._text = String(v); this.children.length = 0; },
    get innerHTML() { return ''; },
    set innerHTML(v) { if (v === '') this.children.length = 0; },
  };
  n.classList = {
    contains(c) { return (' ' + n.className + ' ').indexOf(' ' + c + ' ') >= 0; },
    toggle(c, on) {
      const has = n.classList.contains(c);
      if (on === undefined ? !has : on) { if (!has) n.className = (n.className + ' ' + c).trim(); }
      else if (has) n.className = n.className.split(/\s+/).filter(x => x !== c).join(' ');
    },
  };
  return n;
}
['proj', 'files', 'text', 'msg', 'state', 'fileCount', 'openPath', 'bytes',
 'versions', 'pubState', 'pv', 'pvState', 'label', 'newPath', 'newProj', 'delProj',
 'reload', 'save', 'delFile', 'newFile', 'preview', 'snapshot', 'publish', 'dirty'].forEach(k => {
  nodes[k] = mk(k === 'proj' ? 'select' : (k === 'text' ? 'textarea' : 'div'));
});
nodes.label.value = '';
nodes.pv.src = '';

const PROJECT = {
  name: 'counter', title: '计数器', root: 'index.html', published: 'v1abc',
  files: ['index.html', 'about.html'],
  versions: [
    { id: 'v1abc', label: '初版', files: 1, bytes: 200, created: 1600000010 },
    { id: 'v2def', label: '第二版', files: 2, bytes: 400, created: 1600000100 },
  ],
  bytes: 400, updated: 1600000100,
};

let putBody = null;
const calls = [];
const ctx = {
  console, setTimeout, JSON, encodeURIComponent, Date, Promise,
  addEventListener() {},
  confirm: () => false,
  location: { origin: 'http://10.0.0.1' },
  document: {
    documentElement: { dataset: {} },
    getElementById: id => nodes[id] || null,
    createElement: t => mk(t),
  },
  fetch(url, opt) {
    const method = (opt && opt.method) || 'GET';
    calls.push(method + ' ' + url);
    if (method === 'PUT') { putBody = JSON.parse(opt.body); return Promise.resolve(rep({ ok: true, changed: true, bytes: 12 })); }
    if (url.indexOf('/api/workspace/files') === 0) {
      return Promise.resolve(rep({ ok: true, project: 'counter', files: [
        { path: 'index.html', bytes: 200, mtime: 1600000010, type: 'text/html; charset=utf-8' },
        { path: 'about.html', bytes: 40, mtime: 1600000011, type: 'text/html; charset=utf-8' },
      ] }));
    }
    if (url.indexOf('/api/workspace/file') === 0) {
      const p = /path=([^&]+)/.exec(url)[1];
      return Promise.resolve(rep({ ok: true, path: decodeURIComponent(p), type: 'text/html',
                                   bytes: 12, text: '<h1>' + decodeURIComponent(p) + '</h1>' }));
    }
    if (url.indexOf('/api/workspace/snapshot') === 0) return Promise.resolve(rep({ ok: true, id: 'v3ghi' }));
    if (url.indexOf('/api/workspace/publish') === 0) return Promise.resolve(rep({ ok: true }));
    if (method === 'DELETE') return Promise.resolve(rep({ ok: true }));
    if (url === '/api/workspace') return Promise.resolve(rep({ ok: true, persistent: true, projects: [PROJECT] }));
    return Promise.resolve(rep({ ok: true }));
  },
};
function rep(o) { return { ok: o.ok !== false, status: 200, text: () => Promise.resolve(JSON.stringify(o)) }; }
ctx.window = ctx;
vm.createContext(ctx);
vm.runInContext(code, ctx);

(async function () {
  const fails = [];
  let checks = 0;
  const check = (c, what) => { checks++; if (!c) fails.push(what); };
  const t = ctx.__t;

  await t.loadProjects();
  check(nodes.proj.children.length === 1, 'one project option');
  check(nodes.proj.value === 'counter', 'first project selected');
  check(nodes.files.children.length === 2, 'two files listed');
  check(nodes.files.children[0].children[0].textContent === 'index.html', 'file name');
  check(nodes.files.children[0].children[1].textContent === '200 B', 'file size');
  check(t.openFile === 'index.html', 'first file opened automatically');
  check(nodes.text.value === '<h1>index.html</h1>', 'editor holds the file body');
  check(nodes.openPath.textContent.indexOf('text/html') > 0, 'type shown');

  check(nodes.versions.children.length === 2, 'two versions');
  check(nodes.pubState.textContent.indexOf('v1abc') > 0, 'published id shown');
  // The list is rendered newest-first, so children[0] is v2def and v1abc is last.
  const newestRow = nodes.versions.children[0];
  check(newestRow.children[1].textContent === '发布这一版', 'newest is not live yet');
  check(nodes.versions.children[1].children[1].textContent === '线上', 'published tag on v1abc');
  check(nodes.versions.children[1].children[2].textContent === '重新发布', 'live version can be re-published');

  nodes.text.value = '<h1>edited</h1>';
  nodes.text.listeners.input[0]();
  check(nodes.dirty.textContent.includes('未保存'), 'typing marks the editor dirty');
  await nodes.files.children[1].onclick();
  check(t.openFile === 'index.html', 'cancelled confirmation keeps document and edits');
  await t.save();
  check(putBody && putBody.project === 'counter' && putBody.path === 'index.html', 'save sends project+path');
  check(putBody && putBody.text === '<h1>edited</h1>', 'save sends the editor text');
  check(nodes.msg.textContent.indexOf('已保存') >= 0, 'save message');
  check(!nodes.dirty.textContent, 'successful save clears the edit status');

  await t.open('about.html');
  check(t.openFile === 'about.html', 'open switched files');
  check(nodes.text.value === '<h1>about.html</h1>', 'editor switched bodies');

  await t.publishLatest();
  check(calls.some(c => c === 'POST /api/workspace/publish'), 'publish posts');
  check(nodes.msg.textContent.indexOf('/a/counter/') > 0, 'publish message carries the link');

  await t.snapshot();
  check(nodes.msg.textContent.indexOf('v3ghi') > 0, 'snapshot message carries the id');

  await t.refreshPreview();
  check(String(nodes.pv.src).indexOf('/a/counter/?draft=1') === 0, 'preview asks for the draft');
  check(nodes.pvState.textContent.indexOf('草稿') === 0, 'preview says draft');

  nodes.newPath.value = 'new.html';
  await t.createFile();
  check(putBody && putBody.path === 'new.html' && putBody.text === '' && putBody.mode === 'create',
    'new file is created empty without overwriting an existing file');
  const writes = calls.filter(c => c.startsWith('PUT')).length;
  nodes.newPath.value = 'index.html';
  await t.createFile();
  check(calls.filter(c => c.startsWith('PUT')).length === writes, 'new-file action never empties an existing listed file');

  if (fails.length) { console.log('STUDIO DOM FAIL'); fails.forEach(f => console.log('  FAIL ' + f)); process.exit(1); }
  console.log('STUDIO DOM OK ' + checks + ' checks');
})();
