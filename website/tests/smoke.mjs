// Run against the local preview. No real files, peripherals or remote devices are accessed.
import {createRequire} from 'node:module';
import assert from 'node:assert/strict';
import {packages,links} from '../src/ui.mjs';
const pw=createRequire(import.meta.url)(process.env.PW_MODULE||'playwright');
const engine=process.argv[2]||'chromium';
const browser=engine==='edge'?await pw.chromium.launch({channel:'msedge'}):await pw[engine].launch();
const site=process.env.PREVIEW_URL||'http://127.0.0.1:4173';
const errors=[];
try{
  const page=await browser.newPage({viewport:{width:1440,height:900}});
  page.setDefaultTimeout(5000);
  page.on('pageerror',err=>errors.push(err.toString()));
  page.on('response',r=>{if(r.status()>=400)errors.push(r.status()+' '+r.url())});
  const home=site+'/zh-hans/';
  const go=async url=>{
    const response=await page.goto(url);
    assert(response.ok()||response.status()===304,url+' HTTP '+response.status());
    if(response.status()===304)console.log(engine,'revalidated cached page',url);
    await page.waitForSelector('main h1');
    await page.evaluate(()=>document.fonts.ready);
  };
  const scroll=async y=>{
    await page.evaluate(top=>scrollTo({top,behavior:'instant'}),y);
    await page.evaluate(()=>new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(()=>requestAnimationFrame(done)))));
  };
  await go(home);
  await page.waitForFunction(()=>document.querySelector('.stage').style.getPropertyValue('--width'));
  const measure=()=>page.evaluate(()=>{
    const stage=document.querySelector('.stage');
    const title=document.querySelector('.pitch h1');
    return {height:document.querySelector('.hero').offsetHeight,left:title.getBoundingClientRect().left,
      font:parseFloat(getComputedStyle(title).fontSize),nav:document.querySelector('.brandbar').offsetHeight,
      alpha:['--intro','--chrome','--label'].map(k=>Number(stage.style.getPropertyValue(k)))};
  });
  const first=await measure();
  assert.equal(first.height,2610);
  assert.equal(first.nav,46);
  assert(Math.abs(first.left-130)<1&&Math.abs(first.font-135.36)<.1);
  await page.mouse.move(1090,420);await page.mouse.down();
  await page.mouse.move(700,460,{steps:3});await page.mouse.up();
  await scroll(1402);
  assert.deepEqual((await measure()).alpha,[0,1,1]);
  await scroll(0);
  assert.deepEqual((await measure()).alpha,[1,0,0]);
  console.log(engine,'WebGL, desktop geometry and bidirectional scrolling OK');
  for(const [width,height] of [[1280,720],[768,1024],[390,844],[320,568],[844,390]]){
    await page.setViewportSize({width,height});
    await scroll(0);
    assert(await page.evaluate(()=>document.body.scrollWidth<=innerWidth+1 && document.querySelector('.brandbar').getBoundingClientRect().right<=document.querySelector('.tools').getBoundingClientRect().left),String(width));
  }
  await page.emulateMedia({reducedMotion:'reduce',colorScheme:'light'});
  await page.setViewportSize({width:1440,height:900});
  await page.waitForSelector('#intro:not(.live)');
  assert.equal(await page.locator('main section').count(),14);
  await page.locator('#theme').click();
  assert.equal(await page.getAttribute('html','data-mode'),'dark');
  await page.locator('summary').focus();
  await page.keyboard.press('Enter');
  assert(await page.locator('.language-menu').isVisible());
  await page.keyboard.press('Escape');
  assert(!await page.locator('.language-menu').isVisible());
  const ok=await page.evaluate(()=>{
    const q=s=>document.querySelector(s);
    const click=s=>q(s).click();
    const states={};
    click('.device:last-child');
    states.device=q('.device:last-child').style.getPropertyValue('--rank')==='0';
    click('[data-tabs=view] button:last-child');
    click('[data-focus=explorer]');
    states.dock=q('.desk.fused')?.dataset.focused==='explorer';
    click('[data-tabs=screens] button:last-child');
    states.display=q('.monitors').dataset.screen==='2';
    click('.check input');
    states.conflict=!q('.flowing>div:last-child').hidden;
    click('.switch'); // Revoke viewing, input must stay off.
    states.revoke=q('.permission button').disabled;
    click('.switch');
    document.querySelectorAll('.switch')[1].click();
    click('.permission button');
    states.pause=!q('output span:last-child').hidden;
    click('.console button');
    states.workspace=!!q('.console.restored');
    click('.move');
    states.transfer=!!q('.transfer.sent');
    click('.payload');
    states.back=!q('.transfer.sent');
    click('[data-tabs=route] button:last-child');
    states.relay=!!q('.routes.relay');
    click('[data-tabs=settings] button:last-child');
    states.settings=!q('.detail>div:last-child').hidden;
    const pairs=[...document.querySelectorAll('[data-pair]')];
    states.matrix=pairs.length===9&&pairs.every(b=>{
      b.click();
      return b.getAttribute('aria-label').includes(q('.pair-detail strong').textContent)
        && q('.pair-detail p').hidden===(b.dataset.pair!=='01');
    });
    return states;
  });
  for(const [name,valid] of Object.entries(ok))assert(valid,name);
  console.log(engine,'viewports, keyboard, theme and',Object.keys(ok).length,'demo states OK');
  await page.locator('.payload').scrollIntoViewIfNeeded();
  const tile=await page.locator('.payload').boundingBox();
  await page.mouse.move(tile.x+24,tile.y+19);
  await page.mouse.down();
  await page.mouse.move(tile.x+tile.width*1.75,tile.y+19,{steps:4});
  await page.mouse.up();
  assert(await page.isVisible('.transfer.sent'));
  await go(home+'download/#win');
  await page.waitForSelector('#win[open]');
  await page.keyboard.press('Escape');
  await page.waitForFunction(()=>!location.hash&&document.activeElement.dataset.os==='win');
  assert.equal(await page.getAttribute('html','data-mode'),'dark');
  await page.setViewportSize({width:320,height:568});
  for(const lang of ['zh-hans','zh-hant','en']){
    for(const path of ['','guide/','compatibility/','download/','privacy/']){
      await go(site+'/'+lang+'/'+path);
      if(path==='download/'){
        for(const key of ['mac','win','linux']){
          await page.locator('[data-os="'+key+'"]').click();
          const dialog=page.locator('#'+key+'[open]');
          assert.equal(await dialog.locator('a.btn:not(.alt)').getAttribute('href'),packages[key]);
          assert.deepEqual(await dialog.locator('.package-links a').evaluateAll(as=>as.map(a=>a.href)),[links.release,packages.checksums]);
          assert(await dialog.evaluate(el=>el.scrollWidth<=el.clientWidth+1),lang+'/'+key+' overflow');
          await dialog.locator('button.close').click();
        }
      }
      const result=await page.evaluate(()=>({
        width:document.body.scrollWidth,
        outside:[...document.querySelectorAll('main h1,main h2,main h3,main button:not([inert]),footer nav')].filter(el=>{
          const r=el.getBoundingClientRect();
          return r.left< -1||r.right>innerWidth+1;
        }).map(el=>el.textContent.trim().slice(0,30))
      }));
      assert.deepEqual(result,{width:320,outside:[]},lang+'/'+path+' '+JSON.stringify(result));
    }
  }
  await page.emulateMedia({reducedMotion:'no-preference'});
  await page.route('**/media/folds.svg',r=>r.abort());
  await go(home);
  await page.waitForSelector('#intro:not(.live) .hero-window');
  await page.unroute('**/media/folds.svg');
  await page.addInitScript(()=>{HTMLCanvasElement.prototype.getContext=()=>null});
  await go(home);
  await page.waitForSelector('#intro:not(.live) .hero-window');
  const basic=await browser.newPage({javaScriptEnabled:false});
  await basic.goto(home);
  assert(await basic.isVisible('#intro:not(.live) .hero-window'));
  assert(await basic.isVisible('#fusion h2'));
  await basic.close();
  assert.deepEqual(errors,[]);
  console.log(engine,'15 localized pages, 9 download dialogs, download focus, drag, image failure, no WebGL, no JavaScript OK');
}finally{
  await browser.close();
}
