const pp=require('puppeteer-core'),assert=require('assert');
(async()=>{
const b=await pp.launch({executablePath:'/tmp/c80',args:['--disable-gpu','--no-sandbox']});
try{
 const p=await b.newPage(),errors=[];
 p.on('pageerror',e=>errors.push(e.message));
 for(const [width,height] of [[834,360],[960,600]]){
  await p.setViewport({width,height,hasTouch:true});
  await p.goto('http://127.0.0.1:8099/apps#run0');
  await p.waitForSelector('iframe');
  const f=p.frames()[1];
  await f.waitForSelector('#espLan');
  await p.waitFor(600);
  const games=await f.evaluate(()=>BlackmiSDK.games.list().map(a=>a.id));
  console.log(width,height,games);
  assert.equal(games.length,16);
  await p.screenshot({path:process.argv[2]+'/blackmi-'+width+'.png'});
  for(const id of ['game-center','messages',...games]){
   await f.evaluate(id=>BlackmiApps.launch(id),id);
   await p.waitFor(130);
   assert(await f.evaluate(id=>BlackmiApps.list().some(a=>a.id===id&&a.running),id),id);
   if(id==='game-center')await p.screenshot({path:process.argv[2]+'/lobby-'+width+'.png'});
   await f.evaluate(id=>BlackmiApps.close(id),id);
  }
  await Promise.all([p.waitForNavigation(),p.evaluate(()=>Array.from(document.querySelectorAll('button')).find(b=>b.textContent==='返回').click())]);
  assert.equal(p.frames().length,1);
 }
 assert.deepEqual(errors,[]);
 console.log('PASS');
}finally{await b.close()}
})().catch(e=>{console.error(e);process.exit(1)})
