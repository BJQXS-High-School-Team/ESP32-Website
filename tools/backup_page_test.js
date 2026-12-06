// Drive the /backup page script against a fake DOM. The page is a raw string
// literal in src/BackupPage.cpp, so the script is taken from the source: what is
// tested is exactly what the board serves.
const fs = require('fs');
const vm = require('vm');

const src = fs.readFileSync('src/BackupPage.cpp', 'utf8');
const open = src.indexOf('R"PAGE(');
const close = src.indexOf(')PAGE"', open);
const page = src.slice(open + 'R"PAGE('.length, close);
const i = page.lastIndexOf('<script>');
const j = page.lastIndexOf('</script>');
let code = page.slice(i + '<script>'.length, j);
code = code.replace(/\}\)\(\);\s*$/,
  'globalThis.__t={load:load,upload:upload,preview:preview,apply:apply,' +
  'get pending(){return pending;},set pending(v){pending=v;}};\n})();');

let failures = 0, checks = 0;
function check(cond, what) {
  checks++;
  if (!cond) { failures++; console.log('    FAIL ' + what); }
}

function mk(tag) {
  const n = {
    tag, children: [], _text: '', className: '', hidden: false, disabled: false,
    value: '', attrs: {}, listeners: [], style: {}, files: null, href: '', download: '',
    appendChild(c) { this.children.push(c); return c; },
    removeChild(c) { const k = this.children.indexOf(c); if (k >= 0) this.children.splice(k, 1); return c; },
    setAttribute(k, v) { this.attrs[k] = v; },
    addEventListener(k, f) { (this.listeners[k] = this.listeners[k] || []).push(f); },
    click() { (this.listeners.click || []).forEach(f => f()); },
    get firstChild() {
      if (!this.children.length) { const c = mk('i'); c._text = ''; this.children.push(c); }
      return this.children[0];
    },
    get textContent() { return this._text; },
    set textContent(v) { this._text = String(v); this.children.length = 0; },
    get innerHTML() { return ''; },
    set innerHTML(v) { if (v === '') this.children.length = 0; },
  };
  return n;
}

const ids = ['status', 'expInfo', 'msg1', 'msg2', 'file', 'upload', 'preview',
             'apply', 'export', 'bar', 'plan', 'push', 'msg3', 'pushInfo'];
const nodes = {};
ids.forEach(k => { nodes[k] = mk(k === 'file' ? 'input' : 'div'); });

const STATUS = {
  ok: true, ready: true, uploadBytes: 0, bundleMax: 98304,
  covers: ['page.', 'sess.', 'wsp'], skips: ['syncstate'],
};
const EXPORT_TEXT = 'iflytek-backup/1\ncreated 1796556910\nboard esp32-s3\nentries 2\nbytes 40\n' +
  'B|page.a|10|0000000000000001\nalpha\n\nB|page.b|10|0000000000000002\nbravo\n\n';

let exportHeaders = { 'X-Backup-Entries': '2', 'X-Backup-Left-Out': '0' };
const uploaded = [];
const applied = [];
const pushed = [];
let pushFails = false;
let applyBody = null;
let confirmAnswer = true;
let blobText = null, downloaded = null;

const ctx = {
  console, setTimeout, JSON, Date, Promise, String, Math, parseInt,
  location: { origin: 'http://10.0.0.1' },
  confirm() { return confirmAnswer; },
  URL: { createObjectURL(b) { blobText = b.parts.join(''); return 'blob:1'; }, revokeObjectURL() {} },
  Blob: function (parts) { this.parts = parts; },
  FileReader: function () {
    const self = this;
    this.onload = null;
    this.readAsText = function (file) {
      setTimeout(function () { self.result = file.text; if (self.onload) self.onload(); }, 0);
    };
  },
  document: {
    getElementById: id => nodes[id] || null,
    createElement: t => mk(t),
    createTextNode(s) { const n = mk('#text'); n._text = String(s); return n; },
    body: mk('body'),
  },
  fetch(url, opt) {
    const method = (opt && opt.method) || 'GET';
    if (url === '/api/backup') return Promise.resolve(rep(STATUS));
    if (url === '/api/backup/export') {
      return Promise.resolve({
        ok: true, status: 200,
        headers: { get: k => exportHeaders[k] || null },
        text: () => Promise.resolve(EXPORT_TEXT),
      });
    }
    if (url.indexOf('/api/backup/upload') === 0) {
      const ofs = Number(/ofs=(\d+)/.exec(url)[1]);
      uploaded.push({ ofs, len: String(opt.body).length });
      return Promise.resolve(rep({ ok: true, filled: ofs + String(opt.body).length }));
    }
    if (url.indexOf('/api/backup/apply') === 0) {
      applyBody = opt && opt.body ? JSON.parse(opt.body) : {};
      const dry = url.indexOf('dry=1') > 0;
      const n = applied.length + 1;
      applied.push(dry ? 'dry' : 'real');
      return Promise.resolve(rep({ ok: true, dry, added: 1, overwritten: n, skipped: 39, refused: 0 }));
    }
    if (url === '/api/cloud/backup') {
      pushed.push(method);
      if (pushFails) {
        return Promise.resolve({
          ok: false, status: 502,
          text: () => Promise.resolve(JSON.stringify({ ok: false, message: '没配设备令牌（include/Secrets.h 里的 SECRET_CLOUD_DEVICE_TOKEN）' })),
        });
      }
      return Promise.resolve(rep({ ok: true, bytes: 9694, backupId: 12 }));
    }
    return Promise.resolve(rep({ ok: true }));
  },
};
function rep(o) { return { ok: o.ok !== false, status: 200, text: () => Promise.resolve(JSON.stringify(o)) }; }

