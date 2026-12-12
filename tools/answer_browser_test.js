// Run with Node + playwright. Serve the real firmware templates without a board.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const { chromium } = require('playwright');
const read = name => fs.readFileSync(name, 'utf8');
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
  return page.replace('@@SKILLS@@',"<option value='intelligent-ui'>智能界面</option>").replace(/@@\w+@@/g,'');
}
(async()=>{
  const browser = await chromium.launch({executablePath:process.env.CHROME_PATH});
  try {
    for (const name of ['Ai','Agent']) {
      const page = await browser.newPage({viewport:{width:360,height:800}});
      const errors=[];
      page.on('pageerror',e=>errors.push(e.message));
      let loads=0,request;
      page.setDefaultTimeout(3500);
      const template=html(name);
      await page.route('**/*',route=>{
        const path=new URL(route.request().url()).pathname;
        if(path==='/ui.js')return route.fulfill({contentType:'text/javascript',body:ui});
        if(path==='/temml-0.14.1.js'){loads++;return route.fulfill({contentType:'text/javascript',body:tex});}
        if(path==='/'+name.toLowerCase())return route.fulfill({contentType:'text/html; charset=utf-8',body:template});
        if(path==='/api/session')return route.fulfill({json:{ok:true,user:{name:'tester',role:'admin'}}});
        if(path==='/api/workspace')return route.fulfill({json:{projects:[{name:'demo'}]}});
        if(path==='/api/workspace/files')return route.fulfill({json:{files:[{path:'AGENTS.md'},{path:'skills/demo/SKILL.md'}]}});
        if(path==='/api/workspace/file')return route.fulfill({json:{text:new URL(route.request().url()).searchParams.get('path')==='AGENTS.md'?'项目使用深色主题':'只使用本地图标'}});
        if(path==='/api/ai'||path==='/api/agent'){
          request=route.request().postDataJSON();
          const chunks=['流式 $a^2$\n\n```ui\n{"v":','1,"root":{"t":"callout","p":{"text":"面板完成"}}}\n```'];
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
      assert.equal(loads,0);
      if(name==='Agent'){
        await page.fill('#q','做一个进度面板');
        await page.selectOption('#skillPick','intelligent-ui');
        assert.equal(await page.inputValue('#q'),'请加载技能 intelligent-ui。做一个进度面板');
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
      const dialog=page.locator('dialog.desk');
      await dialog.getByText('全屏').click();
      assert.equal(await dialog.evaluate(e=>e.classList.contains('desk-full')),true);
      await dialog.getByText('关闭').click();
      await box.evaluate(e=>e.remove());
      await page.locator('#deskOpen').click();
      await dialog.getByText('科学计算器').click();
      assert.equal(await dialog.locator('.uir-metric b').innerText(),'5');
      await dialog.locator('input').fill('2^3^2 + sin(pi/2)');
      assert.equal(await dialog.locator('.uir-metric b').innerText(),'513');
      await dialog.locator('input').fill('1/0');
      assert.equal(await dialog.locator('.warn').count(),1);
      await dialog.locator('input').fill('window.alert(1)');
      assert.equal(await dialog.locator('.warn').count(),1);
      await dialog.getByText('关闭').click();
      await page.locator('#deskOpen').click();
      await dialog.getByText('函数绘图').click();
      assert.equal(await dialog.locator('svg path').count(),2);
      const curve=dialog.locator('svg path').first();
      const prior=await curve.getAttribute('d');
      await dialog.locator('input[type=range]').press('ArrowLeft');
      assert.notEqual(await curve.getAttribute('d'),prior);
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
      await input.press('Enter');
      await page.waitForSelector('.uir-callout',{timeout:3500});
      assert.equal(await page.locator('.uir-callout').innerText(),'面板完成');
      assert.equal(await page.locator('.md-pending').count(),0);
      assert.equal(await page.locator('msup').count(),1);
      assert.deepEqual(errors,[]);
      if(name==='Agent'){
        assert.equal(await page.locator('.tool-name').first().innerText(),'已加载技能');
        assert.match(await page.locator('.tool-args').first().innerText(),/智能界面 · intelligent-ui/);
        assert.equal(await page.locator('details.tool[open] .tool-badge.bad').count(),1);
        assert.match(await page.locator('details.tool[open] pre').innerText(),/可用 ID：intelligent-ui/);
      }
      assert.equal(request.workspaceOwner,'tester');
      for(const part of ['项目使用深色主题','只使用本地图标','简洁说明','整理资料','[x] 确认需求','[ ] 设计布局'])assert.ok(request.workspaceContext.includes(part),part);
      assert.equal(request.prompt,'测试流式回答');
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
      console.log(name,'OK');
      await page.close();
    }
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});


