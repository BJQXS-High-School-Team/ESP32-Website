#include "ChatPage.h"

#include "ChatStore.h"
#include "Config.h"
#include "PortalPages.h"

namespace {

const char kChatTemplate[] = R"HTML(<!doctype html>
<html lang="zh"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="theme-color" content="#0b0f14">
<title>LAN CHAT · IFLYTEK TRACE</title>
<link rel="icon" href="/favicon.svg" type="image/svg+xml">
<style>
:root{
  color-scheme:dark;
  --bg:#0b0f14; --card:#121821; --card-2:#0f151d; --line:#212c3a;
  --text:#e6edf6; --dim:#8698ad; --accent:#4fc3f7; --amber:#ffb74d;
  --mine:#1d3a5c; --theirs:#161f2b;
}
*{box-sizing:border-box}
html,body{height:100%}
body{
  margin:0; background:
    radial-gradient(1100px 620px at 12% -12%, #14293d 0%, transparent 62%),
    radial-gradient(800px 520px at 88% 108%, #1a2130 0%, transparent 60%),
    var(--bg);
  color:var(--text);
  font:15px/1.55 -apple-system,BlinkMacSystemFont,"Segoe UI","PingFang SC","Hiragino Sans GB","Microsoft YaHei",sans-serif;
  display:flex; justify-content:center;
}
.app{width:100%; max-width:720px; height:100vh;height:100dvh; display:flex; flex-direction:column;
  border-left:1px solid rgba(255,255,255,.04); border-right:1px solid rgba(255,255,255,.04)}
header{padding:14px 16px 10px; display:flex; align-items:center;
  border-bottom:1px solid var(--line); background:rgba(11,15,20,.82); backdrop-filter:blur(12px)}
.logo{width:36px;height:36px;border-radius:11px;flex:0 0 auto;
  background:linear-gradient(135deg,#2f6bff,#4dd6c1); display:grid;place-items:center;
  font-weight:700;font-size:13px;color:#04121f;letter-spacing:.5px}
.titles{min-width:0;flex:1}
h1{margin:0;font-size:15px;letter-spacing:.14em;text-transform:uppercase;font-weight:650}
.sub{margin:2px 0 0;font-size:12px;color:var(--dim);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.tools{display:flex;align-items:center;flex:0 0 auto;min-width:0}
.pill{border:1px solid var(--line);background:var(--card);color:var(--dim);
  font-size:12px;padding:6px 10px;border-radius:999px;cursor:pointer;text-decoration:none;
  display:inline-flex;align-items:center;white-space:nowrap;transition:border-color .15s,color .15s}
.pill:hover{border-color:#33506e;color:var(--text)}
.dot{width:7px;height:7px;border-radius:50%;background:var(--amber);box-shadow:0 0 8px currentColor}
.dot.ok{background:#4ade80}
.dot.bad{background:#ef5350}
.log{flex:1;overflow-y:auto;padding:16px 14px 6px;display:flex;flex-direction:column;
  scrollbar-width:thin;scrollbar-color:#2a3746 transparent}
.log::-webkit-scrollbar{width:8px}
.log::-webkit-scrollbar-thumb{background:#243040;border-radius:8px}
.msg{display:flex;flex-direction:column;max-width:86%;align-items:flex-start}
.msg.mine{align-self:flex-end;align-items:flex-end}
.who{font-size:11px;color:var(--dim);letter-spacing:.02em}
.bubble{padding:9px 13px;border-radius:14px;background:var(--theirs);border:1px solid var(--line);
  white-space:pre-wrap;word-break:break-word;overflow-wrap:anywhere;box-shadow:0 1px 0 rgba(255,255,255,.02)}
.msg.mine .bubble{background:var(--mine);border-color:#2b527f}
.msg.mine .who{color:#7fb2e0}
.empty{margin:auto;text-align:center;color:var(--dim);font-size:13px;line-height:1.9;padding:0 20px}
.empty b{display:block;color:var(--text);font-size:16px;letter-spacing:.04em;margin-bottom:6px}
.jump{position:sticky;bottom:8px;align-self:center;border:1px solid var(--line);background:#182231;
  color:var(--text);font-size:12px;padding:6px 12px;border-radius:999px;cursor:pointer;display:none}
.jump.show{display:block}
form{display:flex;padding:10px 12px calc(10px + env(safe-area-inset-bottom));
  border-top:1px solid var(--line);background:rgba(11,15,20,.9);backdrop-filter:blur(12px)}
textarea{flex:1;min-width:0;resize:none;min-height:44px;max-height:132px;padding:11px 13px;border-radius:13px;
  border:1px solid var(--line);background:var(--card-2);color:var(--text);font:inherit;line-height:1.5;outline:none}
textarea:focus{border-color:#3a6d99;box-shadow:0 0 0 3px rgba(79,195,247,.12)}
button.send{border:0;border-radius:13px;padding:0 18px;min-width:74px;font:inherit;font-weight:600;
  background:linear-gradient(135deg,#2f6bff,#4dd6c1);color:#04121f;cursor:pointer;transition:filter .15s,transform .1s}
button.send:hover{filter:brightness(1.08)}
button.send:active{transform:translateY(1px)}
button.send:disabled{opacity:.5;cursor:not-allowed;filter:none}
.hint{font-size:11px;color:#5d6d81;text-align:center;padding:0 0 8px}
a.inline{color:var(--accent);text-decoration:none}
a.inline:hover{text-decoration:underline}
@media(max-width:560px){
  .sub{display:none}
  .app{border:0}
  header{padding:12px 12px 9px}

  .pill{padding:6px 9px;font-size:11px}
  #boardLink{display:none}
  button.send{min-width:64px;padding:0 14px}
}
header > *:not(:last-child),.tools > *:not(:last-child),form > *:not(:last-child){margin-right:8px}
.pill > *:not(:last-child){margin-right:6px}
.log > *:not(:last-child){margin-bottom:10px}
.msg > *:not(:last-child){margin-bottom:4px}
</style>
</head>
<body>
<div class="app">
  <header>
    <div class="logo">TR</div>
    <div class="titles">
      <h1>LAN CHAT</h1>
      <p class="sub">热点 @@SSID@@ · 板载聊天室 · @@KEEP@@</p>
    </div>
    <div class="tools">
      <button class="pill" id="whoami" title="点击改昵称">@@NICK@@</button>
      <a class="pill" href="/ai">AI 对话</a>
      <a class="pill" href="/" id="boardLink">看板</a>
    </div>
  </header>
  <div class="log" id="log">
    <div class="empty" id="empty">
      <b>这里还没有人说话</b>
      同一个热点下的设备都能看到这些消息。<br>
      @@KEEP_NOTE@@
    </div>
    <button class="jump" id="jump">有新消息 ↓</button>
  </div>
  <form id="form" autocomplete="off">
    <textarea id="text" rows="1" maxlength="@@TEXTMAX@@" placeholder="说点什么…（Enter 发送，Shift+Enter 换行）"></textarea>
    <button class="send" id="send" type="submit">发送</button>
  </form>
  <div class="hint"><span id="state"><span class="dot" id="dot"></span> 正在连接…</span></div>
</div>
<script>
(function(){
  var log=document.getElementById('log'), empty=document.getElementById('empty'),
      jump=document.getElementById('jump'), form=document.getElementById('form'),
      field=document.getElementById('text'), sendBtn=document.getElementById('send'),
      whoami=document.getElementById('whoami'), stateEl=document.getElementById('state'),
      dot=document.getElementById('dot');
  var NAME_KEY='iflytek-chat-name';
  var nick;
  try{nick=localStorage.getItem(NAME_KEY);}catch(e){}
  function showNick(){
    whoami.textContent=nick;
    try{localStorage.setItem(NAME_KEY,nick);}catch(e){}
  }
  if(!nick)nick='游客'+Math.floor(1000+Math.random()*9000);
  showNick();
  var lastId=0, seen=0, stick=true, sending=false;

  function esc(s){return s;}
  function atBottom(){return log.scrollHeight-log.scrollTop-log.clientHeight<64;}
  function scrollDown(){log.scrollTop=log.scrollHeight;}

  // Two clocks, because a message has two possible origins. Live messages carry
  // `ago` (millis since boot, only meaningful for this run). Restored messages
  // come from flash, where millis() would be nonsense, so the board sends `ts`
  // in epoch seconds instead and we show wall-clock time.
  function stamp(m){
    if(m.ts){
      var d=new Date(m.ts*1000), now=new Date();
      var hm=('0'+d.getHours()).slice(-2)+':'+('0'+d.getMinutes()).slice(-2);
      // Older than today shows the date too, so a restored room does not look
      // like it all happened this morning.
      var same=d.toDateString()===now.toDateString();
      return same?hm:(d.getMonth()+1)+'/'+d.getDate()+' '+hm;
    }
    if(typeof m.ago!=='number') return '';
    return m.ago<60000?Math.max(1,Math.round(m.ago/1000))+'s':Math.round(m.ago/60000)+'m';
  }

  function bubble(m){
    var wrap=document.createElement('div');
    wrap.className='msg'+(m.name===nick?' mine':'');
    var who=document.createElement('div'); who.className='who';
    who.textContent=m.name+' · '+stamp(m);
    if(m.restored) who.title='重启前保存的消息';
    var body=document.createElement('div'); body.className='bubble';
    body.textContent=m.text;
    wrap.appendChild(who); wrap.appendChild(body);
    if(empty&&empty.parentNode) empty.parentNode.removeChild(empty);
    log.insertBefore(wrap,jump);
    return wrap;
  }

  function setState(ok,txt){
    dot.className='dot'+(ok===true?' ok':ok===false?' bad':'');
    stateEl.innerHTML=''; stateEl.appendChild(dot); stateEl.appendChild(document.createTextNode(' '+txt));
  }

  function poll(first){
    var url='/api/chat/'+(first?0:lastId);
    fetch(url,{cache:'no-store'}).then(function(r){
      if(!r.ok) throw new Error('HTTP '+r.status);
      return r.json();
    }).then(function(data){
      setState(true,'已连接 · '+data.messages.length+' 条新消息');
      var stick2=stick||atBottom();
      var added=0;
      data.messages.forEach(function(m){
        if(m.id<=lastId) return;
        lastId=m.id; bubble(m); added++;
      });
      seen+=added;
      if(added&&stick2) scrollDown();
      if(added&&!stick2) jump.classList.add('show');
      if(!added) setState(true,'已连接 · 共 '+(data.total||0)+' 条');
    }).catch(function(e){
      setState(false,'离线：'+e.message);
    });
  }

  whoami.addEventListener('click',function(){
    var next=prompt('你的昵称（最多 @@NAMEMAX@@ 字）',nick);
    if(next===null) return;
    next=next.trim().slice(0,@@NAMEMAX@@);
    if(!next) return;
    nick=next; showNick();
  });

  log.addEventListener('scroll',function(){
    stick=atBottom();
    if(stick) jump.classList.remove('show');
  });
  jump.addEventListener('click',function(){scrollDown();jump.classList.remove('show');});

  field.addEventListener('input',function(){
    field.style.height='auto';
    field.style.height=Math.min(132,field.scrollHeight)+'px';
  });
  var composing=false;field.addEventListener('compositionstart',function(){composing=true});field.addEventListener('compositionend',function(){composing=false});field.addEventListener('keydown',function(e){
    if(e.key==='Enter'&&!e.shiftKey&&!composing&&!e.isComposing&&e.keyCode!==229){e.preventDefault();sendBtn.click();}
  });

  form.addEventListener('submit',function(e){
    e.preventDefault();
    var text=field.value.trim();
    if(!text||sending) return;
    sending=true; sendBtn.disabled=true;
    fetch('/api/chat',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},
      body:'name='+encodeURIComponent(nick)+'&text='+encodeURIComponent(text)})
      .then(function(r){return r.json().then(function(j){return {ok:r.ok,j:j};});})
      .then(function(res){
        if(!res.ok||!res.j.ok) throw new Error(res.j.message||'发送失败');
        field.value=''; field.style.height='44px'; stick=true; poll(false);
      })
      .catch(function(err){ setState(false,err.message); })
      .finally(function(){ sending=false; sendBtn.disabled=false; field.focus(); });
  });

  poll(true);
  // One stream per tab instead of a request every 1.2 s. The event carries the
  // newest id; the fetch that follows is the same snapshot the timer used to
  // make, so nothing about rendering changed — only when it happens.
  //
  // EventSource reconnects by itself and sends Last-Event-ID, so a phone that
  // slept through a message catches up on wake. `restart` means the board has
  // forgotten what we missed: re-read from zero rather than diff.
  if(window.EventSource){
    var es=new EventSource('/api/events');
    es.addEventListener('chat',function(){ poll(false); });
    es.addEventListener('restart',function(){
      // The board has forgotten what we missed, and the cleared room is the case
      // that matters: its newest id goes *backwards*, so replaying from 0 into a
      // log that still shows the old messages would double every bubble. Drop the
      // bubbles (keeping the empty-state hint and the jump button) and re-read.
      var nodes=log.querySelectorAll('.msg');
      for(var i=0;i<nodes.length;i++) log.removeChild(nodes[i]);
      if(empty&&!empty.parentNode) log.insertBefore(empty,jump);
      lastId=0; seen=0; stick=true; jump.classList.remove('show');
      poll(true);
    });
    es.onerror=function(){ setState(false,'事件流断开，正在重连'); };
    es.onopen=function(){ setState(true,'已连接'); };
  }else{
    // No EventSource (ancient browser): keep the timer rather than a dead page.
    setInterval(function(){poll(false);},1500);
  }
  field.focus();
})();
</script>
</body></html>
)HTML";

}  // namespace

String ChatPage::icon() {
  return String(F(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 32 32\"><rect width=\"32\" "
      "height=\"32\" rx=\"8\" fill=\"#0b0f14\"/><path d=\"M8 10h16v10H14l-4 4v-4H8z\" "
      "fill=\"none\" stroke=\"#4fc3f7\" stroke-width=\"2\" stroke-linejoin=\"round\"/><circle "
      "cx=\"13\" cy=\"15\" r=\"1.4\" fill=\"#ffb74d\"/><circle cx=\"17\" cy=\"15\" r=\"1.4\" "
      "fill=\"#ffb74d\"/><circle cx=\"21\" cy=\"15\" r=\"1.4\" fill=\"#ffb74d\"/></svg>"));
}

String ChatPage::html(const String& apIp, const String& apSsid, size_t clients) {
  String page(kChatTemplate);
  // Whether the room survives a reboot is a property of the build and the flash
  // at once, so the page must not hardcode either answer: "重启即清空" is wrong on
  // a mounted 7 MB partition and "自动保存" is wrong when LittleFS failed to
  // mount, and telling the user the wrong one is worse than saying nothing.
  const bool keep = gChat.persistent();
  page.replace("@@KEEP@@", keep ? String(F("最近 @@CAPACITY@@ 条会自动保存")) : String(F("只存在内存里，重启即清空")));
  page.replace("@@KEEP_NOTE@@",
               keep ? String(F("记完就写进板子的 flash，重启后还在。"))
                    : String(F("这台板子当前没有可用的文件系统，消息只留在内存里。")));
  page.replace("@@CAPACITY@@", String(CHAT_CAPACITY));
  page.replace("@@SSID@@", PortalPages::escape(apSsid.length() ? apSsid : String("IFLYTEK-DEMO")));
  page.replace("@@TEXTMAX@@", String(CHAT_TEXT_MAX));
  page.replace("@@NAMEMAX@@", String(CHAT_NAME_MAX));
  page.replace("@@NICK@@", "游客");
  page.replace("@@IP@@", apIp);
  (void)clients;
  return page;
}
