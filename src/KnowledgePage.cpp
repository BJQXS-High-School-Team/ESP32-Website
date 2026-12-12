#include "KnowledgePage.h"

#include "UiKit.h"

namespace {

const char kKnowledge[] = R"HTML(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><title>知识库 · ESP32</title>
@@UIHEAD@@
<style>
.kb{display:grid;grid-template-columns:minmax(0,1.5fr) minmax(250px,1fr);gap:16px;align-items:start}
.kb h2{font-size:16px}
.kb .card{min-width:0;overflow-wrap:anywhere}
.kb .kb-search{display:flex;gap:8px;margin:14px 0 6px}
.kb .kb-search input{flex:1;min-width:0}
.kb .stack{gap:12px}
.kb .kb-list{list-style:none;margin:0;padding:0}
.kb li{padding:12px 0;border-bottom:1px solid var(--line)}
.kb li:last-child{border-bottom:0}
.kb .kb-doc{display:grid;grid-template-columns:minmax(0,1fr) auto;gap:8px;align-items:center}
.kb .kb-meta{display:block;color:var(--dim);font:12px/1.6 var(--mono)}
.kb .kb-quote{white-space:pre-wrap;margin:6px 0 0}
.kb .kb-file{max-width:100%}
.kb [hidden]{display:none}
@media(max-width:760px){.kb{grid-template-columns:minmax(0,1fr)}}
</style></head><body>
@@SHELL@@
<div class="kb">
  <section class="card">
    <h2>资料与检索</h2>
    <form id="kbSearch" class="kb-search">
      <label class="sr" for="kbQuery">搜索关键词</label>
      <input class="input" type="search" id="kbQuery" placeholder="搜索资料正文" maxlength="96">
      <button class="btn primary" type="submit">搜索</button>
    </form>
    <p class="muted" id="kbStatus" role="status">正在读取资料库…</p>
    <button class="btn sm" id="kbAll" type="button" hidden>返回全部资料</button>
    <ul class="kb-list" id="kbItems" aria-label="资料"></ul>
  </section>
  <section class="card">
    <h2>添加资料</h2>
    <form class="stack" id="kbAdd">
      <div class="field"><label for="kbFile">导入 UTF-8 文件</label>
        <input class="kb-file" id="kbFile" type="file" accept=".txt,.md,.markdown,.json,text/plain,text/markdown,application/json">
      </div>
      <div class="field"><label for="kbTitle">标题</label>
        <input class="input" id="kbTitle" maxlength="48" placeholder="标题最多 48 字节" required>
      </div>
      <div class="field"><label for="kbType">格式</label>
        <select class="select" id="kbType"><option value="text">纯文本</option><option value="md">Markdown</option><option value="json">JSON</option></select>
      </div>
      <div class="field"><label for="kbText">正文</label>
        <textarea class="textarea" id="kbText" rows="6" required></textarea>
        <small class="hint">导入文件或粘贴正文，单次提交最多 64 KiB（含编码）。</small>
      </div>
      <div class="row"><button class="btn primary" type="submit">保存资料</button>
        <span class="muted" id="kbFeedback" role="status"></span></div>
    </form>
  </section>
</div>
</main></div></div>
<script src="/shell.js?v=2"></script>
<script>
(function(){
  'use strict';
  const id=function(name){return document.getElementById(name);};
  const search=id('kbSearch'), add=id('kbAdd'), query=id('kbQuery'), all=id('kbAll');
  const title=id('kbTitle'), format=id('kbType'), text=id('kbText'), file=id('kbFile');
  const list=id('kbItems'), status=id('kbStatus'), feedback=id('kbFeedback');
  const controls=document.querySelectorAll('.kb input,.kb select,.kb textarea,.kb button:not(.kb-delete)');
  const limit=64*1024;
  const encoder=new TextEncoder();
  let busy=false;

  function label(type){return {text:'TXT',md:'Markdown',json:'JSON',pdf:'PDF',docx:'DOCX',img:'图片',html:'HTML'}[type]||'文本';}
  function node(tag,value,cls){
    const item=document.createElement(tag);
    if(value!==undefined)item.textContent=value;
    if(cls)item.className=cls;
    return item;
  }
  function tell(message,error){
    feedback.textContent=message;
    feedback.className=error?'err':'muted';
  }
  async function request(suffix,method,body){
    const opts={method:method||'GET',cache:'no-store'};
    if(body!==undefined){opts.headers={'Content-Type':'application/json'};opts.body=body;}
    const res=await fetch('/api/kb'+suffix,opts);
    const data=await res.json();
    if(!res.ok||!data.ok)throw new Error(data.message||'资料库暂时无法访问。');
    return data;
  }
  async function locked(task,onError){
    if(busy)return;
    busy=true;
    controls.forEach(function(control){control.disabled=true;});
    try{await task();}
    catch(e){onError(e.message||'操作失败，请重试。');}
    finally{busy=false;controls.forEach(function(control){control.disabled=false;});}
  }
  function docRow(doc){
    const row=node('li',undefined,'kb-doc');
    const info=node('div');
    info.append(node('strong',doc.title||doc.id),
      node('small',label(doc.type)+' · '+doc.bytes+' B · '+doc.chunks+' 个片段','kb-meta'));
    const remove=node('button','删除','btn danger sm kb-delete');
    remove.type='button';
    remove.setAttribute('aria-label','删除 '+(doc.title||doc.id));
    remove.addEventListener('click',function(){
      if(busy||!window.confirm('删除「'+(doc.title||doc.id)+'」及其索引片段？'))return;
      locked(async function(){
        await request('?id='+encodeURIComponent(doc.id),'DELETE');
        row.remove();
        tell('已删除资料。',false);
        await refreshList('');
      },function(message){tell(message,true);});
    });
    row.append(info,remove);
    return row;
  }
  function hitRow(hit){
    const row=node('li');
    row.append(node('strong',hit.title||hit.doc),
      node('small',label(hit.type)+' · '+hit.doc+' · 片段 '+(hit.chunk+1),'kb-meta'),
      node('p',hit.snippet,'kb-quote'));
    return row;
  }
  async function refreshList(term){
    status.textContent=term?'正在检索…':'正在读取资料库…';
    try{
      const data=await request(term?'?q='+encodeURIComponent(term):'');
      const rows=term?data.hits:data.docs;
      list.replaceChildren(...rows.map(term?hitRow:docRow));
      list.setAttribute('aria-label',term?'搜索结果':'资料');
      all.hidden=!term;
      if(term)status.textContent=rows.length?rows.length+' 个结果 · '+data.ms+' ms':'没有找到匹配的资料。';
      else status.textContent=(rows.length?rows.length+' 份资料 · '+data.bytes+' B':'暂无资料，可在「添加资料」中创建。')+
        (data.persistent?'':' 当前资料仅保存在本次运行期间。');
    }catch(e){
      list.replaceChildren();
      all.hidden=!term;
      status.textContent=e.message;
    }
  }
  search.addEventListener('submit',function(e){
    e.preventDefault();
    locked(function(){return refreshList(query.value.trim());},function(message){status.textContent=message;});
  });
  all.addEventListener('click',function(){
    query.value='';
    locked(function(){return refreshList('');},function(message){status.textContent=message;}).then(function(){query.focus();});
  });
  file.addEventListener('change',function(){
    const selected=file.files[0];
    if(!selected)return;
    locked(async function(){
      const suffix=(selected.name.split('.').pop()||'').toLowerCase();
      if(!['txt','md','markdown','json'].includes(suffix))throw new Error('请选择 TXT、Markdown 或 JSON 文件。');
      if(selected.size>limit)throw new Error('文件超过 64 KiB。');
      let decoded;
      try{decoded=new TextDecoder('utf-8',{fatal:true}).decode(await selected.arrayBuffer());}
      catch(e){throw new Error('无法读取文件，请确认文件使用 UTF-8 编码。');}
      let name='';
      for(const ch of selected.name){if(encoder.encode(name+ch).length>48)break;name+=ch;}
      title.value=name;
      text.value=decoded;
      format.value=suffix==='json'?'json':suffix==='txt'?'text':'md';
      tell('文件已读入，可编辑后保存。',false);
    },function(message){tell(message,true);});
  });
  add.addEventListener('submit',function(e){
    e.preventDefault();
    locked(async function(){
      const name=title.value.trim(), source=text.value;
      if(!name||!source.trim())throw new Error('请输入标题和正文。');
      if(encoder.encode(name).length>48)throw new Error('标题超过 48 字节。');
      if(format.value==='json'){
        try{JSON.parse(source);}catch(e){throw new Error('正文不是有效的 JSON。');}
      }
      const body=JSON.stringify({title:name,type:format.value,text:source});
      if(encoder.encode(body).length>limit)throw new Error('编码后的资料超过 64 KiB。');
      await request('','PUT',body);
      add.reset();
      query.value='';
      tell('资料已保存。',false);
      await refreshList('');
    },function(message){tell(message,true);});
  });
  locked(function(){return refreshList('');},function(message){status.textContent=message;});
})();
</script></body></html>)HTML";

}  // namespace

String KnowledgePage::html() {
  String page;
  page.reserve(sizeof(kKnowledge) + 6800);
  page = kKnowledge;
  page.replace("@@UIHEAD@@", UiKit::head());
  page.replace("@@SHELL@@", UiKit::shell("/knowledge", "知识库", "在设备上管理和检索资料", ""));
  return page;
}
