// Run with Playwright. The page and QR encoder are the firmware sources.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const { chromium } = require('playwright');
function literal(file, tag) {
  return fs.readFileSync('src/'+file+'.cpp','utf8').split('R"'+tag+'(')[1].split(')'+tag+'"')[0];
}
const pageHtml = literal('MusicPage','HTML')
  .replace('@@UIHEAD@@','<meta name="viewport" content="width=device-width,initial-scale=1"><style>'+literal('UiKit','CSS')+'</style>')
  .replace(/@@\w+@@/g,'');
const desktop = fs.readFileSync('src/DesktopPage.cpp','utf8');
assert.match(desktop, /\{"\/music", "音乐", "music", "\w+", false, true, true\}/);
const icon = fs.readFileSync('src/UiKit.cpp','utf8').match(/strcmp\(name, "music"\)\) return "([^"]+)"/)[1];
const link = '<a class="desk-app" href="/music" data-window><span class="app-symbol"><svg><path d="'+icon+'"/></svg></span><span class="app-label">音乐</span></a>';
const desktopHtml = '<html><head>'+literal('DesktopPage','CSS')+
  literal('DesktopPage','HTML').replace('@@PINNED@@',link).replace('@@CATALOG@@',link).replace(/@@\w+@@/g,'')+
  literal('DesktopPage','JS');
