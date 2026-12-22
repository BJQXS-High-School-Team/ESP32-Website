// Exercise the actual embedded editor without a device or browser dependencies.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
const source = fs.readFileSync(path.join(__dirname, '../../include/HtmlLibrary.h'), 'utf8');
const script = source.slice(source.indexOf('<script>') + 8, source.lastIndexOf('</script>'));
const elements = {}, events = {}, prompts = [], writes = [];
const document = {
  documentElement: {dataset: {}},
  getElementById(id) {
    return elements[id] ??= {value: id === 'slot' ? '1' : '', add() {},
      addEventListener(type, handler) { events[type] = handler; }};
  }
};
let allow = false;
vm.runInNewContext(script, {
  window: {addEventListener() {}}, document, location: {hash: ''},
  Option: function() {}, AbortController, setTimeout, clearTimeout,
  confirm(message) { prompts.push(message); return allow; },
  async fetch(url, options) {
    if (options.method && options.method !== 'GET') writes.push(options.method);
    return {ok: true, json: async () => [],
      text: async () => url.includes('action=info') ? '{"admin":true}' : 'previous'};
  }
});
(async () => {
  for (const op of ['rollback', 'delete']) {
    elements.htmlSource.value = 'draft';
    elements.htmlSource.oninput();
    const click = () => events.click({target: {dataset: {op}, textContent: op}});
    allow = false;
    click();
    await new Promise(setImmediate);
    assert.match(prompts.pop(), /未保存/);
    assert.equal(elements.htmlSource.value, 'draft');
    assert.equal(document.documentElement.dataset.htmlDirty, 'true');
    assert.equal(writes.length, 0);
    allow = true;
    click();
    await new Promise(setImmediate);
    assert.deepEqual(writes.splice(0), [op === 'delete' ? 'DELETE' : 'POST']);
    assert.equal(elements.htmlSource.value, op === 'delete' ? '' : 'previous');
    assert.equal(document.documentElement.dataset.htmlDirty, 'false');
  }
  console.log('PASS draft protection on rollback and delete');
})().catch(error => { console.error(error); process.exitCode = 1; });
