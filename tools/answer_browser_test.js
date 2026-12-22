// Run with Node + playwright. Serve the real firmware templates without a board.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const { chromium } = require('playwright');
const read = name => fs.readFileSync(name, 'utf8');
const pad=!!process.env.PAD_TEST;
const kit=read('src/UiKit.cpp');
const css=kit.split('R"CSS(')[1].split(')CSS"')[0];
const head=(pad?'<style>'+css+'div[style*="row-gap"]{row-gap:0!important}</style>':'')+
  kit.split('R"PAD(')[1].split(')PAD"')[0];
const ui = read('src/UiRuntime.cpp').split('R"JS(')[1].split(')JS";')[0];
const packed = read('vendor/temml/temml.inc').match(/\\x[\da-f]{2}/g);
const tex = require('node:zlib').gunzipSync(Buffer.from(packed.map(v=>parseInt(v.slice(2),16))));
function html(name) {
  const cpp = read('src/'+name+'Page.cpp');
  let page = cpp.split('R"HTML(')[1].split(')HTML"')[0];
  if (name==='Agent') {
    const body = cpp.split('const char kBody[] =')[1].split('</body></html>";')[0];
    page += body.split('\n').map(l=>l.trim().replace(/;$/,'')).filter(l=>l.startsWith('"'))
      .map(l=>JSON.parse(l.endsWith('"')?l:l+'"')).join('')+'</body></html>';
  }
  const photos=read('include/PhotoPicker.h').split('R"PHOTO(')[1].split(')PHOTO"')[0];
  page=page.replace('@@PHOTOS@@',photos).replace('@@PHOTO_LIMIT@@',read('include/Config.h').match(/#define IMAGE_MAX_COUNT (\d+)/)[1]);
  return page.replace('@@NAMEMAX@@','24').replace('@@TEXTMAX@@','512').replace('@@UIHEAD@@',head).replace('@@SKILLS@@',"<option value='intelligent-ui'>智能界面</option>").replace(/@@\w+@@/g,'');
}
(async()=>{
  const browser = await chromium.launch({executablePath:process.env.CHROME_PATH});
  try {
    if(pad){
      const page=await browser.newPage({viewport:{width:960,height:600},deviceScaleFactor:2});
      const errors=[];
      let sends=0;
      page.on('pageerror',e=>errors.push(e.message));
      await page.addInitScript(()=>{
        delete Element.prototype.replaceChildren;
        delete HTMLFormElement.prototype.requestSubmit;
        Object.defineProperty(window,'localStorage',{get(){throw Error('denied')}});
      });
      await page.route('**/*',route=>{
        const path=new URL(route.request().url()).pathname;
        if(path==='/knowledge'||path==='/chat')return route.fulfill({contentType:'text/html; charset=utf-8',
          body:html(path==='/chat'?'Chat':'Knowledge')});
        if(path==='/api/chat'){sends++;return route.fulfill({json:{ok:true}});}
        if(path.startsWith('/api/chat/'))return route.fulfill({json:{
          messages:Array.from({length:40},(_,i)=>({id:i+1,name:'A',text:'消息'+i,ago:1}))}});
        if(path.startsWith('/api/kb'))return route.fulfill({json:{ok:true,docs:[{id:'pad',title:'资料一',bytes:9,chunks:1}]}});
        return route.fulfill({contentType:'text/javascript',body:''});
      });
      await page.goto('http://board.test/knowledge');
      await page.waitForSelector('#kbItems .kb-doc',{timeout:3000});
      assert.equal(await page.locator('#kbItems strong').innerText(),'资料一');
      assert.ok(await page.evaluate(()=>document.documentElement.classList.contains('pad-gap')));
      await page.setViewportSize({width:834,height:360});
      await page.goto('http://board.test/chat');
      await page.waitForSelector('.bubble',{timeout:3000});
      assert.ok(await page.locator('#log').evaluate(el=>el.scrollHeight>el.clientHeight&&el.scrollTop>0));
      await page.fill('#text','你好');
      await page.press('#text','Enter');
      await page.waitForFunction(()=>!document.getElementById('text').value,null,{timeout:3000});
      assert.equal(sends,1);
      assert.deepEqual(errors,[]);
      await page.close();
      console.log('Knowledge and Chat OK');
    }
    for (const name of ['Ai','Agent']) {
      const page = await browser.newPage(pad?{viewport:{width:960,height:600},deviceScaleFactor:2}:{viewport:{width:360,height:800}});
      if(pad)await page.addInitScript(()=>{
        delete Element.prototype.replaceChildren;
        delete HTMLFormElement.prototype.requestSubmit;
        Object.defineProperty(navigator,'clipboard',{get(){throw Error('denied')}});
        if(window!==top){
          delete window.BigInt;
          // Playwright itself requires globalThis in every evaluated frame.
          delete window.queueMicrotask;
          delete Object.fromEntries;
          delete Object.hasOwn;
          delete Array.prototype.toSorted;
          delete Array.prototype.flat;
          delete Array.prototype.flatMap;
        }
      });
      // Regression: a Markdown-escaped self-test with $n on the root line.
      const selfTest=read('tests/fixtures/openui-selftest.openui').trim();
      let upstreamTurn=false,failFirstBundle=true,bundleRequests=0;
      const errors=[];
      page.on('pageerror',e=>errors.push(e.message));
      let loads=0,request;
      page.setDefaultTimeout(3500);
      const template=html(name);
      let uploads=0, cleared=false;
      await page.route('**/*',route=>{
        const path=new URL(route.request().url()).pathname;
        if(path==='/api/image'){
          if(route.request().method()==='DELETE'){
            cleared=!new URL(route.request().url()).searchParams.has('id');
            return route.fulfill({json:{ok:true}});
          }
          assert.equal(route.request().headers()['content-type'],'image/jpeg');
          assert.equal(route.request().postDataBuffer().readUInt16BE(0),0xffd8);
          return route.fulfill({json:{ok:true,id:'img'+(++uploads)}});
        }
        if(path==='/openui.js')bundleRequests++;
        if(path==='/openui.js'&&failFirstBundle){
          failFirstBundle=false;
          return route.fulfill({status:503,body:'busy'});
        }
        if(['/openui.js','/copilot.js'].includes(path))return route.fulfill({
          contentType:'application/javascript',body:require('node:zlib').gunzipSync(fs.readFileSync('vendor/intelligent-ui'+path+'.gz'))});
        if(path==='/ui.js')return route.fulfill({contentType:'text/javascript',body:ui});
        if(path==='/temml-0.14.1.js'){loads++;return route.fulfill({contentType:'text/javascript',body:tex});}
        if(path==='/'+name.toLowerCase())return route.fulfill({contentType:'text/html; charset=utf-8',body:template});
        if(path==='/api/session')return route.fulfill({json:{ok:true,user:{name:'tester',role:'admin'}}});
        if(path==='/api/workspace')return route.fulfill({json:{projects:[{name:'demo'}]}});
        if(path==='/api/workspace/files')return route.fulfill({json:{files:[{path:'AGENTS.md'},{path:'skills/demo/SKILL.md'}]}});
        if(path==='/api/workspace/file')return route.fulfill({json:{text:new URL(route.request().url()).searchParams.get('path')==='AGENTS.md'?'项目使用深色主题':'只使用本地图标'}});
        if(path==='/api/ai'||path==='/api/agent'){
          request=route.request().postDataJSON();
          const chunks=upstreamTurn?[selfTest.slice(0,-7),selfTest.slice(-7)]:['流式 $a^2$\n\n```ui\n{"v":','1,"root":{"t":"callout","p":{"text":"面板完成"}}}\n```'];
          const data=[{t:'sess',d:'demo-session'}].concat(chunks.map(d=>({t:'text',d}))).concat({t:'end'});
          if(name==='Agent')data.splice(1,0,
            {t:'tool',d:'skill_load({"skill":"ui"}) -> {"ok":true,"id":"intelligent-ui","name":"智能界面","body":"'+ 'x'.repeat(600)},
            {t:'tool',d:'skill_load({}) -> {"ok":false,"error":"缺少字符串参数 id","available_ids":["intelligent-ui"],"message":"请用完整 ID"}'});
          return route.fulfill({contentType:'text/event-stream' ,body:data.map(e=>'data: '+JSON.stringify(e)+'\n\n').join('')});
        }
        return route.fulfill({json:{}});
      });
      await page.goto('http://board.test/'+name.toLowerCase());
      assert.deepEqual(errors,[]);
      if(process.env.PHOTO_TEST){
        const data=await page.evaluate(()=>{
          const c=document.createElement('canvas');c.width=1200;c.height=600;
          return c.toDataURL().split(',')[1];
        });
        const photo={name:'same.png',mimeType:'image/png',buffer:Buffer.from(data,'base64')};
        async function pick(id,count,file=photo){
          const [chooser]=await Promise.all([page.waitForEvent('filechooser'),page.click('#'+id+'Btn')]);
          assert.equal(chooser.isMultiple(),false);
          assert.equal(await chooser.element().getAttribute('capture'),id==='camera'?'environment':null);
          await chooser.setFiles(file);
          await page.waitForFunction(n=>document.querySelector('#photoStatus').textContent===n+'/4',count);
          assert.equal(await page.locator('#pics img').count(),count);
        }
        await pick('camera',1);
        await pick('camera',1,[]);
        await pick('camera',2);
        await pick('pic',3);
        await pick('pic',4);
        assert(await page.isDisabled('#picBtn')&&await page.isDisabled('#cameraBtn'));
        await page.locator('#pics button').first().click();
        await page.waitForFunction(()=>document.querySelector('#photoStatus').textContent==='3/4');
        await pick('camera',4);
        assert.equal(uploads,5);
        await page.waitForFunction(()=>document.querySelector('#pics img').naturalWidth===768);
        await page.fill(name==='Ai'?'#text':'#q','查看照片');
        await page.click('#send');
        await page.waitForFunction(()=>document.querySelector('#photoStatus').textContent==='0/4');
        assert.equal(request.image,true);
        assert(cleared);
        await pick('camera',1);
        assert.deepEqual(errors,[]);
        console.log(name,'PASS repeated camera and album, cancel, cap, remove, send and reuse');
        await page.close();
        continue;
      }
      assert.equal(loads,0);
      if(name==='Agent'){
        await page.fill('#q','做一个进度面板');
        await page.selectOption('#skillPick','intelligent-ui');
        assert.equal(await page.inputValue('#q'),'做一个进度面板');
      }
      await page.evaluate(name=>{
        const render=window[name+'Markdown'];
        const box=document.createElement('section');
        box.id='fixture';box.style.cssText='position:fixed;inset:0;overflow:auto;padding:12px;background:white;color:black;z-index:10000';
        document.body.appendChild(box);
        const doc={v:1,title:'学习计划',root:{type:'column',c:[
          {t:'grid',p:{cols:3},c:[
            {t:'stepper',p:{label:'章节',bind:'n',value:3,max:10}},
            {t:'gauge',p:{label:'进度',bind:'n',max:10}},
            {t:'switch',p:{label:'提示',bind:'hint'}}]},
          {t:'divider',p:{text:'结果'}},
          {t:'callout',when:'state.hint == true',p:{tone:'ok',text:'已开启'}},
          {t:'metric',p:{label:'平方',calc:'state.n^2'}},
          {t:'chart',p:{fn:'sin(x);state.n*x',xmin:-3,xmax:3}},
          {t:'chart',p:{type:'pie',series:'3,5',labels:'甲,乙'}},
          {t:'chart',p:{type:'scatter',series:'1:2,3:4'}},
          {t:'chart',p:{type:'multi',series:'1,2;3,4'}},
          {t:'math',p:{expr:'x^2'}}]}};
        const partial='```ui\n{"v":';
        box.appendChild(UIPage.markdown(partial,UIPage.mount,true));
        if(!box.querySelector('.md-pending')||box.textContent.includes('{"v"'))throw Error('partial UI');
        box.textContent='';
        render(box,'```plan\n- [x] 确认需求\n- [ ] 设计布局\n```');
        render(box,'## 公式\n$E=mc^2$ 和 \\(\\sqrt{x}\\)\n\n$$\\begin{pmatrix}1&2\\\\3&4\\end{pmatrix}$$\n\n\\[\\frac{a}{b}\\]\n\n|方法|结果|\n|---|---|\n|测试|`$x$`|\n\n[危险](javascript:alert)\n\n```js\n$x$\n```\n```ui\n'+JSON.stringify(doc)+'\n```\n```ui\n{bad}\n```');
      },name);
      await page.waitForSelector('#fixture mfrac',{timeout:4000});
      const box=page.locator('#fixture');
      assert.equal(loads,1);
      assert.equal(await box.locator('math').count(),5);
      assert.equal(await box.locator('mtable').count(),1);
      assert.equal(await box.locator('td').count(),2);
      assert.equal(await box.locator('a').count(),0);
      assert.equal(await box.locator('pre math').count(),0);
      assert.equal(await box.locator('.md-source').count(),1);
      assert.equal(await box.locator('.uir-title').innerText(),'学习计划');
      await box.getByRole('button',{name:'增加章节'}).click();
      assert.match(await box.locator('.uir-gauge').innerText(),/4/);
      await box.getByRole('switch').click();
      assert.equal(await box.locator('.uir-callout').innerText(),'已开启');
      assert.equal(await box.evaluate(e=>e.scrollWidth<=e.clientWidth),true);
      assert.deepEqual(errors,[]);
      assert.equal(await box.locator('.uir-metric b').innerText(),'16');
      assert.equal(await box.locator('.uir-plot svg').count(),4);
      assert.equal(await box.locator('.uir-plot path').count(),4);
      await box.locator('.uir-plot svg').first().press('ArrowRight');
      assert.match(await box.locator('.uir-plot output').first().innerText(),/x =/);
      await box.locator('.uir-plot').nth(1).locator('circle').first().focus();
      assert.match(await box.locator('.uir-plot output').nth(1).innerText(),/甲/);
      await box.getByText('加入计划').click();
      await box.getByText('保存到工作区').click();
      await box.getByText('已保存',{exact:true}).waitFor();
      await box.getByText('独立预览').click();
      const dialog=page.locator('dialog.desk[open]');
      await dialog.getByText('全屏').click();
      assert.equal(await dialog.evaluate(e=>e.classList.contains('desk-full')),true);
      await dialog.getByText('关闭').click();
      await box.evaluate(e=>e.remove());
      await page.locator('#deskOpen').click();
      await dialog.getByText('科学计算器').click();
      const demo=dialog.frameLocator('iframe.uir-native');
      await demo.getByText('5',{exact:true}).waitFor();
      await demo.locator('input').fill('2^3^2 + sin(pi/2)');
      assert.equal(await demo.locator('output').innerText(),'513');
      for(const bad of ['1/0','window.alert(1)']){
        await demo.locator('input').fill(bad);
        await demo.locator('.warn').waitFor();
      }
      await dialog.getByText('关闭').click();
      await page.locator('#deskOpen').click();
      await dialog.getByText('函数绘图').click();
      const curve=demo.locator('svg path').first();
      const prior=await curve.getAttribute('d');
      assert.equal(await demo.locator('svg path').count(),2);
      await demo.locator('input[type=range]').press('ArrowLeft');
      assert.notEqual(await curve.getAttribute('d'),prior);
      await dialog.getByText('关闭').click();
      await page.locator('#deskOpen').click();
      await dialog.getByText('电平对比').click();
      await dialog.getByText(/渲染器加载失败.*503/).waitFor();
      await dialog.getByText('重新加载',{exact:true}).click();
      await demo.getByText('异常',{exact:true}).waitFor();
      await demo.getByText('正常',{exact:true}).waitFor();
      assert.equal(await demo.locator('svg line').count(),23);
      if(process.env.UI_PREVIEW&&name==='Ai'){
        await page.setViewportSize({width:1120,height:820});
        await demo.locator('svg').last().waitFor();
        await page.waitForTimeout(450);
        await dialog.locator('iframe').screenshot({path:process.env.UI_PREVIEW});
        await page.setViewportSize({width:360,height:800});
      }
      await dialog.getByText('关闭').click();
      await page.locator('#deskOpen').click();
      await dialog.getByText('记忆',{exact:true}).click();
      await dialog.locator('textarea').fill('简洁说明');
      await dialog.getByText('保存记忆').click();
      await dialog.getByText('计划',{exact:true}).click();
      await dialog.getByPlaceholder('添加一个步骤').fill('整理资料');
      await dialog.getByText('添加',{exact:true}).click();
      await dialog.getByText('项目',{exact:true}).click();
      await dialog.locator('select').first().selectOption('demo');
      await dialog.locator('select').last().selectOption('skills/demo/SKILL.md');
      await dialog.getByText('应用到本页').click();
      await dialog.getByText('关闭').click();
      const input=page.locator(name==='Ai'?'#text':'#q');
      await input.fill('测试流式回答');
      if(pad){
        await page.setViewportSize({width:834,height:360});
        await input.dispatchEvent('compositionstart');
        await input.dispatchEvent('keydown',{key:'Enter'});
        await input.dispatchEvent('compositionend');
        await input.dispatchEvent('keydown',{key:'Enter',keyCode:229});
        assert.equal(await input.inputValue(),'测试流式回答');
      }
      await input.press('Enter');
      await page.waitForSelector('.uir-callout',{timeout:3500});
      assert.equal(await page.locator('.uir-callout').innerText(),'面板完成');
      assert.equal(await page.locator('.md-pending').count(),0);
      assert.equal(await page.locator('msup').count(),1);
      assert.deepEqual(errors,[]);
      if(name==='Agent'){
        assert.equal(request.skill,'intelligent-ui');
        assert.equal(await page.locator('.tool-name').first().innerText(),'已加载技能');
        assert.match(await page.locator('.tool-args').first().innerText(),/智能界面 · intelligent-ui/);
        assert.equal(await page.locator('details.tool[open] .tool-badge.bad').count(),1);
        assert.match(await page.locator('details.tool[open] pre').innerText(),/可用 ID：intelligent-ui/);
      }
      assert.equal(request.workspaceOwner,'tester');
      for(const part of ['项目使用深色主题','只使用本地图标','简洁说明','整理资料','[x] 确认需求','[ ] 设计布局'])assert.ok(request.workspaceContext.includes(part),part);
      assert.equal(request.prompt,'测试流式回答');
      assert.equal(bundleRequests,2); // initial simulated failure + one retry
      bundleRequests=0; // Playwright routing disables HTTP caching across reloads
      await page.reload();
      await page.locator('#deskOpen').click();
      await dialog.getByText('学习计划',{exact:true}).click();
      assert.equal(await dialog.locator('.uir-metric b').innerText(),'16');
      await dialog.getByText('关闭').click();
      await page.locator('#deskOpen').click();
      await dialog.getByText('计划',{exact:true}).click();
      await dialog.getByText('整理资料').click();
      await dialog.getByText('记忆',{exact:true}).click();
      assert.equal(await dialog.locator('textarea').inputValue(),'简洁说明');
      await dialog.getByText('清空',{exact:true}).click();
      assert.equal(await dialog.locator('textarea').inputValue(),'');
      assert.deepEqual(errors,[]);
      await dialog.getByText('关闭').click();
      const kit=read('src/UiKit.cpp').split('R"CSS(')[1].split(')CSS";')[0];
      await page.addStyleTag({content:kit});
      await page.evaluate(()=>document.documentElement.dataset.theme='dark');
      upstreamTurn=true;
      await input.fill('生成原生面板');
      await input.press('Enter');
      const chat=page.frameLocator('iframe.uir-native');
      await chat.getByText('平方 = 9').waitFor();
      const fill=(frame,selector)=>frame.locator(selector).first().evaluate(el=>getComputedStyle(el).fill);
      const canvas=frame=>frame.locator('body > div').first().evaluate(el=>getComputedStyle(el).backgroundColor);
      assert.equal(await canvas(chat),name==='Ai'?'rgb(17, 26, 32)':'rgb(23, 35, 43)');
      assert.equal(await fill(chat,'svg text'),'rgb(234, 243, 244)');
      assert.equal(await fill(chat,'.openui-line-chart-svg text'),'rgb(167, 186, 194)');
      await page.evaluate(name=>{
        const host=document.createElement('section');
        host.id='upstream';host.style.cssText='position:fixed;inset:0;overflow:auto;background:var(--bg);z-index:10000';
        document.body.appendChild(host);
        window[name+'Markdown'](host,'root = Col([Text("值 " + $n),Button("增加",@Set($n,$n+1)),Button("追问",@ToAssistant("解释一下"))])\n$n = 3');
      },name);
      const native=page.frameLocator('#upstream iframe.uir-native');
      await native.getByText('值 3').waitFor();
      await native.getByText('增加').click();
      await native.getByText('值 4').waitFor();
      await native.getByText('追问').click();
      await page.locator('#upstream .md-pending button').waitFor();
      await page.locator('#upstream').getByText('独立预览').click();
      await demo.getByText('值 4').waitFor();
      assert.equal(await canvas(demo),'rgb(23, 35, 43)');
      await dialog.getByText('关闭').click();
      async function display(source){
        await page.evaluate(({name,source})=>{
          const host=document.querySelector('#upstream');
          host.replaceChildren();
          window[name+'Markdown'](host,source);
        },{name,source});
      }
      await display('自检\n```openui\n'+selfTest+'\n```\n结束');
      await native.getByText('平方 = 9').waitFor();
      await native.getByText('当前 n = 3').waitFor();
      await native.locator('svg[aria-label="Line chart"] path').first().waitFor({state:'attached'});
      const circle=native.locator('svg[aria-label="Svg 随 n 联动"] circle');
      assert.equal(await circle.getAttribute('cx'),'40');
      await native.getByText('加一').click();
      await native.getByText('平方 = 16').waitFor();
      assert.equal(await circle.getAttribute('cx'),'50');
      await native.getByText('减一').click();
      await native.getByText('平方 = 9').waitFor();
      await native.getByText('归零').click();
      await native.getByText('平方 = 0').waitFor();
      await native.locator('input[type=range]').press('ArrowRight');
      await native.getByText('当前 n = 1').waitFor();
      await page.evaluate(()=>document.documentElement.dataset.theme='light');
      await native.locator('html[data-theme=light]').waitFor();
      assert.equal(await canvas(native),'rgb(243, 245, 249)');
      assert.equal(await fill(native,'svg text'),'rgb(24, 36, 57)');
      assert.equal(await fill(native,'.openui-line-chart-svg text'),'rgb(70, 87, 115)');
      await page.evaluate(()=>document.documentElement.dataset.theme='auto');
      await page.emulateMedia({colorScheme:'dark'});
      await native.locator('html[data-theme=dark]').waitFor();
      assert.equal(await canvas(native),'rgb(17, 26, 32)');
      await native.getByText('当前 n = 1').waitFor();
      assert.equal(await circle.getAttribute('cx'),'20');
      assert.equal(await page.locator('#upstream .md-pending').isVisible(),false);
      // Start the iframe before the last token, then preserve both its identity
      // and its local state as the remainder of the answer streams in.
      const mixed='说明\n```openui\nroot = Col([Text("计数 " + $n),Button("递增",@Set($n,$n+1))])\n$n = 7\n```\n';
      const paint=(text,streaming)=>page.evaluate(({text,streaming})=>{
        const host=document.querySelector('#upstream');
        const mount=(el,body,partial)=>UIPage.mount(el,body,{streaming:partial});
        UIPage.paintAnswer(host,text,streaming,(v,p)=>UIPage.markdown(v,mount,p),mount);
      },{text,streaming});
      await paint(mixed,true);
      const first=await page.locator('#upstream iframe').elementHandle();
      assert.match(await first.getAttribute('src'),/^blob:/);
      await native.getByText('计数 7').waitFor();
      assert.equal(await native.locator('body').evaluate(()=>{try{return !!parent.document;}catch{return false;}}),false);
      await native.getByText('递增').click();
      await native.getByText('计数 8').waitFor();
      await paint(mixed+'内容',true);
      await paint(mixed+'内容结束',false);
      assert.equal(await first.evaluate(el=>el.isConnected),true);
      await native.getByText('计数 8').waitFor();
      await page.locator('#upstream').getByText('内容结束').waitFor();
      await display('root = Col([Code("const count = 7;", "javascript")])');
      await native.locator('.openui-intelligent-code-pre code').waitFor();
      assert.match(await native.locator('pre').first().innerText(),/const count = 7/);
      assert.equal(bundleRequests,1); // all panels in this document share the runtime
      await display('root = Col([NoSuchComponent("bad")])');
      await page.locator('#upstream .md-pending').getByText(/声明错误.*NoSuchComponent/).waitFor();
      await page.evaluate(name=>{
        const src=JSON.stringify({html:['<button id="test">检查</button>'],jsExpressions:['document.querySelector("button").textContent="运行成功"']});
        const host=document.querySelector('#upstream');host.replaceChildren();window[name+'Markdown'](host,'示例\n```open-generative-ui\n'+src+'\n```');
      },name);
      await native.getByText('运行成功').waitFor();
      const ckBody=native.locator('body');
      await native.locator('html[data-portal-theme=dark]').waitFor();
      assert.equal(await ckBody.evaluate(e=>getComputedStyle(e).color),'rgb(232, 230, 222)');
      await page.evaluate(()=>document.documentElement.dataset.theme='light');
      await page.locator('#upstream iframe.uir-native[style*="color-scheme: light"]').waitFor();
      await native.locator('html[data-portal-theme=light]').waitFor();
      assert.equal(await ckBody.evaluate(e=>getComputedStyle(e).color),'rgb(26, 26, 26)');
      assert.equal(await native.locator('#test').evaluate(()=>{try{return !!parent.document;}catch{return false;}}),false);
      assert.deepEqual(errors,[]);
      console.log(name,'OK');
      await page.close();
    }
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});


