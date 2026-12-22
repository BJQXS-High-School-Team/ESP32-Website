const pp=require('puppeteer-core'),sleep=ms=>new Promise(r=>setTimeout(r,ms));
(async()=>{
const kind=process.argv[2],n=Number(process.argv[3]);
const b=await pp.launch({executablePath:'/tmp/c80',args:['--disable-gpu','--no-sandbox','--allow-loopback-in-peer-connection','--disable-features=WebRtcHideLocalIpsWithMdns','--disable-background-timer-throttling','--disable-renderer-backgrounding']});
try{
console.log(await b.version(),kind,n);
const rows=[];
for(let i=0;i<n;i++){
 let p=await b.newPage();p.on('pageerror',e=>console.log('ERROR',e.message.slice(0,120)));
 await p.setViewport({width:834,height:360,hasTouch:true});
 await p.goto('http://127.0.0.1:8099/apps#run0');
 await p.waitForSelector('iframe');
 await sleep(450);
 let f=p.frames()[1];
 await f.waitForSelector('#espLan',{timeout:5000});
 await f.evaluate(i=>{document.querySelector('#espLan').click();document.querySelector('section input[placeholder="昵称"]').value='PAD'+i},i);
 rows.push(f);
 if(i===0){
   await sleep(400);await f.evaluate(k=>document.querySelector('#'+k+' button').click(),kind);await sleep(800);
   console.log(await f.evaluate(k=>document.getElementById(k).innerText,kind));
 }
}
await sleep(300);
await Promise.all(rows.slice(1).map(f=>f.evaluate(k=>document.querySelector('#'+k+' span button:first-child').click(),kind)));
for(let t=0;t<65;t++){
 await sleep(1000);
 const states=await Promise.all(rows.map(f=>f.evaluate(k=>document.getElementById(k).lastChild.textContent,kind)));
 console.log(states);
 if(states[0].includes(n+' 人')&&states.slice(1).every(s=>s.startsWith('已连接')&&s.includes(n+' 人'))){console.log('PASS');await rows[0].evaluate(k=>document.querySelectorAll('#'+k+' button')[1].click(),kind);await sleep(500);return}
}
throw Error('failed to connect');
}finally{await b.close()}
})().catch(e=>{console.error(e);process.exit(1)})