ctx.window = ctx;   // the page calls window.confirm; a browser has it, the sandbox has to be told
vm.createContext(ctx);
try {
  vm.runInContext(code, ctx, { filename: 'BackupPage.js' });
} catch (e) {
  console.log('    FAIL script threw: ' + e.message);
  process.exit(1);
}
const T = ctx.__t;

function tallies(n) {
  // walk the fake tree and return every text node's text
  const out = [];
  (function walk(x) {
    if (!x) return;
    if (x._text) out.push(x._text);
    (x.children || []).forEach(walk);
  })(n);
  return out;
}

(async function () {
  // ---- status card
  await T.load();
  const statusText = tallies(nodes.status).join(' | ');
  check(statusText.indexOf('可用') >= 0, 'status says the storage works');
  check(statusText.indexOf('96.0 KB') >= 0, 'status shows the bundle budget');
  check(statusText.indexOf('syncstate') >= 0, 'status names what is never backed up');
  check(statusText.indexOf('page.') >= 0, 'status lists what is covered');

  // ---- export downloads a file
  await new Promise(r => { nodes.export.listeners.click[0](); setTimeout(r, 10); });
  check(blobText !== null && blobText.indexOf('iflytek-backup/1') === 0, 'export puts the bundle in a blob');
  check(nodes.expInfo._text.indexOf('2 项') >= 0, 'export reports how many entries went in');
  check(nodes.expInfo._text.indexOf('全都进去了') >= 0, 'export reports nothing was left out');
  check(nodes.msg1.className.indexOf('ok') > 0, 'export says it started');

  // a bundle with a left-out entry says so instead of pretending
  exportHeaders = { 'X-Backup-Entries': '2', 'X-Backup-Left-Out': '3' };
  await new Promise(r => { nodes.export.listeners.click[0](); setTimeout(r, 10); });
  check(nodes.expInfo._text.indexOf('还有 3 项没进去') >= 0, 'left-out entries are named');

  // ---- picking a file enables upload only
  nodes.file.files = [{ text: EXPORT_TEXT }];
  nodes.file.listeners.change[0]();
  await new Promise(r => setTimeout(r, 10));
  check(nodes.upload.disabled === false, 'upload is enabled after a file is picked');
  check(T.pending.length === EXPORT_TEXT.length, 'the picked text is held for upload');
  check(nodes.preview.disabled === true, 'preview stays disabled until the upload finished');

  // ---- upload in chunks, ofs marches forward
  await T.upload();
  check(uploaded.length >= 1, 'upload sent at least one chunk');
  check(uploaded[0].ofs === 0, 'the first chunk starts at zero');
  let walked = 0;
  uploaded.forEach(u => { check(u.ofs === walked, 'chunk offset ' + u.ofs + ' follows ' + walked); walked += u.len; });
  check(walked === EXPORT_TEXT.length, 'every byte was sent');
  check(nodes.preview.disabled === false, 'preview is enabled once the upload finished');
  check(nodes.msg2.className.indexOf('ok') > 0, 'upload reports success');

  // ---- preview writes nothing
  applied.length = 0;
  await T.preview();
  check(applied.length === 1 && applied[0] === 'dry', 'preview asks the board for a dry run');
  check(applyBody !== null, 'preview sends a body the board can parse');
  check(nodes.apply.disabled === false, 'apply is enabled once the preview came back');
  const plan = tallies(nodes.plan).join('|');
  check(plan.indexOf('39') >= 0, 'the plan table shows the skipped count');

  // ---- apply asks first, and a cancelled confirm writes nothing
  confirmAnswer = false;
  applied.length = 0;
  nodes.apply.disabled = false;
  await T.apply();
  check(applied.length === 0, 'a cancelled confirm sends nothing');
  check(nodes.apply.disabled === false, 'apply stays available after a cancel');

  // ---- and a confirmed one really applies
  confirmAnswer = true;
  await T.apply();
  check(applied.length === 1 && applied[0] === 'real', 'confirm applies for real');
  check(nodes.msg2._text.indexOf('恢复完成') >= 0, 'apply says it finished');
  check(nodes.apply.disabled === true, 'apply is disabled afterwards so it cannot double-write');

  // ---- pushing the package to the server: one button, and the number comes back
  await new Promise(r => { nodes.push.listeners.click[0](); setTimeout(r, 10); });
  check(pushed.length === 1 && pushed[0] === 'POST', 'push posts to the cloud endpoint');
  check(nodes.msg3._text.indexOf('云端已收下') >= 0, 'push says the server took it');
  check(nodes.msg3._text.indexOf('12') >= 0, 'push reports the backup id');
  check(nodes.pushInfo._text.indexOf('KB') > 0, 'push reports how big the package was');
  check(nodes.push.disabled === false, 'push is usable again afterwards');

  // a server that does not want it has to be heard, not swallowed
  pushFails = true;
  nodes.msg3.textContent = '';
  await new Promise(r => { nodes.push.listeners.click[0](); setTimeout(r, 10); });
  check(nodes.msg3.className.indexOf('bad') > 0, 'a refused push reads as a failure');
  check(nodes.msg3._text.indexOf('设备令牌') >= 0, 'the reason the server gave is shown');
  check(nodes.push.disabled === false, 'a failed push does not leave the button stuck');

  console.log((failures === 0 ? 'BACKUP DOM OK ' + checks + ' checks'
                              : 'BACKUP DOM FAILED (' + failures + ' of ' + checks + ')'));
  process.exit(failures === 0 ? 0 : 1);
})();
