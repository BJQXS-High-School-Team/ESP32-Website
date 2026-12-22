const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
function inline(name) {
  const cpp = fs.readFileSync(path.join(__dirname, '../../src', name + '.cpp'), 'utf8');
  const script = cpp.match(/<script>([\s\S]*?)<\/script>/)[1];
  new vm.Script(script, { filename: name + '.js' });
  return script;
}
inline('AiPage');
const config = inline('ConfigPage');
const handler = config.slice(config.indexOf("$('verifyKey').addEventListener"),
                             config.indexOf("$('saveKey').addEventListener"));
const controls = {};
const $ = id => controls[id] ??= { value: '', addEventListener(type, fn) { this[type] = fn; } };
let allow = false, status = 401, calls = 0;
vm.runInNewContext(handler, {
  $, confirm(text) { assert.match(text, /计费/); return allow; },
  async postJson(url, payload) {
    calls++;
    assert.equal(url, '/api/ai/verify-key');
    assert.deepEqual(JSON.parse(JSON.stringify(payload)), {provider:'commandcode', confirm:'verify'});
    if (!status) throw Error('timeout');
    return {status, message: status === 401 ? '认证失败' : '已接受'};
  }
});
(async () => {
  const button = $('verifyKey');
  button.click();
  assert.equal(calls, 0);
  allow = true;
  $('aikey').value = 'unsaved';
  button.click();
  assert.equal(calls, 0);
  assert.match($('verifyResult').textContent, /未保存/);
  $('aikey').value = '';
  for (status of [401, 200, 0]) {
    button.click();
    assert(button.disabled && $('saveKey').disabled && $('clearKey').disabled);
    await new Promise(setImmediate);
    assert.equal(button.disabled, false);
    assert.equal($('saveKey').disabled, false);
    assert.equal($('clearKey').disabled, false);
    assert.match($('verifyResult').textContent, status ? new RegExp('HTTP ' + status) : /timeout/);
  }
  assert.equal(calls, 3);
  console.log('PASS inline JS, confirmation, unsaved key, HTTP 401/200 and timeout');
})().catch(e => {console.error(e); process.exitCode = 1;});
