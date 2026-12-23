// Local fixtures only. No portal session or external server required.
const {chromium} = require('playwright');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const shim = fs.readFileSync('include/GatewayShim.h','utf8').split('R"GATEWAY(')[1].split(')GATEWAY"')[0];
const base = 'https://origin.test/list/start?q=old';
const gateway = url => '/__ifly/web?u=' + encodeURIComponent(url);
(async () => {
  const browser = await chromium.launch({executablePath:process.env.CHROME_PATH});
  try {
    const page = await browser.newPage({viewport:{width:834,height:360},hasTouch:true});
    const errors=[], requests=[];
    page.on('pageerror',e=>errors.push(e.message));
    page.setDefaultTimeout(4000);
    await page.route('**/*',route=>{
      const req=route.request();
      const url=new URL(req.url());
      requests.push([url.pathname+url.search,req.method(),req.postData()]);
      if(url.hostname!=='board.test') return route.abort();
      if(req.isNavigationRequest()) return route.fulfill({contentType:'text/html',body:
        '<!doctype html><base href="/https://origin.test/list/"><script>window.__gwUp="'+base+'";</script>'+shim+
        '<a href="?q=next#item" id="next">Next</a><a href="/web" data-board-home id="home">Home</a>'+
        '<form action="/search"><input name="u" value="a+b"><button formaction="/find">Find</button></form>'+
        '<img data-srcset="data:image/png;base64,AAAA 1x, ../hero.png 2x"><div data="state"></div>'});
      return route.fulfill({json:{ok:true}});
    });
    await page.goto('http://board.test'+gateway(base));
    assert.equal(await page.getAttribute('#next','href'),gateway('https://origin.test/list/start?q=next')+'#item');
    assert.equal(await page.getAttribute('#home','href'),'/web');
    assert.equal(await page.getAttribute('img','data-srcset'),'data:image/png;base64,AAAA 1x, /https://origin.test/hero.png 2x');
    assert.equal(await page.getAttribute('div','data'),'state');
    await page.evaluate(async()=>{
      history.pushState({},'', '/new/start');
      await fetch('data?q=1',{method:'POST',body:'msg'});
      await new Promise((ok,fail)=>{
        const x=new XMLHttpRequest();
        x.open('GET','../info',true);
        x.onload=ok; x.onerror=fail; x.send();
      });
      const a=document.createElement('a');
      a.href='//assets.test/doc#end';
      a.id='later';
      document.body.appendChild(a);
    });
    assert.equal(await page.getAttribute('#later','href'),gateway('https://assets.test/doc')+'#end');
    assert(requests.some(([url,method,data])=>url==='/https://origin.test/new/data?q=1'&&method==='POST'&&data==='msg'));
    assert(requests.some(([url])=>url==='/https://origin.test/info'));
    await page.goBack();
    await page.waitForFunction(url=>window.__gwUp===url,base);
    await page.click('button');
    await page.waitForURL(url=>url.pathname.startsWith('/__ifly/web/'));
    const final=new URL(page.url());
    assert.equal(decodeURIComponent(final.pathname.slice('/__ifly/web/'.length)),'https://origin.test/find');
    assert.equal(final.searchParams.get('u'),'a+b');
    assert.deepEqual(errors,[]);
    console.log('PASS gateway browser navigation, forms, picture candidates, history, fetch and XHR');
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
