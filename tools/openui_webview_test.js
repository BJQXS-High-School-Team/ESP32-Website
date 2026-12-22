// Run against a local Chromium executable and a matching puppeteer-core.
// Only the test fixture and the firmware bundles are served.
const fs=require('fs'), assert=require('assert').strict, http=require('http');
const puppeteer=require('puppeteer-core');
const read=file=>fs.readFileSync(file,'utf8');
const kit=read('src/UiKit.cpp');
const css=kit.split('R"CSS(')[1].split(')CSS"')[0];
const head=kit.split('R"PAD(')[1].split(')PAD"')[0];
const runtime=read('src/UiRuntime.cpp').split('R"JS(')[1].split(')JS";')[0];
const program=read('tests/fixtures/openui-selftest.openui').trim();
const server=http.createServer((req,res)=>{
  const path=req.url.split('?')[0];
  if(path==='/')return res.end('<!doctype html><html data-theme="dark"><head><meta charset=utf-8>'+head+'<style>'+css+'</style></head><body><section id="panel"></section><script src="/ui.js"></script></body></html>');
  if(path==='/ui.js'){res.setHeader('Content-Type','application/javascript');return res.end(runtime);}
  if(['/openui.js','/copilot.js'].includes(path)){
    res.writeHead(200,{'Content-Type':'application/javascript','Content-Encoding':'gzip'});
    return res.end(fs.readFileSync('vendor/intelligent-ui'+path+'.gz'));
  }
  res.writeHead(404);res.end();
});
async function test(){
  const browser=await puppeteer.launch({executablePath:process.env.CHROME_PATH,
    args:JSON.parse(process.env.CHROME_ARGS||'[]')});
  try{
    console.log(await browser.version());
    for(const mode of ['blob','denied','blank']){
      const fallback=mode!=='blob';
      const page=await browser.newPage(),errors=[];
      page.on('pageerror',e=>errors.push(e.message));
      await page.setViewport(fallback?{width:834,height:360,deviceScaleFactor:2}:{width:960,height:600,deviceScaleFactor:2});
      await page.goto('http://127.0.0.1:'+server.address().port+'/');
      await page.evaluate((source,mode)=>{
        if(mode==='blank')URL.createObjectURL=()=>'about:blank';
        if(mode==='denied'){
          URL.createObjectURL=()=>{throw Error('Blob URL denied');};
          Object.defineProperty(window,'localStorage',{get(){throw Error('Storage denied');}});
        }
        UIPage.mount(document.querySelector('#panel'),JSON.stringify({format:'openui',source}),{session:mode});
      },program,mode);
      await page.waitForFunction(()=>document.querySelector('iframe').offsetHeight>100,{timeout:10000});
      const frame=await (await page.$('iframe')).contentFrame();
      assert.equal(await page.$eval('iframe',el=>el.hasAttribute('srcdoc')),fallback);
      assert.equal(await frame.evaluate(()=>{try{return !!parent.document;}catch(e){return false;}}),false);
      const circle='svg[aria-label="Svg 随 n 联动"] circle';
      const chart='svg[aria-label="Line chart"]';
      await frame.waitForSelector(chart+' path',{timeout:5000});
      assert.ok(await frame.$eval(chart,el=>el.getBoundingClientRect().height>50));
      assert.equal(await frame.$eval(circle,el=>el.getAttribute('cx')),'40');
      await frame.evaluate(()=>Array.from(document.querySelectorAll('button')).find(e=>e.textContent==='加一').click());
      await frame.waitForFunction(()=>document.body.innerText.includes('平方 = 16'),{timeout:3000});
      assert.equal(await frame.$eval(circle,el=>el.getAttribute('cx')),'50');
      await frame.focus('input[type=range]');
      await page.keyboard.press('ArrowRight');
      await frame.waitForFunction(()=>document.body.innerText.includes('当前 n = 5'),{timeout:3000});
      assert.equal(await frame.$eval(circle,el=>el.getAttribute('cx')),'60');
      for(const theme of ['light','dark']){
        await page.evaluate(mode=>document.documentElement.dataset.theme=mode,theme);
        await frame.waitForSelector('html[data-theme='+theme+']',{timeout:3000});
        const colors=await frame.evaluate(()=>[getComputedStyle(document.documentElement).backgroundColor,
          getComputedStyle(document.querySelector('svg text')).fill,
          getComputedStyle(document.querySelector('.openui-line-chart-svg text')).fill]);
        console.log(mode,theme,colors);
        assert.deepEqual(colors,theme==='light'
          ?['rgb(243, 245, 249)','rgb(24, 36, 57)','rgb(70, 87, 115)']
          :['rgb(17, 26, 32)','rgb(234, 243, 244)','rgb(167, 186, 194)']);
      }
      await page.evaluate(()=>{
        const host=document.querySelector('#panel');
        host.replaceChildren();
        const source=JSON.stringify({html:['<button id="demo">检查</button>'],
          jsExpressions:['document.querySelector("button").textContent="执行完成"']});
        UIPage.mount(host,JSON.stringify({format:'open-generative-ui',source}));
      });
      await page.waitForFunction(()=>document.querySelector('iframe').offsetHeight>5,{timeout:5000});
      const ck=await (await page.$('iframe')).contentFrame();
      assert.equal(await ck.$eval('#demo',el=>el.textContent),'执行完成');
      assert.deepEqual(errors,[]);
      await page.close();
    }
  }finally{await browser.close();}
}
server.listen(0,'127.0.0.1',()=>test().catch(e=>{console.error(e);process.exitCode=1;}).finally(()=>server.close()));
