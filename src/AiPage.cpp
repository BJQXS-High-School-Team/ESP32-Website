#include "AiPage.h"

#include "Config.h"
#include "PortalPages.h"
#include "UiKit.h"

namespace {

// Model ids verified against the key in Config.h (the free tier rejects a few
// of the newer ones with MODEL_NOT_IN_PLAN). Keep the list short: every entry is
// also validated on the board before the request leaves the chip.
const char kAiTemplate[] = R"HTML(<!doctype html>
<html lang="zh"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="theme-color" content="#0d1016">
<title>AI 对话 · ESP32 工作空间</title>
<link rel="icon" href="/favicon.svg" type="image/svg+xml">
@@UIHEAD@@
<style>
:root{
  /* 颜色来自 /ui.css 的 tokens（深浅主题都在那里切换）；这里只补这页自己用到的别名。 */
  --panel:var(--surface); --panel-2:var(--surface-2);
  --blue:var(--accent); --cyan:var(--accent); --amber:var(--warn);
}
*{box-sizing:border-box}
html,body{height:100%}
body{margin:0;background:var(--bg)}
.meta{font-size:11px;color:var(--dim);margin-top:1px}
select,.btn{font:inherit;font-size:12px;color:var(--text);background:var(--panel);
  border:1px solid var(--line);border-radius:999px;padding:7px 12px;cursor:pointer;outline:none}
select{max-width:190px;appearance:none;background-image:none}
select:focus,.btn:focus-visible{border-color:var(--accent);box-shadow:0 0 0 3px color-mix(in srgb, var(--accent) 16%, transparent)}
a.btn{text-decoration:none;display:inline-flex;align-items:center}
.btn{white-space:nowrap}
main{flex:1;padding:20px 16px 12px;display:flex;flex-direction:column;gap:18px}
.hero{margin:6vh auto 14px;margin:clamp(12px,6dvh,68px) auto 14px;text-align:center;max-width:560px}
.hero h2{margin:0 0 8px;font-size:24px;font-size:clamp(22px,3vw,34px);letter-spacing:-.035em}
.hero p{margin:0;color:var(--dim);font-size:13px}
.chips{display:flex;flex-wrap:wrap;gap:8px;justify-content:center;margin-top:16px}
.chip{border:1px solid var(--line);background:var(--panel-2);color:var(--text);font-size:13px;
  padding:9px 14px;border-radius:999px;cursor:pointer;transition:border-color .15s,transform .1s}
.chip:hover{border-color:var(--accent);transform:translateY(-1px)}
/* 矮视口（把笔记本窗口压扁、或者手机的横屏）里，四个建议按钮原来会被
   sticky 的输入区挤到折叠线以下 —— 量到的高度还是 41 px，只是看不见。
   这里把那几块让出来的间距收掉，而不是把按钮删掉。 */
@media (max-height:640px){
  main{padding:8px 16px 8px;gap:10px}
  /* 工具栏在矮视口里换行会把空态整个顶下去：一条横向滚动的行比两行更省。
     选择器都带 id/父类：kit 的 /ui.css 在页面自己的 <style> 之后加载，
     同优先级的 .chip 会被它盖掉（这就是第一版看起来完全没生效的原因）。 */
  .ap .toolbar{flex-wrap:nowrap;overflow-x:auto;scrollbar-width:none;
    /* 右侧留一道渐隐：不然"新对话"被硬切一半，看起来像坏了而不是可以划 */
    mask-image:linear-gradient(to right,#000 90%,transparent);
    -webkit-mask-image:linear-gradient(to right,#000 90%,transparent)}
  .ap .toolbar::-webkit-scrollbar{display:none}
  .ap .toolbar>*{flex:0 0 auto}
  .ap .tb-title{display:none}
  .ap #sessionsBtn,.ap #new{order:-1}
  .ap .toolbar select{max-width:128px}
  .ap footer .hint{display:none}
  #aiMain .hero{margin:0 auto}
  #aiMain .hero h2{font-size:18px;margin-bottom:4px}
  #aiMain .hero p{font-size:12px;line-height:1.35;display:-webkit-box;-webkit-line-clamp:1;
    -webkit-box-orient:vertical;overflow:hidden}
  #aiMain .chips{margin-top:10px;gap:6px}
  #aiMain .chip{padding:7px 11px;font-size:12px}
  .ap footer .hint{margin-top:6px;font-size:10px;line-height:1.35}
  .ap footer{padding-top:8px}
}
.turn{display:flex;gap:12px}
.turn .avatar{width:28px;height:28px;border-radius:9px;flex:0 0 auto;display:grid;place-items:center;
  font-size:11px;font-weight:700;margin-top:2px}
.turn.user .avatar{background:var(--line);color:var(--text)}
.turn.bot .avatar{background:linear-gradient(135deg,var(--blue),var(--cyan));color:#04121f}
.body{min-width:0;flex:1}
.role{font-size:11px;color:var(--dim);letter-spacing:.08em;text-transform:uppercase;margin-bottom:4px}
.user .text{background:var(--panel);border:1px solid var(--line);border-radius:13px;padding:10px 14px;
  white-space:pre-wrap;overflow-wrap:anywhere}
.bot .text{overflow-wrap:anywhere}
.bot .text p{margin:0 0 10px}
.bot .text p:last-child{margin-bottom:0}
.bot .text pre{background:var(--bg);border:1px solid var(--line);border-radius:11px;padding:11px 13px;
  overflow-x:auto;font-size:13px;line-height:1.55;margin:0 0 10px}
.bot .text code{font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;font-size:13px}
.bot .text :not(pre)>code{background:var(--surface-2);border:1px solid var(--line);border-radius:6px;padding:1px 5px}
.bot .text ul,.bot .text ol{margin:0 0 10px;padding-left:20px}
.bot .text li{margin:2px 0}
.bot .text strong{color:var(--text)}
.bot .text .h1,.bot .text .h2,.bot .text .h3,.bot .text .h4{font-weight:600;color:var(--text);margin:12px 0 6px}
.bot .text .h1{font-size:17px}
.bot .text .h2{font-size:16px}
.think{border:1px solid var(--line);background:var(--panel-2);border-radius:11px;margin-bottom:10px;font-size:13px}
.think summary{cursor:pointer;padding:8px 12px;color:var(--dim);list-style:none;display:flex;align-items:center;gap:8px}
.think summary::-webkit-details-marker{display:none}
.think summary::before{content:"▸";color:var(--amber);font-size:11px}
.think[open] summary::before{content:"▾"}
.think .inner{padding:0 12px 10px;color:var(--dim);white-space:pre-wrap;overflow-wrap:anywhere;
  border-top:1px dashed var(--line);margin-top:2px;padding-top:8px}
.caret{display:inline-block;width:7px;height:15px;background:var(--cyan);border-radius:2px;
  vertical-align:-2px;animation:blink 1s steps(2) infinite;margin-left:2px}
@keyframes blink{0%,49%{opacity:1}50%,100%{opacity:0}}
.err{border:1px solid var(--line);background:var(--surface-2);color:var(--bad);border-radius:11px;padding:10px 13px;font-size:13px}
.tool{font-size:12px;color:var(--dim);border-left:2px solid var(--cyan);padding:2px 0 2px 9px;
  margin-bottom:8px;overflow-wrap:anywhere;font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace}
.toggle{display:inline-flex;align-items:center;gap:6px;font-size:12px;color:var(--dim);
  border:1px solid var(--line);background:var(--panel);border-radius:9px;padding:6px 9px;cursor:pointer;
  white-space:nowrap}
.toggle input{accent-color:var(--cyan);margin:0}
.btn.pic{position:relative;white-space:nowrap}
.pics{display:flex;gap:6px;align-items:center;flex-wrap:wrap}
.pics .p{position:relative;line-height:0}
.pics img{height:26px;width:26px;object-fit:cover;border-radius:6px;border:1px solid var(--line)}
.pics .x{position:absolute;top:-5px;right:-5px;width:14px;height:14px;border:0;border-radius:50%;background:var(--bad);color:#fff;font:9px/14px var(--sans);padding:0;cursor:pointer}
header select{max-width:132px}
.ap footer{position:sticky;bottom:0;z-index:5;background:var(--surface);border:1px solid var(--line);
  border-radius:12px;padding:10px 12px calc(10px + env(safe-area-inset-bottom))}
.composer{max-width:820px;margin:0 auto;display:flex;gap:8px;align-items:flex-end}
textarea{flex:1;min-width:0;resize:none;min-height:46px;max-height:150px;padding:12px 14px;border-radius:10px;
  border:1px solid var(--line);background:var(--panel-2);color:var(--text);font:inherit;line-height:1.5;outline:none}
textarea:focus{border-color:var(--accent);box-shadow:0 0 0 3px color-mix(in srgb, var(--accent) 15%, transparent)}
button.primary,button.stop{border:0;border-radius:14px;min-width:66px;padding:0 16px;height:46px;font:inherit;
  font-weight:600;cursor:pointer;transition:filter .15s,transform .1s}
button.primary{background:var(--accent);color:var(--accent-ink)}
button.stop{background:var(--surface-2);color:var(--bad);border:1px solid var(--line)}
button.primary:hover{filter:brightness(1.08)}
button.primary:disabled{opacity:.45;cursor:not-allowed;filter:none}
.hint{max-width:820px;margin:8px auto 0;padding:0 10px;font-size:11px;line-height:1.45;
  color:var(--dim);text-align:center;text-wrap:pretty}
/* 会话抽屉：板子上存着的对话。它是固定定位的，因为它盖住正文而不是挤走正文——
   手机上少一列比让两个区域一起变窄要好用。 */
.drawer{position:fixed;top:0;bottom:0;left:0;right:auto;width:340px;max-width:88vw;z-index:20;display:flex;
  flex-direction:column;background:var(--panel-2);border-right:1px solid var(--line);
  box-shadow:0 0 40px rgba(0,0,0,.55)}
.drawer[hidden]{display:none}
.drawer-head{display:flex;gap:8px;align-items:center;padding:12px;border-bottom:1px solid var(--line)}
.drawer-head strong{font-size:13px;letter-spacing:.06em;white-space:nowrap}
.drawer-head input{flex:1;min-width:0;font:inherit;font-size:12px;background:var(--panel);
  color:var(--text);border:1px solid var(--line);border-radius:9px;padding:7px 9px;outline:none}
.slist>*{flex-shrink:0}
.slist{min-height:0;overscroll-behavior:contain;flex:1;overflow:auto;padding:8px;display:flex;flex-direction:column;gap:6px}
.srow{border:1px solid var(--line);background:var(--panel);border-radius:11px;padding:9px 11px}
.srow.on{border-color:var(--cyan)}
.srow .t{font-size:13px;overflow-wrap:anywhere;cursor:pointer}
.srow .m{font-size:11px;color:var(--dim);margin-top:2px;display:flex;gap:8px;flex-wrap:wrap;align-items:center}
.srow .acts{margin-top:7px;display:flex;gap:6px;flex-wrap:wrap}
.srow .acts button{font:inherit;font-size:11px;padding:3px 9px;border-radius:8px;cursor:pointer;
  background:var(--panel-2);border:1px solid var(--line);color:var(--dim)}
.srow .acts button:hover{color:var(--text);border-color:var(--accent)}
.badge{font-size:10px;border:1px solid var(--line);border-radius:6px;padding:0 5px;color:var(--cyan)}
.drawer-foot{padding:10px 12px;border-top:1px solid var(--line);font-size:11px;color:var(--dim)}
@media(max-width:560px){
  select{max-width:132px}
  .hero h2{font-size:19px}
}
input[type=checkbox],input[type=radio]{width:24px;height:24px;min-width:24px;padding:0;margin:0}select{min-height:26px}.ap{width:100%;max-width:940px;margin:0 auto;display:flex;flex-direction:column;gap:14px}
.ap #aiMain{min-width:0}
.ap .toolbar select{min-height:36px}
html[data-embedded] .ap{min-height:calc(100vh - 48px);min-height:calc(100dvh - 48px)}
html[data-embedded] .ap #aiMain{flex:1}
@media(max-width:640px){html[data-embedded] .ap{min-height:calc(100vh - 44px);min-height:calc(100dvh - 44px)}}
.toolbar{display:flex;flex-wrap:wrap;align-items:center;gap:8px;padding:10px 12px;
  border:1px solid var(--line);border-radius:var(--r);background:var(--panel)}
.tb-title{display:flex;flex-direction:column;gap:2px;margin-right:auto;min-width:150px}
.tb-title h2{margin:0;font-size:15px;font-weight:600;letter-spacing:.01em}
html.pad-gap .think summary > *:not(:last-child),html.pad-gap .composer > *:not(:last-child),html.pad-gap .drawer-head > *:not(:last-child),html.pad-gap .srow .m > *:not(:last-child){margin-right:8px}
html.pad-gap .turn > *:not(:last-child){margin-right:12px}
html.pad-gap .toggle > *:not(:last-child),html.pad-gap .pics > *:not(:last-child),html.pad-gap .srow .acts > *:not(:last-child){margin-right:6px}
html.pad-gap #aiMain > .turn:not(:last-child){margin-bottom:14px}
html.pad-gap .ap > *:not(:last-child){margin-bottom:14px}
html.pad-gap .slist > *:not(:last-child){margin-bottom:6px}
html.pad-gap .tb-title > *:not(:last-child){margin-bottom:2px}
</style>
</head>
<body>
@@SHELL@@
<div class="ap">
  <div class="toolbar" role="group" aria-label="对话设置">
    <div class="tb-title">
      <h2>对话设置</h2>
    </div>
    <select id="provider" title="AI 通道">
      <option value="commandcode">Command Code</option>
    </select>
    <select id="model" title="模型">
      <option value="deepseek/deepseek-v4.1-flash">deepseek-v4.1-flash</option>
    </select>
    <label class="toggle"><input type="checkbox" id="openUi" checked> OpenUI</label>
    <label class="toggle" id="toolsBox" title="允许 AI 抓取网页">
      <input type="checkbox" id="tools" checked> 联网抓取
    </label>
    <label class="btn pic" id="picBtn" title="发图片给模型看，一次最多 4 张，板子会先缩到 768 像素再传">图片
      <input type="file" id="pic" accept="image/*" multiple hidden>
    </label>
    <div class="pics" id="pics"></div>
    <button class="btn" id="deskOpen" type="button">工作区</button>
    <button class="btn" id="new" title="开一个新对话">新对话</button>
    <button class="btn" id="sessionsBtn" title="这台板子上存着的对话">会话</button>
  </div>

  <div class="drawer" id="drawer" hidden>
    <div class="drawer-head">
      <strong>会话</strong>
      <input id="sessQ" placeholder="搜索标题">
      <button class="btn" id="sessClose">关</button>
    </div>
    <div class="slist" id="sessList"></div>
    <div class="drawer-foot" id="sessNote">对话存在板子的 LittleFS 上，换手机、换浏览器、断电重启都还在。</div>
  </div>

  <div id="aiMain">
    <div class="hero" id="hero">
      <h2>今天想聊什么？</h2>
      <p>输入一个问题，或从下面的示例开始。</p>
      <div class="chips" id="chips">
        <button class="chip">帮我理解二次函数的图像</button>
        <button class="chip">用 HTML 画一条正弦曲线</button>
        <button class="chip">ESP32-S3 和 ESP32-C3 的主要区别？</button>
        <button class="chip">给我三个周末能做完的硬件小项目</button>
      </div>
    </div>
  </div>

  <footer>
    <div class="composer">
      <textarea id="text" rows="1" aria-label="对话内容" placeholder="输入消息"></textarea>
      <button class="primary" id="send">发送</button>
      <button class="stop" id="stop" hidden>停止</button>
    </div>
    <div class="hint">回复由所选通道生成；勾上「联网抓取」时，板子会先用 DeepSeek 搜索接口找页面（web_search），需要正文再抓一页（fetch_url），然后才回答。控制器断开连接即中止。</div>
  </footer>
</div>

<script src="/ui.js"></script>
<script>
(function(){
  var main=document.getElementById('aiMain'), hero=document.getElementById('hero'),
      form=null, field=document.getElementById('text'), sendBtn=document.getElementById('send'),
      stopBtn=document.getElementById('stop'), modelSel=document.getElementById('model'),
      providerSel=document.getElementById('provider'), toolsChk=document.getElementById('tools'), uiToggle=document.getElementById('openUi'),
      newBtn=document.getElementById('new');
  // One id per tab: pressing 停止 here must not cancel somebody else's run.
  var sid=(function(){try{var v=sessionStorage.getItem('ai-sid');
    if(!v){v='a'+Math.random().toString(36).slice(2,10);sessionStorage.setItem('ai-sid',v)}
    return v}catch(e){return 'main'}})();
  var stopHandle=sid;
  var busy=false, ctrl=null, turns=[];   // turns: {role:'user'|'bot', text:'...'}
  // The thread id the BOARD assigned, or '' when this tab has not sent anything
  // yet. It lives in sessionStorage rather than localStorage so a second tab on
  // the same phone starts its own thread instead of appending to this one.
  var sessionId=(function(){try{return sessionStorage.getItem('ai-session')||''}catch(e){return ''}})();
  var drawer=document.getElementById('drawer'), sessList=document.getElementById('sessList'),
      sessQ=document.getElementById('sessQ'), sessNote=document.getElementById('sessNote');
  var picInput=document.getElementById('pic'), picBtn=document.getElementById('picBtn'),
      picsBox=document.getElementById('pics');
  // Uploaded pictures, in the order the board gave them ids: {id:'img1',url:'blob:...'}.
  // The id is the slot's for life, so a × on the first thumbnail cannot shift the
  // second one's name out from under the board.
  var pics=[];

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
  function renderPics(){
    picsBox.innerHTML='';
    pics.forEach(function(p){
      var wrap=document.createElement('span'); wrap.className='p';
      var im=document.createElement('img'); im.src=p.url; im.alt=p.id;
      var x=document.createElement('button'); x.type='button'; x.className='x'; x.textContent='×';
      x.title='去掉这张';
      x.onclick=function(){ dropPic(p.id) };
      wrap.appendChild(im); wrap.appendChild(x); picsBox.appendChild(wrap);
    });
    picBtn.textContent=pics.length?('图片 '+pics.length):'图片';
  }
  function forgetPic(id){
    for(var i=0;i<pics.length;i++){
      if(pics[i].id===id){ URL.revokeObjectURL(pics[i].url); pics.splice(i,1); break }
    }
    renderPics();
  }
  // The board is the one that has to forget it: dropping only the blob here would
  // leave a picture the next question still sends.
  function dropPic(id){
    fetch('/api/image?id='+encodeURIComponent(id),{method:'DELETE',cache:'no-store'})
      .catch(function(){}).then(function(){ forgetPic(id) });
  }
  function clearPics(){
    fetch('/api/image',{method:'DELETE',cache:'no-store'}).catch(function(){});
    pics.forEach(function(p){ URL.revokeObjectURL(p.url) });
    pics=[]; renderPics();
  }
  if(picInput){
    picInput.addEventListener('change',function(){
      var files=Array.prototype.slice.call(picInput.files||[]);
      picInput.value='';
      if(!files.length) return;
      picBtn.textContent='上传中…';
      // One at a time: the portal has a single socket and four parallel POSTs
      // would just take turns, with a harder-to-read failure when one loses.
      files.reduce(function(chain,f){
        return chain.then(function(){
          return shrink(f).then(function(blob){
            return fetch('/api/image',{method:'POST',headers:{'Content-Type':'image/jpeg'},
                                       body:blob,cache:'no-store'})
              .then(function(r){ return r.json() })
              .then(function(j){
                if(!j.ok) throw new Error(j.message||'上传失败');
                pics.push({id:j.id,url:URL.createObjectURL(f)});
                renderPics();
              });
          });
        });
      },Promise.resolve()).catch(function(e){ alert(String(e.message||e)) })
        .then(function(){ renderPics() });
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
  function atBottom(){return document.documentElement.scrollHeight-window.scrollY-window.innerHeight<80;}

  var desk=window.UIPage&&window.UIPage.workspace(document.getElementById('deskOpen'),function(){return sessionId;},sendText);
  function render(text,streaming){return window.UIPage?window.UIPage.markdown(text,uiToggle.checked?mountUi:null,streaming,desk):document.createTextNode(text);}
  window.AiMarkdown=function(box,text){box.appendChild(render(text));return box;};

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

  // The board takes a real transcript now (Phase 3.2), so the page no longer
  // ships its own: the request names a session and the board replays the stored
  // turns into the prompt. Shipping both would send the same conversation twice
  // and let the two copies drift.

  try{uiToggle.checked=localStorage.getItem('desk-openui')!=='0'}catch(e){}
  uiToggle.onchange=function(){try{localStorage.setItem('desk-openui',this.checked?'1':'0')}catch(e){}};
  function setBusy(on){
    uiToggle.disabled=on;
    busy=on;
    sendBtn.hidden=on; stopBtn.hidden=!on;
    field.disabled=false;
  }

  function send(){
    if(busy) return;
    var text=field.value.trim();
    if(!text) return;
    field.value=''; field.style.height='46px';
    sendText(text);
  }

  // 4.4: a rendered panel is live. Its controls keep state, its `when` follows
  // that state, and an action comes back to the Agent as the next message —
  // a button in an answer that does nothing is worse than a bullet list.
  // The plumbing lives in /ui.js (`UIPage.mount`), shared with /agent: one copy
  // per page is how the two pages drifted apart in the first place.
  function mountUi(box,body,streaming){
    return window.UIPage.mount(box,body,{streaming:streaming,session:sessionId||sid||'',send:sendText});
  }

  function sendText(text){
    if(busy||!text) return;
    loadGeneration++;
    var prompt=text;
    turns.push({role:'user',text:text});
    addTurn('user',text);

    var out=addTurn('bot','');
    var answer=el('div'), frame=0;
    var caret=el('span','caret');
    out.appendChild(answer);out.appendChild(caret);
    function paintAnswer(streaming){
      frame=0;
      if(ctrl!==request)return;
      var follow=atBottom();
      if(window.UIPage)window.UIPage.paintAnswer(answer,buffer,streaming,render,uiToggle.checked?mountUi:null,desk);else answer.textContent=buffer;
      if(follow)window.scrollTo(0,document.body.scrollHeight);
    }
    var thinkBox=null, thinkInner=null, buffer='', think='', toolLine=null, queueLine=null;

    var request=ctrl=new AbortController(),finished=false;
    var watchdog=setTimeout(function(){request.abort();},180000);
    setBusy(true);

    stopHandle=sessionId||sid;
    fetch('/api/ai',{
      method:'POST',
      headers:{'Content-Type':'application/json'},
      body:JSON.stringify({prompt:prompt,model:modelSel.value,session:stopHandle,
                           provider:providerSel.value,tools:toolsChk.checked,markdownOnly:!uiToggle.checked,image:pics.length>0,workspaceOwner:desk?desk.owner():'',workspaceContext:desk?desk.context():''}),
      signal:ctrl.signal,
      cache:'no-store'
    }).then(function(r){
      if(!r.ok||!r.body){
        return r.text().then(function(t){ throw new Error('HTTP '+r.status+' '+t.slice(0,120)); });
      }
      var reader=r.body.getReader(), dec=new TextDecoder(), tail='';
      function pump(){
        return reader.read().then(function(res){
          if(finished||ctrl!==request){reader.cancel().catch(function(){});return;}
          clearTimeout(watchdog);
          watchdog=setTimeout(function(){request.abort();},90000);
          if(res.done){
            finish(); return;
          }
          tail+=dec.decode(res.value,{stream:true});
          var idx;
          while((idx=tail.indexOf('\n\n'))>=0){
            var raw=tail.slice(0,idx); tail=tail.slice(idx+2);
            raw.split('\n').forEach(function(line){
              if(finished)return;
              if(line.indexOf('data:')!==0) return;
              var payload=line.slice(5).trim();
              if(!payload) return;
              var evt;
              try{ evt=JSON.parse(payload); }catch(e){ return; }
              if(evt.t==='think'){                if(!thinkBox){
                  thinkBox=el('details','think'); thinkBox.open=true;
                  var s=el('summary',null,'思考过程');
                  thinkInner=el('div','inner');
                  thinkBox.appendChild(s); thinkBox.appendChild(thinkInner);
                  out.insertBefore(thinkBox,caret);
                }
                // /ai keeps the whole reasoning: it is a collapsible box and the
                // page is used one-on-one, unlike the agent's running log.
                think+=evt.d||''; thinkInner.textContent=think;
              }else if(evt.t==='sess'){
                // The board names the thread. Kept so a reload reopens it and so
                // the drawer can mark which one is open.
                sessionId=evt.d||''; if(desk)desk.switched(true);
                try{ sessionStorage.setItem('ai-session',sessionId); }catch(e){}
              }else if(evt.t==='text'){
                if(queueLine){ queueLine.remove(); queueLine=null; }
                buffer+=evt.d||'';
                if(!frame)frame=setTimeout(function(){paintAnswer(true);},125);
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

            });
          }
          if(finished){reader.cancel().catch(function(){});return;}
          return pump();
        });
      }
      return pump();
    }).catch(function(err){
      clearTimeout(watchdog);
      if(ctrl!==request||finished)return;
      if(err&&err.name==='AbortError'){ finish(true); return; }
      out.textContent='';
      out.appendChild(el('div','err','请求失败：'+(err&&err.message?err.message:String(err))));
      setBusy(false); ctrl=null; buffer='';
    });

    function finish(aborted){
      clearTimeout(watchdog);
      clearTimeout(frame);
      if(finished||ctrl!==request)return;
      finished=true;
      if(buffer)paintAnswer(false);
      if(caret.parentNode) caret.parentNode.removeChild(caret);
      if(thinkBox&&!think.trim()) thinkBox.remove();
      if(thinkBox&&think.trim()) thinkBox.open=false;
      if(buffer.trim()) turns.push({role:'bot',text:buffer.trim()});
      else if(!aborted&&!out.textContent.trim()) out.textContent='（没有内容返回）';
      setBusy(false); ctrl=null;
      // A finished turn has already had its pictures read by the board; keeping
      // them would attach them to the next question too. Aborted turns keep them,
      // because the request may never have gone out.
      if(!aborted&&pics.length) clearPics();
    }
  }

  sendBtn.addEventListener('click',send);
  stopBtn.addEventListener('click',function(){
    if(ctrl) ctrl.abort();
    // With tools on this is an agent run; the board needs the hint to stop
    // paying for tokens instead of just losing the socket.
    if(toolsChk.checked){
      fetch('/api/agent/stop?s='+encodeURIComponent(stopHandle),{method:'POST',cache:'no-store'}).catch(function(){});
    }
  });

  // ---- 会话抽屉 (Phase 3.2) ----
  // Everything here reads from the board: the list, the turns, the actions. The
  // page holds no copy, so two tabs cannot disagree about what a thread says.
  function sessApi(method,url,payload,signal){
    var controller=new AbortController();
    if(signal)signal.addEventListener('abort',function(){controller.abort();},{once:true});
    var timer=setTimeout(function(){controller.abort();},12000);
    var opts={signal:controller.signal,method:method,cache:'no-store',credentials:'same-origin'};
    if(payload!==undefined){
      opts.headers={'Content-Type':'application/json'};
      opts.body=JSON.stringify(payload);
    }
    return fetch(url,opts).then(function(r){
      return r.text().then(function(t){
        var d=null;
        try{ d=JSON.parse(t); }catch(e){}
        if(!r.ok||!d||d.ok===false) throw new Error((d&&d.message)||('设备回了 HTTP '+r.status));
        return d;
      });
    }).finally(function(){clearTimeout(timer);});
  }

  function say(text){
    sessNote.textContent=text;
  }

  function sessRow(s){
    var row=el('div','srow'+(s.id===sessionId?' on':''));
    var title=el('div','t',s.title||'(无标题)');
    title.addEventListener('click',function(){ openSess(s.id); });
    row.appendChild(title);
    var meta=el('div','m');
    meta.appendChild(el('span',null,new Date((s.updated||0)*1000).toLocaleString()));
    meta.appendChild(el('span',null,s.turns+' 轮'));
    if(s.branch) meta.appendChild(el('span','badge','分支'));
    if(s.archive) meta.appendChild(el('span','badge','归档'));
    row.appendChild(meta);
    var acts=el('div','acts');
    function act(label,fn,confirmText){
      var b=el('button',null,label);
      b.addEventListener('click',function(e){
        e.stopPropagation();
        if(confirmText&&!window.confirm(confirmText)) return;
        fn();
      });
      acts.appendChild(b);
    }
    act('打开',function(){ openSess(s.id); });
    act('分支',function(){
      var at=window.prompt('从第几轮分支（总共 '+s.turns+' 轮，留空=全部）',String(s.turns));
      if(at===null) return;
      sessApi('PUT','/api/sessions?action=branch&id='+encodeURIComponent(s.id)+'&at='+
              encodeURIComponent(at.trim()||s.turns)).then(function(d){
        say('已开分支');
        loadSessions();
        openSess(d.id);
      }).catch(function(e){ say(e.message); });
    });
    act('改名',function(){
      var name=window.prompt('新标题',s.title||'');
      if(name===null) return;
      sessApi('PUT','/api/sessions?action=rename&id='+encodeURIComponent(s.id),{title:name})
        .then(function(){ say('标题已改'); loadSessions(); })
        .catch(function(e){ say(e.message); });
    });
    act(s.archive?'取消归档':'归档',function(){
      sessApi('PUT','/api/sessions?action='+(s.archive?'unarchive':'archive')+
              '&id='+encodeURIComponent(s.id))
        .then(function(){ loadSessions(); }).catch(function(e){ say(e.message); });
    });
    act('删除',function(){
      sessApi('DELETE','/api/sessions?id='+encodeURIComponent(s.id)+'&sweep=1')
        .then(function(next){
          if(s.id===sessionId){ sessionId=''; if(desk)desk.switched(); try{ sessionStorage.removeItem('ai-session'); }catch(e){} }
          say('删掉了 '+next.removed+' 个会话');
          loadSessions();
        }).catch(function(e){ say(e.message); });
    },'删除这个会话（含它的分支）？');
    row.appendChild(acts);
    return row;
  }

  var search;
  function loadSessions(){
    if(search)search.abort();
    var current=search=new AbortController();
    var q=sessQ.value.trim();
    sessApi('GET','/api/sessions'+(q?'?q='+encodeURIComponent(q):''),undefined,current.signal)
      .then(function(d){
        if(current.signal.aborted)return;
        sessList.innerHTML='';
        if(!d.count){ sessList.appendChild(el('div','m','还没有存下来的对话。')); }
        (d.sessions||[]).forEach(function(s){ sessList.appendChild(sessRow(s)); });
        say(d.persistent?'会话存在 LittleFS 上，重启也在。':'这一版没有文件系统，会话只在本次开机内有效。');
      })
      .catch(function(e){ if(!current.signal.aborted)say(e.message); });
  }

  var loadGeneration=0;
  function cancelTurn(){
    if(ctrl){ctrl.abort();ctrl=null;setBusy(false);}
  }
  function openSess(id){
    var generation=++loadGeneration;
    sessApi('GET','/api/sessions/turns?id='+encodeURIComponent(id)).then(function(d){
      if(generation!==loadGeneration)return;
      cancelTurn();
      sessionId=id; if(desk)desk.switched();
      try{ sessionStorage.setItem('ai-session',id); }catch(e){}
      turns=[]; main.innerHTML=''; main.appendChild(hero);
      var history=d.turns||[],offset=0;
      function batch(){
        if(generation!==loadGeneration||sessionId!==id||busy)return;
        history.slice(offset,offset+8).forEach(function(t){
        var out=addTurn(t.role==='user'?'user':'bot',t.role==='user'?t.text:'');
        if(t.role!=='user'){
          out.textContent='';
          out.appendChild(render(t.text||''));
        }
        turns.push({role:t.role==='user'?'user':'bot',text:t.text||''});
      });
        offset+=8;
        if(offset<history.length){requestAnimationFrame(batch);return;}
        drawer.hidden=true;
        window.scrollTo(0,document.body.scrollHeight);
      }
      batch();
      if(d.truncated) say('这个会话太长，早期的轮次已经被丢掉了（保留最近的部分）。');
    }).catch(function(e){
      if(generation!==loadGeneration)return;
      // A stored id that the board no longer has (another account, wiped flash):
      // forget it instead of retrying against a thread that is not there.
      sessionId=''; if(desk)desk.switched();
      try{ sessionStorage.removeItem('ai-session'); }catch(e2){}
      say(e.message);
    });
  }

  document.getElementById('sessionsBtn').addEventListener('click',function(){
    drawer.hidden=false;
    loadSessions();
  });
  document.getElementById('sessClose').addEventListener('click',function(){ drawer.hidden=true; });
  window.addEventListener('workspace:suspend',function(){drawer.hidden=true;sessQ.blur();});
  var searchTimer;
  sessQ.addEventListener('input',function(){
    clearTimeout(searchTimer);
    if(search)search.abort();
    searchTimer=setTimeout(loadSessions,250);
  });
  var composing=false;field.addEventListener('compositionstart',function(){composing=true});field.addEventListener('compositionend',function(){composing=false});field.addEventListener('keydown',function(e){
    if(e.key==='Enter'&&!e.shiftKey&&!composing&&!e.isComposing&&e.keyCode!==229){e.preventDefault();send();}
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
    loadGeneration++;cancelTurn();
    turns=[]; main.innerHTML='';
    main.appendChild(hero);
    // Rotate the fallback handle even if the persistent store is unavailable.
    sid='a'+Math.random().toString(36).slice(2,12);
    try{sessionStorage.setItem('ai-sid',sid);}catch(e){}
    // Forgetting the id is what makes the next send a NEW thread: the board
    // creates one and names it in the `sess` frame.
    sessionId=''; if(desk)desk.switched();
    try{ sessionStorage.removeItem('ai-session'); }catch(e){}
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
  if(!document.documentElement.dataset.embedded) field.focus();
  window.addEventListener('message',function(e){
    if(!document.documentElement.dataset.embedded||e.source!==window.parent||e.origin!==location.origin||
       !e.data||e.data.type!=='esp32:ai-draft'||typeof e.data.text!=='string'||
       !e.data.text.trim()||e.data.text.length>4000)return;
    var text=e.data.text, combined=field.value.trim()?field.value+'\n'+text:text;
    if(field.maxLength>0&&combined.length>field.maxLength)return;
    field.value=combined;
    field.dispatchEvent(new Event('input',{bubbles:true}));
    field.focus();
    e.source.postMessage({type:'esp32:ai-draft-ready',text:text},location.origin);
  });
  // Deep link first: /ai?ask=<question> asks straight away (handy for demo
  // links), and it must not fight the stored thread for the transcript area.
  var asked=false;
  try{
    var ask=new URLSearchParams(location.search).get('ask');
    if(ask&&ask.trim()){ asked=true; field.value=ask.trim(); send(); }
  }catch(e){}
  // Otherwise reopening this tab shows the conversation it was having, which is
  // the point of moving the transcript off the browser.
  if(!asked&&sessionId) openSess(sessionId);
})();
</script>
</main></div></div>
<script src="/shell.js?v=3"></script>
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
  page.replace("@@UIHEAD@@", UiKit::head());
  page.replace("@@SHELL@@", UiKit::shell("/ai", "AI 对话", ""));
  page.replace("@@HOST@@", PortalPages::escape(apSsid.length() ? apSsid : String("IFLYTEK-DEMO")));
  // No @@MODEL@@ left in the markup: the picker is filled by script now, one
  // list per provider. Kept as a no-op replacement in case an older asset cached.
  page.replace("@@MODEL@@", PortalPages::escape(String(AI_MODEL_DEFAULT)));
  page.replace("@@IP@@", apIp);
  page.replace("@@SITE@@", SITE_ORIGIN);
  return page;
}
