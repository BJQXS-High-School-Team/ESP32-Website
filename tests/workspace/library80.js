// Browser-side upload and rollback against an in-memory HTTP fixture.
// store_test.py independently exercises the firmware storage implementation.
const pp=require('puppeteer-core'),assert=require('assert');
(async()=>{
 const b=await pp.launch({executablePath:'/tmp/c80',args:['--disable-gpu','--no-sandbox']});
 try{
  const p=await b.newPage();
  await p.goto('http://127.0.0.1:8099/studio');
  await p.evaluate(()=>{
   const orig=window.fetch;
   window.confirm=()=>true;
   let current='',last='';
   window.fetch=async (url,options)=>{
    if(!url.startsWith('/api/html?'))return orig(url,options);
    const q=new URL(url,location.href).searchParams;
    if(q.get('action')==='info')return new Response(JSON.stringify({admin:true,size:current.length,rollback:!!last}));
    if(options.method==='PUT'){
     last=current;current=new TextDecoder().decode(options.body);
     return new Response('{}');
    }
    if(q.get('action')==='rollback'){[current,last]=[last,current];return new Response('{}')}
    return new Response(current);
   };
   document.querySelector('#library').open=true;
  });
  await p.waitForSelector('#htmlAdmin:not([hidden])');
  for(const n of [1,2]){
   await p.evaluate(n=>{
    window.acceptHtml(('<h1>'+n+'</h1>').padEnd(n*1048576,' '));
    document.querySelector('[data-op=put]').click();
   },n);
   await p.waitForFunction(n=>document.querySelector('#htmlNote').textContent.includes(n*1048576+' B'),{},n);
  }
  await p.evaluate(()=>document.querySelector('[data-op=rollback]').click());
  await p.waitForFunction(()=>document.querySelector('#htmlSource').value.length===1048576);
  await p.evaluate(()=>document.querySelector('#runHtml').click());
  await p.waitFor(300);
  const game=p.frames().find(f=>f.url()==='about:srcdoc');
  assert.equal(await game.$eval('h1',n=>n.textContent),'1');
  console.log('PASS Chromium 80 editor: 1 MiB, update 2 MiB, rollback, run. HTTP fixture.');
 }finally{await b.close()}
})().catch(e=>{console.error(e);process.exit(1)})
