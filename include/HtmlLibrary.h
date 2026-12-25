#pragma once
// The parent alone has credentials. A sandbox receives source, never a token.
inline constexpr char htmlLibrary[]=R"LIB(
<details id="library" class="card" style="margin-bottom:12px">
<summary style="cursor:pointer;line-height:40px">单文件 HTML 应用 · 2 MiB</summary>
<div class="row">
<select id="slot" aria-label="应用位置"></select>
<button class="btn" id="readHtml">读取</button>
<button class="btn primary" id="runHtml">运行草稿</button>
<input id="htmlFile" type="file" accept=".html,.htm,text/html">
</div>
<textarea id="htmlSource" style="width:100%;height:125px;font:13px monospace" placeholder="在此粘贴 HTML 或 AI 生成的源码"></textarea>
<div id="htmlAdmin" hidden>
<select id="htmlIcon" aria-label="应用图标"><option>应用</option><option>游戏</option><option>音乐</option><option>资料</option></select>
<input id="htmlLabel" maxlength="12" placeholder="应用名称">
<button class="btn" data-op="put">保存或更新</button>
<button class="btn" data-op="rename">改名</button>
<button class="btn" data-op="rollback">回滚</button>
<button class="btn" data-op="delete">删除</button>
</div>
<output id="htmlNote" role="status"></output>
</details>
<script>
(function(){
  var get=function(id){return document.getElementById(id)},slot=get('slot'),src=get('htmlSource'),
      note=get('htmlNote'),label=get('htmlLabel'),lib=get('library'),busy=false,dirty=false;
  for(var i=1;i<=7;i++)slot.add(new Option('应用 '+i,i));
  var requested=location.hash.match(/^#run([0-7])$/);
  if(requested&&requested[1]==='0')slot.add(new Option('Blackmi OS',0));
  if(requested)slot.value=requested[1];
  var selected=slot.value;
  function change(value,edited){
    src.value=value;dirty=edited;
    document.documentElement.dataset.htmlDirty=String(dirty);
  }
  src.oninput=function(){dirty=true;document.documentElement.dataset.htmlDirty='true'};
  window.addEventListener('beforeunload',function(e){if(dirty){e.preventDefault();e.returnValue=''}});
  async function action(fn){
    if(busy)return;
    busy=true;slot.disabled=src.disabled=get('htmlFile').disabled=label.disabled=true;
    try{await fn()}catch(e){note.textContent=e.message;lib.open=true}
    finally{busy=false;slot.disabled=src.disabled=get('htmlFile').disabled=label.disabled=false}
  }
  function crc(bytes){
    var v=-1;
    bytes.forEach(function(b){v^=b;for(var j=0;j<8;j++)v=(v>>>1)^((v&1)?0xedb88320:0)});
    return (v^-1)>>>0;
  }
  async function api(suffix,method,data){
    for(var n=0;n<4;n++){
      var c=new AbortController(),timer=setTimeout(function(){c.abort()},125000);
      try{
        var r=await fetch('/api/html?id='+selected+suffix,{method:method||'GET',body:data,signal:c.signal,cache:'no-cache'});
        if(r.status===503&&!method&&n<3){await new Promise(function(done){setTimeout(done,500*(n+1))});continue}
        if(!r.ok||r.redirected)throw Error('读取或保存失败 HTTP '+r.status);
        return await r.text();
      }finally{clearTimeout(timer)}
    }
  }
  async function info(){
    var meta=JSON.parse(await api('&action=info'));
    get('htmlAdmin').hidden=!meta.admin||selected==='0';
    get('htmlIcon').selectedIndex=meta.icon||0;
    label.value=decodeURIComponent(meta.label||'');
    note.textContent=meta.size?label.value+' · '+meta.size+' B'+(meta.rollback?' · 可回滚':''):'空位置';
    return meta;
  }
  function discard(){return !dirty||confirm('放弃未保存的 HTML 草稿？')}
  slot.onchange=function(){
    if(!discard()){slot.value=selected;return}
    selected=slot.value;change('',false);action(info);
  };
  get('readHtml').onclick=function(){if(discard())action(async function(){await info();change(await api(''),false)})};
  get('htmlFile').onchange=function(){
    var f=this.files[0];this.value='';
    if(f&&discard())action(async function(){
      if(f.size>2097152)throw Error('文件超过 2 MiB');
      change(await f.text(),true);
    });
  };
  lib.addEventListener('click',function(e){
    var op=e.target.dataset.op;
    if(busy||!op)return;
    if((op==='delete'||op==='rollback')&&!discard())return;
    if(!confirm('确认对应用 '+selected+' 执行「'+e.target.textContent+'」？'))return;
    action(async function(){
      var encoded=encodeURIComponent(label.value).replace(/[!'()*]/g,function(ch){return '%'+ch.charCodeAt(0).toString(16)});
      var suffix='&action='+op+'&icon='+get('htmlIcon').selectedIndex+'&label='+encodeURIComponent(encoded);
      var bytes;
      if(op==='put'){
        bytes=new TextEncoder().encode(src.value);
        if(!bytes.length||bytes.length>2097152)throw Error('请输入 1 B 至 2 MiB 的源码');
        suffix+='&crc='+crc(bytes);
      }
      await api(suffix,op==='put'?'PUT':op==='delete'?'DELETE':'POST',bytes);
      // Only refresh the containing workspace after a committed write.
      if(window.frameElement&&window.frameElement.hasAttribute('data-desktop-app'))
        parent.dispatchEvent(new parent.Event('workspace:catalog'));
      if(op==='delete')change('',false);
      if(op==='put')change(src.value,false);
      if(op==='rollback')change(await api(''),false);
      await info();
    });
  });
  // Runs inside the opaque Blackmi iframe. Only accept a direction from its parent.
  function blackmiPaging(){
    var rows='.ghand,.unohand,.unoseats,.tk-hand,.creative-footer,.arch-bar';
    var last=null;
    document.addEventListener('pointerdown',function(e){
      var row=e.target.closest(rows);
      if(row)last=row;
    },true);
    function visible(row){
      if(!row||!row.isConnected||!row.clientWidth||row.scrollWidth<=row.clientWidth+1||
         row.closest('.window.min,.window.inactive'))return false;
      var rect=row.getBoundingClientRect();
      return rect.right>0&&rect.left<innerWidth&&rect.bottom>0&&rect.top<innerHeight;
    }
    window.addEventListener('message',function(e){
      if(e.source!==parent||!e.data)return;
      var dir=e.data.blackmiPage;
      if(dir!==1&&dir!==-1)return;
      var moved=false;
      function step(row){
        var before=row.scrollLeft;
        row.scrollLeft+=dir*Math.max(40,Math.floor(row.clientWidth*.8));
        if(row.scrollLeft!==before)moved=true;
      }
      if(visible(last))step(last);
      else document.querySelectorAll(rows).forEach(function(row){if(visible(row))step(row)});
      if(!moved)parent.postMessage({blackmiEdge:dir},'*');
    });
  }
  function run(text,trusted){
    if(!text)throw Error('没有可运行的源码');
    var host=window.frameElement&&window.frameElement.hasAttribute('data-desktop-app')?parent.document:document;
    var box=host.createElement('div'),frame=host.createElement('iframe'),exit=host.createElement('button');
    box.style.cssText='position:fixed;left:0;right:0;top:0;bottom:0;z-index:1000000;background:white';
    frame.style.cssText='width:calc(100% - 44px);height:100%;border:0;display:block';
    frame.sandbox='allow-scripts';
    exit.textContent='返回';exit.className='btn';
    exit.style.cssText='position:absolute;right:0;top:0;width:44px;height:100%;writing-mode:vertical-rl;padding:0';
    var owner=host.defaultView,tip,timerId;
    if(trusted){
      box.style.overscrollBehaviorX='none';
      box.style.background='#152237';
      exit.style.top='33%';exit.style.height='34%';
      [-1,1].forEach(function(dir){
        var b=host.createElement('button');
        b.type='button';b.className='btn';
        b.textContent=dir<0?'‹':'›';
        b.setAttribute('aria-label',dir<0?'向左翻页':'向右翻页');
        b.style.cssText='position:absolute;right:0;width:44px;height:33%;padding:0;font:26px system-ui;touch-action:manipulation;'+(dir<0?'top:0':'bottom:0');
        b.onclick=function(){frame.contentWindow.postMessage({blackmiPage:dir},'*')};
        box.appendChild(b);
      });
      tip=host.createElement('div');tip.hidden=true;
      tip.style.cssText='position:absolute;bottom:10px;right:54px;background:#142134eb;color:white;padding:6px 12px;border-radius:12px;pointer-events:none';
      box.appendChild(tip);
    }
    function message(e){
      if(e.source!==frame.contentWindow||!e.data)return;
      if(trusted&&e.data.blackmiEdge){
        tip.textContent='当前方向没有更多内容';tip.hidden=false;
        clearTimeout(timerId);timerId=setTimeout(function(){tip.hidden=true},1100);
      }
      if(trusted&&typeof e.data.lan==='string'&&e.data.lan.length<=18128&&e.ports.length===1){
        var port=e.ports[0],c=new AbortController(),timer=setTimeout(function(){c.abort()},6000);
        fetch('/api/lan',{method:'POST',body:e.data.lan,signal:c.signal}).then(function(r){
          if(!r.ok)throw Error();
          return r.text();
        }).then(function(s){port.postMessage(s)},function(){port.postMessage('network')})
        .finally(function(){clearTimeout(timer);port.close()});
      }
      if(typeof e.data.htmlError==='string')note.textContent=e.data.htmlError.slice(0,300);
    }
    function close(){
      clearTimeout(timerId);
      owner.removeEventListener('message',message);
      window.removeEventListener('pagehide',close);
      box.remove();
      if(requested)owner.location.replace('/');
    }
    exit.onclick=close;
    window.addEventListener('pagehide',close);
    owner.addEventListener('message',message);
    var prefix='<meta http-equiv="Content-Security-Policy" content="default-src &apos;none&apos;; script-src &apos;unsafe-inline&apos; blob:; style-src &apos;unsafe-inline&apos;; img-src data: blob:; media-src data: blob:; font-src data:; frame-src about: blob:; worker-src blob:; form-action &apos;none&apos;; base-uri &apos;none&apos;"><script>onerror=function(m){parent.postMessage({htmlError:String(m)},"*")}<\/script>';
    if(trusted)prefix+='<style>html,body{overscroll-behavior-x:none}.arch-bar{justify-content:flex-start!important}</style><script>('+blackmiPaging.toString()+')()<\/script>';
    frame.srcdoc='<!doctype html>'+prefix+text.replace(/^\s*<!doctype html>/i,'');
    box.append(frame,exit);host.body.appendChild(box);
  }
  get('runHtml').onclick=function(){action(function(){run(src.value,false)})};
  lib.ontoggle=function(){if(lib.open)action(info)};
  window.acceptHtml=function(value){
    if(typeof value!=='string'||busy||!discard())return;
    change(value,true);
    lib.open=true;
    lib.scrollIntoView();
  };
  if(location.hash==='#from-ai'){
    try{
      var saved=JSON.parse(sessionStorage.getItem('esp-transfer'));
      sessionStorage.removeItem('esp-transfer');
      if(saved&&Date.now()-saved.at<30000)window.acceptHtml(saved.text);
    }catch(e){}
  }
  if(!requested){
    var controller=new AbortController(),deadline=setTimeout(function(){controller.abort()},10000);
    fetch('/api/html?action=list',{signal:controller.signal}).then(function(r){return r.json()}).then(function(list){
      if(Array.isArray(list))list.forEach(function(a){
        var opt=slot.options[a[0]-1];
        if(opt&&a[1])opt.textContent=a[0]+' · '+decodeURIComponent(a[1]);
      });
    }).catch(function(){}).finally(function(){clearTimeout(deadline)});
  }
  if(requested)action(async function(){
    lib.open=true;
    note.textContent='正在检查应用…';
    var meta=await info();
    if(!meta.size)throw Error(selected==='0'?'未找到 Blackmi OS，请更新 S3 固件或由管理员部署客户端。':'应用尚未部署');
    note.textContent=selected==='0'?'正在加载 Blackmi OS（'+(meta.builtin?'固件内置':'已安装')+'）…':'正在加载应用…';
    run(await api('&v='+meta.crc),selected==='0');
    note.textContent='';
  });
})();
</script>)LIB";