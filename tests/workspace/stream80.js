const pp=require('puppeteer-core'),assert=require('assert');
(async()=>{
const b=await pp.launch({executablePath:'/tmp/c80',args:['--disable-gpu','--no-sandbox']});
try{
const p=await b.newPage(),errors=[];
p.on('pageerror',e=>errors.push(e.message));
await p.setViewport({width:834,height:360,hasTouch:true});
await p.goto('http://127.0.0.1:8099/');
await p.tap('#rail [href="/ai"]');
await p.waitFor(550);
const ai=p.frames()[1];
await ai.waitForSelector('#send');
await ai.evaluate(()=>{
 const real=window.fetch;
 const encoder=new TextEncoder();
 window.fetch=function(path,o){
   if(path!=='/api/ai')return real(path,o);
   let index=0;
   const body=new ReadableStream({start(c){
     const id=setInterval(()=>{
       const d=index===99?'\n```html\n<h2 id="demo">Local HTML</h2>\n```\n':'**第 '+index+' 行** '+('浏览器长回答测试 '.repeat(8))+'\n\n';
       c.enqueue(encoder.encode('data: '+JSON.stringify({t:'text',d})+'\n\n'));
       if(++index===100){clearInterval(id);c.enqueue(encoder.encode('data: {"t":"end"}\n\n'));c.close()}
     },40);
   }});
   return Promise.resolve(new Response(body));
 };
 document.getElementById('text').value='回答';document.getElementById('send').click();
});
await p.waitFor(1000);
await p.tap('#expand');
await ai.evaluate(()=>window.scrollTo(0,0));
await p.waitFor(700);
assert.equal(await ai.evaluate(()=>window.scrollY),0);
await p.tap('#expand');
await ai.waitForFunction(()=>!document.querySelector('#send').hidden,{timeout:15000});
await ai.evaluate(()=>Array.from(document.querySelectorAll('button')).find(b=>b.textContent==='在工作台编辑 HTML').click());
await p.waitFor(600);
const studio=p.frames().find(f=>f.url().includes('/studio'));
await studio.waitForFunction(()=>document.querySelector('#htmlSource').value.includes('Local HTML'));
const previous=p.frames().length;
await studio.evaluate(()=>document.getElementById('runHtml').click());
await p.waitFor(400);
const app=p.frames().find(f=>f.url()==='about:srcdoc');
assert.equal(await app.$eval('#demo',e=>e.textContent),'Local HTML');
assert(await app.evaluate(()=>{try{return !parent.document}catch(e){return true}}));
await p.evaluate(()=>Array.from(document.querySelectorAll('button')).find(b=>b.textContent==='返回').click());
assert.equal(p.frames().length,previous);assert(app.isDetached());
assert.deepEqual(errors,[]);
console.log('PASS synthetic 100 SSE chunks, scroll, navigation, Studio handoff, opaque sandbox, exit');
}finally{await b.close()}
})().catch(e=>{console.error(e);process.exit(1)})
