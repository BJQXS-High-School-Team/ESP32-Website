// Sign in / first boot page.
//
// Both modes are the same document. @@MODE@@ is substituted once, into
// <body data-mode>, and CSS uses it to hide the fields the mode does not have;
// the script reads it to decide between /api/login and /api/setup and to know
// whether the second password field is even on screen. So there is exactly one
// form to keep right, and it works before the script runs.
//
// Nothing here talks to the network except the one POST the visitor triggers, and
// nothing is fetched from anywhere else: the only host that can answer is the
// board, so the page is CSS, HTML and one script, all of it inline.

#include "LoginPage.h"

namespace {

// @@MESSAGE@@ arrives as a sentence - a sign-in failure, "只允许 X", an upstream
// error - and can hold '<' or '"'. It is written into text content, but a message
// that closes a tag by accident would still corrupt the document, so it is escaped
// once on the C++ side rather than trusted.
String escape(const String& text) {
  String out;
  out.reserve(text.length() + 8);
  for (size_t i = 0; i < text.length(); ++i) {
    const char c = text[i];
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out += c; break;
    }
  }
  return out;
}

// Same raw-literal shape as the other pages: the static part stays readable, and a
// page editor can drop it straight into a browser to look at it.
const char kPage[] = R"PAGE(<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>IFLYTEK TRACE · 登录</title>
<link rel="icon" href="/favicon.svg">
<style>
:root{--bg:#0b1220;--card:#0d1526;--line:#1e2b45;--line2:#2b3b5c;--txt:#e8eef8;--dim:#93a6c4;--acc:#2f6bff;--acc2:#4dd6c1}
*{box-sizing:border-box;margin:0;padding:0}
body{min-height:100vh;display:flex;flex-direction:column;align-items:center;color:var(--txt);background:var(--bg);
font:14px/1.6 -apple-system,"PingFang SC","Microsoft YaHei",Arial,sans-serif;
padding:16px 16px calc(16px + env(safe-area-inset-bottom))}
.wrap{width:100%;max-width:380px;margin:auto;display:flex;flex-direction:column;gap:16px}
header{display:flex;align-items:center;gap:11px;padding-bottom:14px;border-bottom:1px solid var(--line)}
.mark{width:34px;height:34px;border-radius:11px;display:grid;place-items:center;color:#04101f;font-weight:800;font-size:13px;
background:linear-gradient(135deg,var(--acc),var(--acc2))}
.brand b{display:block;font-size:15px}
.brand span{font-size:11px;color:var(--dim);text-transform:uppercase}
h1{font-size:22px}
.lead{color:var(--dim);font-size:13px;margin-top:-8px}
.msg{padding:10px 12px;border-radius:10px;border:1px solid var(--line2);background:var(--card);font-size:13px;overflow-wrap:anywhere}
.msg:empty{display:none}
.msg.bad{border-color:#6f2b2b;color:#ffc9c9}
form{display:flex;flex-direction:column;border:1px solid var(--line);border-radius:14px;padding:4px 15px 15px;background:var(--card)}
.f{display:flex;flex-direction:column;margin-top:12px}
label{font-size:12px;color:var(--dim);margin-bottom:5px}
input{width:100%;padding:11px 12px;border-radius:10px;border:1px solid var(--line2);background:#0a1120;color:var(--txt);
font-size:16px;font-family:inherit;outline:none}
input:focus{border-color:var(--acc)}
button{margin-top:18px;min-height:46px;border:0;border-radius:10px;font-size:15px;font-family:inherit;font-weight:600;
cursor:pointer;color:#f4f8ff;background:linear-gradient(135deg,var(--acc),#1d4ed8)}
button:disabled{opacity:.55;cursor:default}
.hint{font-size:11.5px;color:var(--dim);margin-top:10px}
footer{color:var(--dim);font-size:11.5px;border-top:1px solid var(--line);padding-top:12px}
body[data-mode="login"] .m-setup{display:none}
body[data-mode="setup"] .m-login{display:none}
</style></head>
<body data-mode="@@MODE@@">
<div class="wrap">
<header>
  <div class="mark">iF</div>
  <div class="brand"><b>IFLYTEK TRACE</b><span class="m-login">sign in</span><span class="m-setup">first boot</span></div>
</header>
<h1 class="m-login">登录</h1>
<h1 class="m-setup">建一个管理员账号</h1>
<p class="lead m-login">这台板子要先登录，才能进控制台。</p>
<p class="lead m-setup">板子上还没有账号。下面填的会成为管理员，以后从这里登录。</p>
<div id="msg" class="msg">@@MESSAGE@@</div>
<form id="form" novalidate>
  <div class="f">
    <label for="user">用户名</label>
    <input id="user" name="user" autocomplete="username" placeholder="用户名">
  </div>
  <div class="f">
    <label for="pass">密码</label>
    <input id="pass" name="pass" type="password" autocomplete="current-password" placeholder="密码">
  </div>
  <div class="m-setup"><div class="f">
    <label for="pass2">确认密码</label>
    <input id="pass2" name="pass2" type="password" autocomplete="new-password" placeholder="再输一遍">
  </div></div>
  <button id="go" type="submit"><span class="m-login">登录</span><span class="m-setup">创建并进入</span></button>
  <p class="hint m-setup">用户名 1–23 个字符，不能有空格。这是管理员账号，密码忘了没法找回，只能清空整机重来。</p>
</form>
<footer>设备地址 @@APIP@@ · 页面由板子自己提供，不经过外网。</footer>
</div>
<script>
(function () {
  // <body data-mode> picks the endpoint, the pass2 check and the button text.
  var setup = document.body.getAttribute('data-mode') === 'setup';
  var msg = document.getElementById('msg'),
      user = document.getElementById('user'),
      pass = document.getElementById('pass'),
      pass2 = document.getElementById('pass2'),
      go = document.getElementById('go');
  var idle = setup ? '创建并进入' : '登录',
      wait = setup ? '创建中…' : '登录中…';

  function say(text, bad) {
    msg.textContent = text || '';
    msg.className = bad ? 'msg bad' : 'msg';
  }

  function busy(on) {
    go.disabled = on;
    go.textContent = on ? wait : idle;
  }

  // The board checks all of this again; this copy only saves a round trip.
  function complaint() {
    var name = user.value.trim(), pwd = pass.value;
    if (!name) return '先填用户名';
    if (setup && (name.length > 23 || /\s/.test(name))) return '用户名 1–23 个字符，不能有空格';
    if (!pwd) return '密码不能为空';
    if (setup && pwd !== pass2.value) return '两次输入的密码不一样';
    return '';
  }

  document.getElementById('form').addEventListener('submit', function (e) {
    e.preventDefault();
    if (go.disabled) return;
    var bad = complaint();
    if (bad) { say(bad, true); return; }
    say('', false);
    busy(true);
    fetch(setup ? '/api/setup' : '/api/login', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({user: user.value.trim(), pass: pass.value})
    }).then(function (r) {
      // An Arduino error path is often not JSON at all, so a failed parse must
      // still read as a sentence.
      return r.json().then(function (j) { return j; }, function () {
        return {ok: false, message: '设备回了 HTTP ' + r.status + '，没说原因'};
      });
    }).then(function (res) {
      if (res && res.ok) { location.href = '/'; return; }
      busy(false);
      say((res && res.message) || '没有成功，再试一次', true);
    }).catch(function () {
      busy(false);
      say('连不上设备：热点断了就重连再试', true);
    });
  });

  user.focus();
})();
</script>
</body></html>)PAGE";

// A key: this page is the one that asks for credentials. Same 32 px grid and dark
// tile as the other app icons, so / can list it without a special case.
const char kIcon[] =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 32 32\"><rect width=\"32\" height=\"32\" "
    "rx=\"8\" fill=\"#0b1220\"/><circle cx=\"16\" cy=\"10.5\" r=\"4.5\" fill=\"none\" stroke=\"#4dd6c1\" "
    "stroke-width=\"2\"/><path d=\"M16 15v10\" fill=\"none\" stroke=\"#e8eef8\" stroke-width=\"2\" "
    "stroke-linecap=\"round\"/><path d=\"M16 21h-4M16 24h-3\" fill=\"none\" stroke=\"#e8eef8\" "
    "stroke-width=\"2\" stroke-linecap=\"round\"/></svg>";

}  // namespace

namespace LoginPage {

String html(const String& apIp, bool firstBoot, const String& message) {
  String page(kPage);
  page.replace("@@MODE@@", firstBoot ? "setup" : "login");
  page.replace("@@APIP@@", escape(apIp));
  // Last: a message is arbitrary text, never a placeholder.
  page.replace("@@MESSAGE@@", escape(message));
  return page;
}

const char* icon() { return kIcon; }

}  // namespace LoginPage
