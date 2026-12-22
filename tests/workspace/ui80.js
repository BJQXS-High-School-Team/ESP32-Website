const pp=require('puppeteer-core'),assert=require('assert'),fs=require('fs');
const D=process.argv[2],url='http://127.0.0.1:8099/';
(async()=>{
const b=await pp.launch({executablePath:'/tmp/c80',args:['--disable-gpu','--no-sandbox']});
try{
const p=await b.newPage(),errors=[];
console.log(await b.version());
p.on('pageerror',e=>{console.error(e.message.slice(0,180));errors.push(e.message)});
const wait=t=>new Promise(r=>setTimeout(r,t));
const go=async path=>{await p.goto(url+path);await wait(200)};
for(const [width,height] of [[960,600],[834,360]]){
 await p.setViewport({width,height,hasTouch:true});
 for(const name of ['play','studio','ai','apps','']){
  await go(name);
  await p.screenshot({path:D+'/'+(name||'home')+'-'+width+'.png'});
 }
}
const c=await p.target().createCDPSession();
async function swipe(x,y){
 for(let i=0;i<13;i++){
  await c.send('Input.dispatchTouchEvent',{type:i?'touchMove':'touchStart',touchPoints:[{x,y:y-14*i}]});
  await wait(18);
 }
 await c.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]});await wait(350);
}
await swipe(25,300);
const scroll=await p.$eval('#rail',e=>e.scrollTop);
console.log('rail',scroll);assert(scroll>30);
await wait(800);await p.$eval('#rail',e=>e.scrollTop=0);await wait(350);
await p.evaluate(()=>{window.tapCount=0;document.getElementById('expand').addEventListener('click',()=>tapCount++)});
for(let i=0;i<200;i++)await p.touchscreen.tap(26,20);
await wait(250);console.log('rail taps',await p.evaluate(()=>tapCount));assert.equal(await p.evaluate(()=>tapCount),200);
assert(await p.$eval('#expand',e=>e.getAttribute('aria-expanded')==='false'));
for(let i=0;i<100;i++){
 const path=i%2?'studio':'ai';
 await p.tap('#rail a[href="/'+path+'"]');
 assert.equal(await p.$eval('.front iframe',e=>e.getAttribute('src')),'/'+path);
 if(i===15){
  await c.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[{x:23,y:140}]});
  await c.send('Input.dispatchTouchEvent',{type:'touchCancel',touchPoints:[]});
  await p.evaluate(()=>['blur','pageshow'].forEach(t=>dispatchEvent(new Event(t))));
  for(let h of [202,360])await p.setViewport({width:834,height:h,hasTouch:true});
 }
}
console.log(await p.evaluate(()=>window.workspaceStats));
assert.equal(await p.evaluate(()=>document.querySelectorAll('.desk-window:not([hidden])').length),1);
await go('ai');await p.tap('#sessionsBtn');await wait(500);
await swipe(120,270);
console.log('session',await p.$eval('#sessList',e=>e.scrollTop));
assert(await p.$eval('#sessList',e=>e.scrollTop>20));await p.tap('#sessClose');
for(const file of fs.readdirSync('games').filter(x=>x.endsWith('.html')&&x!=='arcade.html')){
 const game=file.split('.')[0];
 await go('play/'+game);
 const f=p.frames()[1];
 const report=await f.evaluate(()=>{
  const visible=e=>{let r=e.getBoundingClientRect();return r.width&&r.height&&r.right<=innerWidth&&getComputedStyle(e).visibility!=="hidden"&&!e.disabled};
  let buttons=Array.from(document.querySelectorAll('button,[role=button],.cta')).filter(visible);
  let btn=buttons.find(e=>/开\s*始|加入对战|试玩|本地|人机|START|练习|单机|挑战/i.test(e.textContent))||buttons[0];
  if(btn)btn.scrollIntoView({block:'center'});
  let r=btn&&btn.getBoundingClientRect();
  return [innerWidth,innerHeight,document.documentElement.scrollHeight,btn?btn.textContent.trim().slice(0,20):'',r?r.x+r.width/2:395,r?r.y+r.height/2:180];
 });
 console.log(game,report);
 await p.touchscreen.tap(report[4],report[5]);await wait(250);await p.touchscreen.tap(390,220);
 await p.screenshot({path:D+'/'+game+'.png'});
 await Promise.all([p.waitForNavigation({timeout:5000}),p.tap('.play-exit')]);
 assert.equal(p.frames().length,1);
}
assert.deepEqual(errors,[]);
console.log('PASS');
}finally{await b.close()}
})().catch(e=>{console.error(e);process.exit(1)})