const qr = literal('QrJs','QRJS');
(async function(){
  const browser = await chromium.launch({executablePath:process.env.CHROME_PATH});
  try {
    const page = await browser.newPage({viewport:{width:375,height:800}});
    page.setDefaultTimeout(5000);
    const errors = [], posted = [], leases = [];
    let recRequests=0;
    let retry = false, signed = false, cache = {state:'idle'}, slow = true, replace = false;
    page.on('pageerror',e=>errors.push(e.message));
    await page.addInitScript(()=>{
      HTMLMediaElement.prototype.play = function(){ this.dataset.play = this.src; return Promise.resolve(); };
      HTMLMediaElement.prototype.load = function(){ delete this.dataset.play; };
    });
    await page.route('**/*', async route=>{
      const req = route.request(), url = new URL(req.url()), op = url.pathname.split('/').pop();
      const json = data=>route.fulfill({json:data});
      if(op==='desktop') return route.fulfill({contentType:'text/html; charset=utf-8',body:desktopHtml});
      if(op==='recommendations'){
        ++recRequests;
        return json({ok:true,source:signed?'daily':'public',more:false,
          playlists:[{id:'55',name:signed?'每日精选':'热门歌单',reason:'推荐 <好听>',count:3}]});
      }
      if(op==='playlists'){
        const next=Number(url.searchParams.get('offset'));
        return json({ok:true,more:!next,next:next+1,playlists:[{id:next?'45':'44',name:next?'空歌单':'我的 <周末>',saved:!!next,count:next?0:3}]});
      }
      if(op==='playlist'){
        const id=url.searchParams.get('id'), offset=Number(url.searchParams.get('offset'));
        if(id==='45') return json({ok:true,total:0,order:[],songs:[],next:0,more:false});
        if(id==='46') return json({ok:false,msg:'无法读取歌单'});
        if(id==='47') await new Promise(resolve=>setTimeout(resolve,450));
        const order=offset?['93']:['91','92'];
        return json({ok:true,name:'我的 <周末>',total:3,more:!offset,next:offset?3:2,order,
          songs:order.slice().reverse().map(id=>({id,name:'曲目'+id,artist:'歌手'}))});
      }
      if(op==='music') return route.fulfill({contentType:'text/html; charset=utf-8',body:pageHtml});
      if(op==='qr.js') return route.fulfill({contentType:'application/javascript',body:qr});
      if(op==='status') return json({logged_in:signed,nick:'测试用户',stored:true,cache});
      if(op==='qr'){
        if(!url.searchParams.has('key')) return json({ok:true,key:'test',url:'https://music.163.com/login?codekey=test'});
        signed = true; return json({ok:true,state:'ok'});
      }
      if(op==='search'){
        const offset = +url.searchParams.get('offset');
        return json({ok:true,limit:1,more:!offset,songs:[{id:String(3000000000+offset),name:'歌曲'+offset,artist:'甲 / 乙',dur:61}]});
      }
      if(op==='song'){
        const first = url.searchParams.get('id')==='3000000000';
        if(first && slow){ slow=false; await new Promise(resolve=>setTimeout(resolve,350)); }
        return json({ok:true,trial:!first,lrc:'[00:01.2][00:02.5]歌词'});
      }
      if(op==='cache'){
        if(url.searchParams.has('keep')) leases.push(url.searchParams.get('keep'));
        if(req.method()==='POST'){
          const body=req.postDataJSON(); posted.push(body);
          cache={state:'ready',id:body.id};
          return json({state:'downloading',id:body.id,got:posted.length===1 ? 49152 : 1,total:3000000,elapsed_ms:300});
        }
        if(cache.state==='ready' && !retry){ retry=true; return route.abort(); }
        return json(replace ? {state:'ready',id:'42'} : cache);
      }
      if(op==='logout'){ signed=false; cache={state:'idle'}; return json({ok:true}); }
      return route.fulfill({status:204});
    });
    await page.goto('http://board.test/music');
    await page.waitForFunction(()=>document.querySelector('#loginState').textContent==='未登录');
    await page.click('#recTab');
    await page.waitForSelector('#recSource:has-text("公开推荐")');
    await page.click('#results .mu-entry');
    await page.waitForSelector('#searchMsg:has-text("请先登录")');
    await page.click('#qrBtn');
    await page.waitForSelector('#accountBox');
    assert.equal(await page.locator('#qrImg canvas').count(),1);
    assert.match(await page.textContent('#accountText'),/测试用户/);
    await page.waitForSelector('#recSource:has-text("每日推荐")');
    assert.match(await page.textContent('#results'),/每日精选.*推荐 <好听>/);
    await page.click('#reloadRecs');
    await page.waitForSelector('#results .mu-entry');
    assert.equal(recRequests,3);
    await page.click('#results .mu-entry');
    await page.waitForSelector('#trackRow:not([hidden])');
    await page.click('#backLists');
    assert.equal(await page.getAttribute('#recTab','aria-pressed'),'true');
    assert.equal(recRequests,3);
    await page.click('#findTab');
    await page.fill('#kw','歌曲');
    await page.click('#searchBtn'); await page.click('#more');
    await page.waitForSelector('#results li:nth-child(2)');
    await page.click('#results button'); await page.click('#next');
    await page.waitForSelector('#au[data-play*="id=3000000001"]');
    const firstSrc=await page.getAttribute('#au','src');
    assert.match(await page.textContent('#cacheState'),/下载中.*KiB/);
    await page.waitForFunction(()=>document.querySelector('#cacheState').textContent==='可播放');
    assert.equal(await page.getAttribute('#au','src'),firstSrc);
    assert(retry);
    assert.match(await page.textContent('#now'),/试听/);
    assert.equal(await page.locator('#lrc li').count(),2);
    assert.deepEqual(posted,[{id:'3000000001',title:'歌曲1 — 甲 / 乙'}]);
    await page.click('#mode'); assert(await page.locator('#au').evaluate(el=>el.loop));
    await page.click('#mode'); await page.click('#prev');
    await page.waitForSelector('#au[data-play*="id=3000000000"]');
    await page.dispatchEvent('#au','ended');
    await page.waitForFunction(()=>document.querySelector('#playMsg').textContent.includes('正在缓冲'));
    replace=true;
    await page.waitForFunction(()=>document.querySelector('#playMsg').textContent.includes('其他歌曲'));
    assert.equal(await page.getAttribute('#au','src'),null);
    replace=false;
    await page.click('#listsTab');
    await page.waitForSelector('#results .mu-entry');
    assert.match(await page.textContent('#results'),/我的 <周末>/);
    await page.click('#more');
    await page.click('#results li:nth-child(2) .mu-entry');
    await page.waitForSelector('#searchMsg:has-text("暂无可播放")');
    assert(await page.isDisabled('#playAll'));
    await page.click('#backLists');
    await page.click('#results .mu-entry');
    await page.waitForSelector('#results li:nth-child(2)');
    assert.equal(await page.textContent('#results li:first-child .mu-name'),'曲目91');
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
    await page.click('#playAll');
    await page.waitForSelector('#au[data-play*="id=91"]');
    await page.click('#next');
    await page.waitForSelector('#au[data-play*="id=92"]');
    await page.click('#findTab');
    await page.dispatchEvent('#au','ended');
    await page.waitForSelector('#au[data-play*="id=93"]');
    assert(await page.isDisabled('#next'));
    assert.match(await page.textContent('#results'),/歌曲0/);
    await page.click('#listsTab');
    await page.fill('#listId','https://music.163.com/#/playlist?id=46&userid=1');
    await page.click('#openList');
    await page.waitForSelector('#searchMsg:has-text("无法读取歌单")');
    await page.click('#backLists');
    await page.fill('#listId','47');
    await page.click('#openList');
    await page.click('#backLists');
    await page.waitForTimeout(500);
    assert(await page.isVisible('#results .mu-entry'));
    await page.click('#results li:first-child button:last-child');
    await page.waitForSelector('#au[data-play*="id=91"]');
    await page.click('#recTab');
    await page.click('#results li:first-child button:last-child');
    await page.waitForSelector('#trackRow:not([hidden])');
    await page.waitForSelector('#au[data-play*="id=91"]');
    await page.click('#logoutBtn'); await page.waitForSelector('#loginForm');
    assert.equal(await page.locator('#results li').count(),0);
    assert.equal(await page.textContent('#queueInfo'),'');
    await page.click('#recTab');
    await page.waitForSelector('#recSource:has-text("公开推荐")');
    assert.doesNotMatch(await page.textContent('#results'),/每日精选/);
    signed=true;
    await page.clock.install();
    await page.setViewportSize({width:1280,height:800});
    await page.goto('http://board.test/desktop');
    await page.click('#deskStart');
    await page.click('.desk-menu-apps a[href="/music"]');
    assert.deepEqual(errors,[]);
    assert.equal(await page.locator('iframe').count(),1);
    await page.frameLocator('iframe[title="音乐"]').locator('#listsTab').waitFor();
    assert.equal(await page.locator('.desk-shortcuts a[href="/music"] svg path').count(),1);
    assert.deepEqual(errors,[]);
    // No actual audio. Model a playing element while the workspace hides the frame.
    const music=page.frameLocator('iframe[title="音乐"]');
    await music.locator('#recTab').click();
    await music.locator('#results li:first-child button:last-child').click();
    const player=music.locator('#au[data-play*="id=91"]');
    await player.waitFor();
    const src=await player.getAttribute('src');
    await player.evaluate(el=>Object.defineProperty(el,'paused',{value:false}));
    await page.click('.front [data-action=min]');
    await page.waitForSelector('.front',{state:'hidden'});
    await page.clock.runFor(136000);
    assert.deepEqual(leases.slice(-3),['91','91','91']);
    await page.click('.desk-task');
    assert.equal(await player.getAttribute('src'),src);
    await page.setViewportSize({width:375,height:800});
    await page.click('#homeLink');
    assert.equal(await page.locator('iframe').count(),1);
    await page.click('.desk-shortcuts a[href="/music"]');
    assert.equal(await player.getAttribute('src'),src);
    await player.dispatchEvent('ended');
    await music.locator('#au[data-play*="id=92"]').waitFor();
    await page.click('#closeApp');
    assert.equal(await page.locator('iframe').count(),0);
    assert.deepEqual(errors,[]);
    console.log('Music browser checks passed');
  } finally { await browser.close(); }
})().catch(e=>{ console.error(e); process.exitCode=1; });
