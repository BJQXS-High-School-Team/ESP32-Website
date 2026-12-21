#include "ChatPage.h"

#include "ChatStore.h"
#include "Config.h"
#include "PortalPages.h"
#include "UiKit.h"

namespace {

const char kChatTemplate[] = R"HTML(<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>聊天室 · IFLYTEK TRACE</title>
<link rel="icon" href="/favicon.svg" type="image/svg+xml">
@@UIHEAD@@
<style>
.chat-room{width:100%;max-width:920px;height:calc(100vh - 104px);height:calc(100dvh - 104px);min-height:420px;margin:0 auto;
  display:flex;flex-direction:column;overflow:hidden;background:var(--surface);
  border:1px solid var(--line);border-radius:var(--r);box-shadow:var(--shadow)}
.chat-bar{display:flex;flex-wrap:wrap;align-items:center;gap:var(--s-2);padding:var(--s-3) var(--s-4);
  border-bottom:1px solid var(--line);background:var(--surface)}
.chat-title{display:flex;flex-direction:column;gap:2px;min-width:0;margin-right:auto}
.chat-sub{font-size:var(--fs-xs);color:var(--dim);line-height:1.5}
.chat-tools{display:flex;align-items:center;gap:var(--s-2);flex-wrap:wrap}
.chat-log{flex:1;min-height:0;overflow-y:auto;padding:var(--s-4);display:flex;flex-direction:column;
  gap:10px;background:var(--bg);scrollbar-width:thin;scrollbar-color:var(--line) transparent}
.chat-log::-webkit-scrollbar{width:8px}
.chat-log::-webkit-scrollbar-thumb{background:var(--line);border-radius:8px}
.chat-log .msg{display:flex;flex-direction:column;max-width:86%;align-items:flex-start;gap:4px}
.chat-log .msg.mine{align-self:flex-end;align-items:flex-end}
.chat-log .who{font-size:11px;color:var(--dim);letter-spacing:.02em}
.chat-log .bubble{padding:9px 13px;border-radius:var(--r-lg);background:var(--surface);
  border:1px solid var(--line);color:var(--text);white-space:pre-wrap;word-break:break-word;
  overflow-wrap:anywhere;box-shadow:var(--shadow)}
.chat-log .msg.mine .bubble{background:var(--accent);border-color:transparent;color:var(--accent-ink)}
.chat-log .empty{display:block;margin:auto;text-align:center;color:var(--dim);
  font-size:var(--fs-sm);line-height:1.9;padding:0 20px}
.chat-log .empty b{display:block;color:var(--text);font-size:var(--fs);font-weight:650;
  letter-spacing:.04em;margin-bottom:6px}
.chat-log .jump{position:sticky;bottom:4px;align-self:center;border:1px solid var(--line);
  background:var(--surface-2);color:var(--text);font-size:var(--fs-xs);padding:6px 12px;
  border-radius:var(--r-pill);cursor:pointer;display:none}
.chat-log .jump.show{display:inline-flex}
.chat-form{display:flex;align-items:flex-end;gap:var(--s-2);padding:10px 12px;
  border-top:1px solid var(--line);background:var(--surface)}
.chat-form textarea{flex:1;min-width:0;resize:none;min-height:44px;max-height:132px;padding:10px 13px;
  border-radius:var(--r);border:1px solid var(--line);background:var(--bg);color:var(--text);
  font:var(--fs)/1.5 var(--font);outline:none}
.chat-form textarea:focus{border-color:var(--accent);
  box-shadow:0 0 0 3px color-mix(in srgb,var(--accent) 18%,transparent)}
.chat-form .send{min-width:76px;min-height:44px}
.chat-hint{font-size:11px;color:var(--dim);text-align:center;padding:0 12px 9px;background:var(--surface)}
.chat-state{display:inline-flex;align-items:center;gap:6px}
.dot{width:7px;height:7px;border-radius:50%;background:var(--warn);display:inline-block}
.dot.ok{background:var(--ok)}
.dot.bad{background:var(--bad)}
@media(max-width:560px){
  .chat-room{height:calc(100dvh - 52px - 24px);min-height:360px;border-radius:0;border-left:0;border-right:0}
  .chat-bar{padding:10px 12px}
  .chat-form{padding:8px 10px;gap:6px}
  .chat-form .send{min-width:64px;padding:0 12px}
  .chat-hint{padding-bottom:6px}
}
@media(max-height:640px){
  .chat-room{height:calc(var(--view,100vh) - 60px);min-height:0}
  .chat-bar,.chat-form{padding:4px 10px}
  .chat-sub,.chat-hint{display:none}
}
.chat-log>*{flex-shrink:0}
</style>
</head>
<body>
@@SHELL@@
<section class="chat-room" aria-label="公共聊天室">
  <div class="chat-bar">
    <div class="chat-title"><span class="chat-sub">热点 @@SSID@@ · 板载聊天室 · @@KEEP@@</span></div>
    <div class="chat-tools">
      <button class="btn ghost sm" id="whoami" type="button" title="点击改昵称">@@NICK@@</button>
      <a class="btn ghost sm" href="/ai">AI 对话</a>
    </div>
  </div>
  <div class="chat-log" id="log">
    <div class="empty" id="empty">
      <b>这里还没有人说话</b>
      同一个热点下的设备都能看到这些消息。<br>
      @@KEEP_NOTE@@
    </div>
    <button class="jump" id="jump">有新消息 ↓</button>
  </div>
  <form class="chat-form" id="form" autocomplete="off">
    <textarea id="text" rows="1" maxlength="@@TEXTMAX@@" placeholder="说点什么…（Enter 发送，Shift+Enter 换行）"></textarea>
    <button class="btn primary send" id="send" type="submit">发送</button>
  </form>
  <div class="chat-hint"><span class="chat-state" id="state"><span class="dot" id="dot"></span> 正在连接…</span></div>
</section>
</main></div></div>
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
    var es,backup;
    function connect(){
    if(document.hidden||es)return;
    es=new EventSource('/api/events');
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
    es.onerror=function(){
      disconnect();
      setState(false,'切换到定时同步');
      if(!document.hidden)backup=setInterval(function(){poll(false)},3500);
    };
    es.onopen=function(){ setState(true,'已连接'); };
    }
    function disconnect(){clearInterval(backup);if(es)es.close();es=null}
    document.addEventListener('visibilitychange',function(){
      disconnect();if(!document.hidden){poll(false);connect()}
    });
    window.addEventListener('pagehide',disconnect);
    window.addEventListener('pageshow',connect);
    connect();
  }else{
    // No EventSource (ancient browser): keep the timer rather than a dead page.
    setInterval(function(){if(!document.hidden)poll(false);},3500);
  }
  field.focus();
})();
</script>
<script src="/shell.js"></script>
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
  page.replace("@@UIHEAD@@", UiKit::head());
  page.replace("@@SHELL@@", UiKit::shell("/chat", "聊天室", ""));
  (void)clients;
  return page;
}
