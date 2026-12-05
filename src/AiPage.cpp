#include "AiPage.h"

#include "Config.h"
#include "PortalPages.h"

namespace {

// Model ids verified against the key in Config.h (the free tier rejects a few
// of the newer ones with MODEL_NOT_IN_PLAN). Keep the list short: every entry is
// also validated on the board before the request leaves the chip.
const char kAiTemplate[] = R"HTML(<!doctype html>
<html lang="zh"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="theme-color" content="#0d1016">
<title>AI · IFLYTEK TRACE</title>
<link rel="icon" href="/favicon.svg" type="image/svg+xml">
<style>
:root{
  color-scheme:dark;
  --bg:#0d1016; --panel:#141a23; --panel-2:#101620; --line:#212b38;
  --text:#e8eef7; --dim:#8a9aae; --blue:#4d8dff; --cyan:#4dd6c1; --amber:#ffb74d;
}
*{box-sizing:border-box}
html,body{height:100%}
body{margin:0;background:
  radial-gradient(900px 520px at 18% -8%, #16243a 0%, transparent 60%),
  radial-gradient(760px 480px at 86% 104%, #16202e 0%, transparent 58%),
  var(--bg);
  color:var(--text);font:15px/1.65 -apple-system,BlinkMacSystemFont,"Segoe UI","PingFang SC","Microsoft YaHei",sans-serif}
.app{width:100%;max-width:820px;min-height:100dvh;margin:0 auto;display:flex;flex-direction:column}
header{position:sticky;top:0;z-index:5;display:flex;align-items:center;gap:10px;
  padding:12px 16px;border-bottom:1px solid var(--line);background:rgba(13,16,22,.86);backdrop-filter:blur(14px)}
.logo{width:34px;height:34px;border-radius:10px;flex:0 0 auto;display:grid;place-items:center;
  background:linear-gradient(135deg,var(--blue),var(--cyan));color:#04121f;font-weight:700;font-size:12px}
h1{margin:0;font-size:14px;letter-spacing:.16em;font-weight:650}
.meta{font-size:11px;color:var(--dim);margin-top:1px}
.spacer{flex:1}
select,.btn{font:inherit;font-size:12px;color:var(--text);background:var(--panel);
  border:1px solid var(--line);border-radius:999px;padding:7px 12px;cursor:pointer;outline:none}
select{max-width:190px;appearance:none;background-image:none}
select:focus,.btn:focus-visible{border-color:#3a6d99;box-shadow:0 0 0 3px rgba(77,141,255,.15)}
a.btn{text-decoration:none;display:inline-flex;align-items:center}
.btn{white-space:nowrap}
main{flex:1;padding:20px 16px 12px;display:flex;flex-direction:column;gap:18px}
.hero{margin:6px auto 2px;text-align:center;max-width:560px}
.hero h2{margin:0 0 6px;font-size:22px;letter-spacing:.01em}
.hero p{margin:0;color:var(--dim);font-size:13px}
.chips{display:flex;flex-wrap:wrap;gap:8px;justify-content:center;margin-top:16px}
.chip{border:1px solid var(--line);background:var(--panel-2);color:var(--text);font-size:13px;
  padding:9px 14px;border-radius:999px;cursor:pointer;transition:border-color .15s,transform .1s}
.chip:hover{border-color:#3a6d99;transform:translateY(-1px)}
.turn{display:flex;gap:12px}
.turn .avatar{width:28px;height:28px;border-radius:9px;flex:0 0 auto;display:grid;place-items:center;
  font-size:11px;font-weight:700;margin-top:2px}
.turn.user .avatar{background:#243752;color:#9dc2f0}
.turn.bot .avatar{background:linear-gradient(135deg,var(--blue),var(--cyan));color:#04121f}
.body{min-width:0;flex:1}
.role{font-size:11px;color:var(--dim);letter-spacing:.08em;text-transform:uppercase;margin-bottom:4px}
.user .text{background:var(--panel);border:1px solid var(--line);border-radius:13px;padding:10px 14px;
  white-space:pre-wrap;overflow-wrap:anywhere}
.bot .text{overflow-wrap:anywhere}
.bot .text p{margin:0 0 10px}
.bot .text p:last-child{margin-bottom:0}
.bot .text pre{background:#0a0f16;border:1px solid var(--line);border-radius:11px;padding:11px 13px;
  overflow-x:auto;font-size:13px;line-height:1.55;margin:0 0 10px}
.bot .text code{font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;font-size:13px}
.bot .text :not(pre)>code{background:#182233;border:1px solid var(--line);border-radius:6px;padding:1px 5px}
.bot .text ul,.bot .text ol{margin:0 0 10px;padding-left:20px}
.bot .text li{margin:2px 0}
.bot .text strong{color:#fff}
.think{border:1px solid var(--line);background:var(--panel-2);border-radius:11px;margin-bottom:10px;font-size:13px}
.think summary{cursor:pointer;padding:8px 12px;color:var(--dim);list-style:none;display:flex;align-items:center;gap:8px}
.think summary::-webkit-details-marker{display:none}
.think summary::before{content:"▸";color:var(--amber);font-size:11px}
.think[open] summary::before{content:"▾"}
.think .inner{padding:0 12px 10px;color:#a9b8cb;white-space:pre-wrap;overflow-wrap:anywhere;
  border-top:1px dashed var(--line);margin-top:2px;padding-top:8px}
.caret{display:inline-block;width:7px;height:15px;background:var(--cyan);border-radius:2px;
  vertical-align:-2px;animation:blink 1s steps(2) infinite;margin-left:2px}
@keyframes blink{0%,49%{opacity:1}50%,100%{opacity:0}}
.err{border:1px solid #5b2a2a;background:#25141a;color:#ffb4b4;border-radius:11px;padding:10px 13px;font-size:13px}
.tool{font-size:12px;color:var(--dim);border-left:2px solid var(--cyan);padding:2px 0 2px 9px;
  margin-bottom:8px;overflow-wrap:anywhere;font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace}
.toggle{display:inline-flex;align-items:center;gap:6px;font-size:12px;color:var(--dim);
  border:1px solid var(--line);background:var(--panel);border-radius:9px;padding:6px 9px;cursor:pointer;
  white-space:nowrap}
.toggle input{accent-color:var(--cyan);margin:0}
.btn.pic{position:relative;white-space:nowrap}
#thumb{height:26px;width:26px;object-fit:cover;border-radius:6px;border:1px solid var(--line)}
header select{max-width:132px}
footer{position:sticky;bottom:0;z-index:5;background:linear-gradient(to top,rgba(13,16,22,.98) 55%,rgba(13,16,22,.75));
  backdrop-filter:blur(14px);border-top:1px solid var(--line);padding:10px 12px calc(10px + env(safe-area-inset-bottom))}
.composer{max-width:820px;margin:0 auto;display:flex;gap:8px;align-items:flex-end}
textarea{flex:1;resize:none;min-height:46px;max-height:150px;padding:12px 14px;border-radius:14px;
  border:1px solid var(--line);background:var(--panel-2);color:var(--text);font:inherit;line-height:1.5;outline:none}
textarea:focus{border-color:#3a6d99;box-shadow:0 0 0 3px rgba(77,141,255,.14)}
button.primary,button.stop{border:0;border-radius:14px;min-width:66px;padding:0 16px;height:46px;font:inherit;
  font-weight:600;cursor:pointer;transition:filter .15s,transform .1s}
button.primary{background:linear-gradient(135deg,var(--blue),var(--cyan));color:#04121f}
button.stop{background:#3a1f26;color:#ffb4b4;border:1px solid #5b2a2a}
button.primary:hover{filter:brightness(1.08)}
button.primary:disabled{opacity:.45;cursor:not-allowed;filter:none}
.hint{max-width:820px;margin:8px auto 0;font-size:11px;color:#5d6d81;text-align:center}
@media(max-width:560px){
  select{max-width:132px}
  .hero h2{font-size:19px}
}
</style>
</head>
<body>
<div class="app">
  <header>
    <div class="logo">AI</div>
    <div>
      <h1>IFLYTEK TRACE AI</h1>
      <div class="meta">板载代理 · @@HOST@@ · 密钥不离开芯片</div>
    </div>
    <div class="spacer"></div>
    <select id="provider" title="AI 通道">
      <option value="commandcode">Command Code</option>
    </select>
    <select id="model" title="模型">
      <option value="deepseek/deepseek-v4.1-flash">deepseek-v4.1-flash</option>
    </select>
    <label class="toggle" id="toolsBox" title="允许 AI 抓取网页">
      <input type="checkbox" id="tools" checked> 联网抓取
    </label>
    <label class="btn pic" id="picBtn" title="发一张图片给模型看，板子会先把它缩到 768 像素再传">图片
      <input type="file" id="pic" accept="image/*" hidden>
    </label>
    <img id="thumb" alt="" hidden>
    <button class="btn" id="new" title="清空这轮对话">新对话</button>
    <a class="btn" href="@@SITE@@/chat">聊天室</a>
    <a class="btn" href="@@SITE@@/">看板</a>
  </header>

  <main id="main">
    <div class="hero" id="hero">
      <h2>和板子聊聊</h2>
      <p>这台 ESP32-S3 只有一个 2.8 寸屏和 8 MB PSRAM，但它能把请求转发给真的模型。</p>
      <div class="chips" id="chips">
        <button class="chip">用一句话说明 DNS 劫持是怎么做到的</button>
        <button class="chip">写一段 20 行的 Python，扫描局域网存活主机</button>
        <button class="chip">ESP32-S3 和 ESP32-C3 的主要区别？</button>
        <button class="chip">给我三个周末能做完的硬件小项目</button>
      </div>
    </div>
  </main>

  <footer>
    <div class="composer">
      <textarea id="text" rows="1" placeholder="问点什么…（Enter 发送，Shift+Enter 换行）"></textarea>
      <button class="primary" id="send">发送</button>
      <button class="stop" id="stop" hidden>停止</button>
    </div>
    <div class="hint">回复由所选通道生成；勾上「联网抓取」时，板子会先用 DeepSeek 搜索接口找页面（web_search），需要正文再抓一页（fetch_url），然后才回答。控制器断开连接即中止。</div>
  </footer>
</div>

<script>
(function(){
  var main=document.getElementById('main'), hero=document.getElementById('hero'),
      form=null, field=document.getElementById('text'), sendBtn=document.getElementById('send'),
      stopBtn=document.getElementById('stop'), modelSel=document.getElementById('model'),
      providerSel=document.getElementById('provider'), toolsChk=document.getElementById('tools'),
      newBtn=document.getElementById('new');
  // One id per tab: pressing 停止 here must not cancel somebody else's run.
  var sid=(function(){try{var v=sessionStorage.getItem('ai-sid');
    if(!v){v='a'+Math.random().toString(36).slice(2,10);sessionStorage.setItem('ai-sid',v)}
    return v}catch(e){return 'main'}})();
  var busy=false, ctrl=null, turns=[];   // turns: {role:'user'|'bot', text:'...'}
  var picInput=document.getElementById('pic'), picBtn=document.getElementById('picBtn'),
      thumb=document.getElementById('thumb'), hasImage=false;

  // Downscale in the browser before uploading: a 12 MP phone shot is 4 MB and the
  // board would spend a minute pushing it upstream. 768 px / q0.72 lands around
  // 60-120 KB, which is a normal image for the model and a quick POST for us.
  function shrink(file){
    return new Promise(function(resolve,reject){
      var img=new Image(), url=URL.createObjectURL(file);
      img.onload=function(){
        var max=768, w=img.naturalWidth||img.width, h=img.naturalHeight||img.height;
        var s=Math.min(1,max/Math.max(w,h));
        var c=document.createElement('canvas');
        c.width=Math.max(1,Math.round(w*s)); c.height=Math.max(1,Math.round(h*s));
        c.getContext('2d').drawImage(img,0,0,c.width,c.height);
        URL.revokeObjectURL(url);
        c.toBlob(function(b){ b?resolve(b):reject(new Error('canvas 出不了图')) },'image/jpeg',0.72);
      };
      img.onerror=function(){ URL.revokeObjectURL(url); reject(new Error('读不出这张图')) };
      img.src=url;
    });
  }
  if(picInput){
    picInput.addEventListener('change',function(){
      var f=picInput.files&&picInput.files[0]; if(!f) return;
      picBtn.textContent='上传中…';
      shrink(f).then(function(blob){
        return fetch('/api/image',{method:'POST',headers:{'Content-Type':'image/jpeg'},
          body:blob,cache:'no-store'}).then(function(r){return r.json()});
      }).then(function(j){
        if(!j.ok) throw new Error(j.message||'上传失败');
        hasImage=true; thumb.hidden=false; thumb.src=URL.createObjectURL(picInput.files[0]);
        picBtn.textContent='图片 '+Math.round(j.bytes/1024)+'K';
      }).catch(function(e){ hasImage=false; alert(String(e.message||e)); picBtn.textContent='图片' })
      .then(function(){ picInput.value='' });
    });
  }

  // Each provider serves its own model names; swapping the list keeps the
  // request valid instead of letting the board silently fall back to a default.
  // DeepSeek 官方 is parked for now (AI_OFFICIAL_CHAT 0 in include/Config.h):
  // the key is what /ai 的 web_search 在用，聊天通道先关着，省一次 TLS 也就省一次
  // 内存峰值。要放开只要把那个宏改成 1，再把 'deepseek' 那行加回下拉框。
  var MODELS={
    commandcode:[['deepseek/deepseek-v4.1-flash','deepseek-v4.1-flash'],
                 ['Qwen/Qwen3.8-Flash','Qwen3.8-Flash'],['z-ai/glm-5.3-flash','glm-5.3-flash'],
                 ['moonshotai/Kimi-K3','Kimi-K3'],['tencent/hy4-flash','hy4-flash'],
                 ['inclusionai/ling-3.1-flash','ling-3.1-flash'],
                 ['minimax/minimax-m3.1-flash','minimax-m3.1'],
                 ['meituan/LongCat-2.0','LongCat-2.0']]
  };

  function fillModels(keep){
    var list=MODELS[providerSel.value]||MODELS.commandcode, want=keep||modelSel.value;
    while(modelSel.firstChild) modelSel.removeChild(modelSel.firstChild);
    var hit=false;
    list.forEach(function(pair){
      var o=el('option',null,pair[1]); o.value=pair[0];
      if(pair[0]===want){ o.selected=true; hit=true; }
      modelSel.appendChild(o);
    });
    if(!hit) modelSel.value=list[0][0];
  }

  function el(tag,cls,txt){var e=document.createElement(tag);if(cls)e.className=cls;if(txt!=null)e.textContent=txt;return e;}
  function atBottom(){return main.scrollHeight-window.scrollY-window.innerHeight<120;}

  // ---- very small markdown renderer (fences, inline code, **bold**, lists) ----
  function render(text){
    var frag=document.createDocumentFragment();
    var parts=text.split(/```/);
    parts.forEach(function(part,i){
      if(i%2===1){
        var pre=el('pre'), code=el('code',null,part.replace(/^\w*\n/,''));
        pre.appendChild(code); frag.appendChild(pre); return;
      }
      part.split(/\n{2,}/).forEach(function(block){
        if(!block.trim()) return;
        var lines=block.split('\n');
        var isList=lines.every(function(l){return /^\s*([-*+]|\d+\.)\s+/.test(l);});
        if(isList){
          var ordered=/^\s*\d+\./.test(lines[0]);
          var list=el(ordered?'ol':'ul');
          lines.forEach(function(l){
            var li=el('li'); inline(l.replace(/^\s*([-*+]|\d+\.)\s+/,''),li); list.appendChild(li);
          });
          frag.appendChild(list); return;
        }
        var p=el('p'); inline(lines.join('\n'),p); frag.appendChild(p);
      });
    });
    return frag;
  }
  function inline(text,parent){
    var re=/(\*\*[^*]+\*\*|`[^`]+`)/g, last=0, m;
    while((m=re.exec(text))){
      if(m.index>last) parent.appendChild(document.createTextNode(text.slice(last,m.index)));
      var tok=m[0];
      if(tok.charAt(0)==='*'){
        parent.appendChild(el('strong',null,tok.slice(2,-2)));
      }else{
        parent.appendChild(el('code',null,tok.slice(1,-1)));
      }
      last=re.lastIndex;
    }
    if(last<text.length) parent.appendChild(document.createTextNode(text.slice(last)));
  }

  // ---- conversation ----
  function addTurn(role,text){
    if(hero&&hero.parentNode) hero.parentNode.removeChild(hero);
    var t=el('div','turn '+(role==='user'?'user':'bot'));
    t.appendChild(el('div','avatar',role==='user'?'你':'AI'));
    var body=el('div','body');
    body.appendChild(el('div','role',role==='user'?'你':'assistant'));
    var txt=el('div','text');
    if(role==='user') txt.textContent=text;
    body.appendChild(txt);
    t.appendChild(body);
    main.appendChild(t);
    return txt;
  }

  // The board takes a real transcript now (it slices it into messages and keeps
  // it in PSRAM), so hand over the last turns as JSON instead of stuffing them
  // into the prompt. Budget is in characters; CJK costs ~3 bytes each, so 6000
  // characters stays well inside the 24 KB request body the board accepts.
  function historyPayload(){
    var budget=6000, picked=[];
    for(var i=turns.length-1;i>=0;i--){
      var body=turns[i].text.replace(/\s+/g,' ').slice(0,900);
      if(body.length+8>budget) break;
      picked.unshift({role:turns[i].role==='user'?'user':'assistant',content:body});
      budget-=body.length+8;
    }
    return picked;
  }

  function setBusy(on){
    busy=on;
    sendBtn.hidden=on; stopBtn.hidden=!on;
    field.disabled=false;
  }

  function send(){
    if(busy) return;
    var text=field.value.trim();
    if(!text) return;
    var prompt=text;
    var history=historyPayload();
    turns.push({role:'user',text:text});
    addTurn('user',text);
    field.value=''; field.style.height='46px';

    var out=addTurn('bot','');
    var caret=el('span','caret');
    out.appendChild(caret);
    var thinkBox=null, thinkInner=null, buffer='', think='', toolLine=null, queueLine=null;

    ctrl=new AbortController();
    setBusy(true);

    fetch('/api/ai',{
      method:'POST',
      headers:{'Content-Type':'application/json'},
      body:JSON.stringify({prompt:prompt,model:modelSel.value,session:sid,
                           provider:providerSel.value,tools:toolsChk.checked,image:hasImage,
                           history:history}),
      signal:ctrl.signal,
      cache:'no-store'
    }).then(function(r){
      if(!r.ok||!r.body){
        return r.text().then(function(t){ throw new Error('HTTP '+r.status+' '+t.slice(0,120)); });
      }
      var reader=r.body.getReader(), dec=new TextDecoder(), tail='';
      function pump(){
        return reader.read().then(function(res){
          if(res.done){
            finish(); return;
          }
          tail+=dec.decode(res.value,{stream:true});
          var idx;
          while((idx=tail.indexOf('\n\n'))>=0){
            var raw=tail.slice(0,idx); tail=tail.slice(idx+2);
            raw.split('\n').forEach(function(line){
              if(line.indexOf('data:')!==0) return;
              var payload=line.slice(5).trim();
              if(!payload) return;
              var evt;
              try{ evt=JSON.parse(payload); }catch(e){ return; }
              if(evt.t==='think'){
                if(!thinkBox){
                  thinkBox=el('details','think'); thinkBox.open=true;
                  var s=el('summary',null,'思考过程');
                  thinkInner=el('div','inner');
                  thinkBox.appendChild(s); thinkBox.appendChild(thinkInner);
                  out.insertBefore(thinkBox,caret);
                }
                // /ai keeps the whole reasoning: it is a collapsible box and the
                // page is used one-on-one, unlike the agent's running log.
                think+=evt.d||''; thinkInner.textContent=think;
              }else if(evt.t==='text'){
                if(queueLine){ queueLine.remove(); queueLine=null; }
                buffer+=evt.d||'';
                out.textContent=''; out.appendChild(render(buffer)); out.appendChild(caret);
              }else if(evt.t==='queue'){
                // Another device is using the board: this turn waits in line.
                if(!queueLine){ queueLine=el('div','tool'); out.insertBefore(queueLine,caret); }
                queueLine.textContent=evt.d||'排队中';
              }else if(evt.t==='tool'){
                // The board ran fetch_url: show what it looked up, keep it short.
                if(!toolLine){
                  toolLine=el('div','tool');
                  out.insertBefore(toolLine,caret);
                }
                toolLine.textContent='抓取 '+String(evt.d||'').slice(0,160);
              }else if(evt.t==='err'){
                var box=el('div','err',('出错了：'+evt.d).slice(0,400));
                out.textContent=''; out.appendChild(box); out.appendChild(caret);
              }else if(evt.t==='end'){
                finish();
              }
              if(atBottom()) window.scrollTo(0,document.body.scrollHeight);
            });
          }
          return pump();
        });
      }
      return pump();
    }).catch(function(err){
      if(err&&err.name==='AbortError'){ finish(true); return; }
      out.textContent='';
      out.appendChild(el('div','err','请求失败：'+(err&&err.message?err.message:String(err))));
      setBusy(false); ctrl=null; buffer='';
    });

    function finish(aborted){
      if(caret.parentNode) caret.parentNode.removeChild(caret);
      if(thinkBox&&!think.trim()) thinkBox.remove();
      if(thinkBox&&think.trim()) thinkBox.open=false;
      if(buffer.trim()) turns.push({role:'bot',text:buffer.trim()});
      else if(!aborted&&!out.textContent.trim()) out.textContent='（没有内容返回）';
      setBusy(false); ctrl=null;
    }
  }

  sendBtn.addEventListener('click',send);
  stopBtn.addEventListener('click',function(){
    if(ctrl) ctrl.abort();
    // With tools on this is an agent run; the board needs the hint to stop
    // paying for tokens instead of just losing the socket.
    if(toolsChk.checked){
      fetch('/api/agent/stop?s='+encodeURIComponent(sid),{method:'POST',cache:'no-store'}).catch(function(){});
    }
  });
  field.addEventListener('keydown',function(e){
    if(e.key==='Enter'&&!e.shiftKey&&!e.isComposing){e.preventDefault();send();}
  });
  field.addEventListener('input',function(){
    field.style.height='auto';
    field.style.height=Math.min(150,field.scrollHeight)+'px';
  });
  document.getElementById('chips').addEventListener('click',function(e){
    var b=e.target.closest('.chip'); if(!b) return;
    field.value=b.textContent; field.focus(); send();
  });
  newBtn.addEventListener('click',function(){
    if(busy&&ctrl) ctrl.abort();
    turns=[]; main.innerHTML='';
    main.appendChild(hero);
    field.value=''; field.style.height='46px'; field.focus();
  });
  modelSel.addEventListener('change',function(){
    try{ localStorage.setItem('iflytek-ai-model',modelSel.value); }catch(e){}
  });
  providerSel.addEventListener('change',function(){
    try{ localStorage.setItem('iflytek-ai-provider',providerSel.value); }catch(e){}
    try{ localStorage.removeItem('iflytek-ai-model'); }catch(e){}
    fillModels('');
    try{ localStorage.setItem('iflytek-ai-model',modelSel.value); }catch(e){}
  });
  toolsChk.addEventListener('change',function(){
    // Default is on; only persist the "off" so a fresh browser gets web access.
    try{
      if(toolsChk.checked) localStorage.removeItem('iflytek-ai-tools');
      else localStorage.setItem('iflytek-ai-tools','0');
    }catch(e){}
  });
  try{
    var savedProvider=localStorage.getItem('iflytek-ai-provider');
    if(savedProvider){
      for(var p=0;p<providerSel.options.length;p++){
        if(providerSel.options[p].value===savedProvider){ providerSel.value=savedProvider; break; }
      }
    }
    // A stored model from the parked DeepSeek provider would not exist in the
    // Command Code list, so fillModels() falls back to the first entry itself.
    fillModels(localStorage.getItem('iflytek-ai-model')||'');
    if(localStorage.getItem('iflytek-ai-tools')==='0') toolsChk.checked=false;
  }catch(e){ fillModels(''); }
  field.focus();
  // Deep link: /ai?ask=<question> asks straight away (handy for demo links).
  try{
    var ask=new URLSearchParams(location.search).get('ask');
    if(ask&&ask.trim()){ field.value=ask.trim(); send(); }
  }catch(e){}
})();
</script>
</body></html>
)HTML";

}  // namespace

String AiPage::icon() {
  return String(F(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 32 32\"><rect width=\"32\" "
      "height=\"32\" rx=\"8\" fill=\"#0b0f14\"/><path d=\"M16 6l2.6 6.2 6.4.6-4.8 4.4 1.4 6.6-5.6-3.4-5.6 "
      "3.4 1.4-6.6-4.8-4.4 6.4-.6z\" fill=\"none\" stroke=\"#4dd6c1\" stroke-width=\"1.8\" "
      "stroke-linejoin=\"round\"/><circle cx=\"16\" cy=\"16\" r=\"2\" fill=\"#ffb74d\"/></svg>"));
}

String AiPage::html(const String& apIp, const String& apSsid) {
  String page(kAiTemplate);
  page.replace("@@HOST@@", PortalPages::escape(apSsid.length() ? apSsid : String("IFLYTEK-DEMO")));
  // No @@MODEL@@ left in the markup: the picker is filled by script now, one
  // list per provider. Kept as a no-op replacement in case an older asset cached.
  page.replace("@@MODEL@@", PortalPages::escape(String(AI_MODEL_DEFAULT)));
  page.replace("@@IP@@", apIp);
  page.replace("@@SITE@@", SITE_ORIGIN);
  return page;
}
