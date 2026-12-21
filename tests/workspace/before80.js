const pp=require('puppeteer-core'),fs=require('fs');
(async()=>{
 const b=await pp.launch({executablePath:'/tmp/c80',args:['--disable-gpu','--no-sandbox']});
 try{
 const p=await b.newPage();
 await p.setRequestInterception(true);
 p.on('request',req=>{
  const path=new URL(req.url()).pathname.slice(1)||'index.html',file='/tmp/www-before/'+path;
  if(path.startsWith('api/'))return req.respond({contentType:'application/json',body:'{"ap":{"clients":2},"heap":{"free":123456},"ok":true}'});
  if(!fs.existsSync(file))return req.respond({status:404,body:''});
  req.respond({contentType:(file.endsWith('.css')?'text/css':file.endsWith('.js')?'application/javascript':'text/html')+';charset=utf-8',body:fs.readFileSync(file)});
 });
 for(const [width,height] of [[960,600],[834,360]]){
  await p.setViewport({width,height,hasTouch:true});
  for(const name of ['play','studio','ai','apps','']){
   await p.goto('http://127.0.0.1:8099/'+name);
   await p.waitFor(350);
   await p.screenshot({path:process.argv[2]+'/'+(name||'home')+'-'+width+'.png'});
  }
 }
 await p.tap('.desk-shortcuts a[href="/ai"]');
 const rect=await (await p.$('.win-caption')).boundingBox();
 await p.mouse.move(rect.x+10,rect.y+10);await p.mouse.down();
 console.log(await p.evaluate(()=>{dispatchEvent(new Event('blur'));return [document.querySelector('.desk-layer').className,getComputedStyle(document.querySelector('iframe')).pointerEvents]}));
 await p.mouse.up();
 }finally{await b.close()}
})().catch(e=>{console.error(e);process.exit(1)})
