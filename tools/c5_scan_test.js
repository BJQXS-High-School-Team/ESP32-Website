// Run the actual config-page click handler against timed-out and partial replies.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const page = fs.readFileSync('src/ConfigPage.cpp', 'utf8');
const js = page.slice(page.indexOf('  function scanNetworks()'), page.indexOf("  $('save').addEventListener", page.indexOf('  function scanNetworks()')));
const ap = {ssid: 'new', band: '5', auth: 1, rssi: -42};
async function click(reply, start = {seq: 7}) {
  const children = [];
  const box = {textContent: 'old', appendChild: el => children.push(el)};
  const button = {addEventListener(name, fn) { this.click = fn; }};
  let message;
  vm.runInNewContext(js, {
    $: id => id === 'scan' ? button : box,
    c5Uplink: true,
    api: async (path, opts) => {
      assert.equal(path, '/api/c5/scan');
      if (!opts) return {seq: 7, items: [], ...reply};
      if (start instanceof Error) throw start;
      return start;
    },
    toast: text => { message = text; },
    document: {createElement: () => ({firstChild: {}, lastChild: {}, addEventListener() {}})}
  });
  button.click();
  assert.equal(box.textContent, '');
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(button.disabled, false);
  return {message, children, box};
}
(async () => {
  const empty = await click({state: 'timeout'});
  assert.match(empty.message, /本轮未收到/);
  assert.equal(empty.children.length, 0);
  const partial = await click({state: 'timeout', items: [ap]});
  assert.equal(partial.children[0].firstChild.textContent, 'new');
  assert.match(partial.children[1].textContent, /部分结果/);
  assert.match((await click({state: 'done'})).box.innerHTML, /没扫到/);
  assert.match((await click({state: 'failed', error_code: 3})).message, /正在连接/);
  assert.match((await click({state: 'done', seq: 6, items: [ap]})).message, /已变化/);
  assert.equal((await click({state: 'done', items: [ap]})).children.length, 1);
  assert.equal((await click({state: 'done', items: [ap]}, new Error('timeout'))).children.length, 0);
  console.log('C5 scan UI: 7 passed');
})().catch(e => { console.error(e); process.exitCode = 1; });
