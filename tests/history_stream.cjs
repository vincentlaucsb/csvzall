// node tests/history_stream.cjs <executable> <large.csv from history.cpp bench/lazy, db or ref> [baseline|off|paired <old-executable>]
// The 30-revision catalog must be in .history beside large.csv.
const { chromium } = require('playwright-core');
const fs = require('node:fs');
const path = require('node:path');
const { spawn } = require('node:child_process');
const assert = require('node:assert/strict');
const exe = path.resolve(process.argv[2]), file = path.resolve(process.argv[3]);
const mode = process.argv[4];
const original = fs.readFileSync(file);
assert.equal(original.length, 50000000);
const folder = path.join(path.dirname(file), '.history');
async function run(browser, exe, mode) {
  const page = await browser.newPage({viewport:{width:1280,height:720}});
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  const start = performance.now();
  const child = spawn(exe, ['view', file, '--edit', '--no-open', '--startup-json'], {
    windowsHide:true, env:{...process.env,CSVZALL_HISTORY_DIR:mode==='off'?'off':'auto'},
  });
  child.stderr.resume();
  try {
    const url = new URL(await new Promise(resolve =>
      child.stdout.once('data', buf => resolve(JSON.parse(buf).url))));
    const send = async data => {
      const r = await page.request.post(new URL('/api/history',url).href,{
        headers:{'X-Session-Token':url.searchParams.get('token')},data});
      if (!r.ok()) throw Error(await r.text());
      return r.json();
    };
    const painted = async (root, value) => {
      await page.waitForFunction(([selector,text]) =>
        [...document.querySelectorAll(selector+' .ag-cell')].some(c=>c.textContent===text),
        [root,value]);
      await page.evaluate(()=>new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(()=>done()))));
      return Math.round(performance.now());
    };
    await page.goto(url.href);
    const startup = Math.round(await painted('#grid','129') - start);
    if (mode==='off') return console.log({startup});
    await page.click('#file-history');
    const nav = page.locator('#history-panel nav button');
    await nav.first().waitFor();
    assert.equal(await nav.count(),30);
    const list = await send({action:'list'});
    const doc = list.docs.find(d=>d.id===list.active);
    const selection = {doc:doc.id,revision:doc.revisions[13].id};
    const before = fs.readFileSync(path.join(folder,'history.db'));
    const oldFiles = new Set(fs.readdirSync(folder));
    const select = performance.now();
    const response = page.waitForResponse(r=>r.url().endsWith('/api/history') &&
      r.request().postDataJSON().action==='page');
    await nav.nth(16).click();
    const preview = Math.round(await painted('#history-panel','113') - select);
    const first = await (await response).json();
    assert.equal(first.rows.length,200);
    const scratch = fs.readdirSync(folder).filter(f=>f.endsWith('.csv') && !oldFiles.has(f))
      .reduce((n,f)=>n+fs.statSync(path.join(folder,f)).size,0);
    console.log(JSON.stringify({mode,startup,preview,scratch,metrics:first.metrics}));
    if (mode==='baseline' || mode==='timing') return;
    assert.equal(scratch,0);
    assert.equal(first.count,null);
    if (first.metrics) {
      const m=first.metrics;
      assert.equal(m.source,0);
      assert.ok(m.decoded-m.base>0 && m.decoded-m.base<=1024*1024);
      assert.equal(m.entries,m.base?2:1);
      assert.equal(m.verified,m.base?1:0);
    }
    const grid = page.locator('#history-panel .ag-body-viewport');
    await grid.hover();
    for(let i=0;i<5;++i) await page.mouse.wheel(0,3000);
    const block = offset=>send({action:'page',...selection,offset});
    assert.equal((await block(120000)).rows[0][0],'185');
    const tail = await block(2499950);
    assert.equal(tail.count,2499999);
    assert.equal(tail.rows.length,49);
    assert.deepEqual((await block(0)).rows,first.rows);
    await page.evaluate(()=>{
      const buttons=document.querySelectorAll('#history-panel nav button');
      for(const i of [0,5,29]) buttons[i].click();
    });
    await painted('#history-panel','100');
    await page.click('[data-op=compare]');
    await page.waitForFunction(()=>document.querySelector('#history-panel output').textContent.includes('difference'));
    const download=page.waitForEvent('download');
    await page.click('[data-op=export]');
    const data=fs.readFileSync(await (await download).path());
    const expected=Buffer.from(original);
    Buffer.from('100,weighted squat\r\n'+'185,weighted squat\r\n'.repeat(29)).copy(expected,20);
    assert.ok(expected.equals(data));
    await page.click('[data-op=close]');
    await page.waitForSelector('#history-panel .ag-cell',{state:'detached'});
    assert.ok(original.equals(fs.readFileSync(file)));
    assert.ok(before.equals(fs.readFileSync(path.join(folder,'history.db'))));
    assert.deepEqual((await send({action:'list'})).docs,list.docs);
    assert.deepEqual(errors,[]);
  } finally {
    await page.close();
    child.kill();
  }
}
(async()=>{
  const browser = await chromium.launch({channel:'chrome'});
  try {
    for(let i=0;i<4;++i) {
      if (mode === 'paired') {
        const pair = [[path.resolve(process.argv[5]),'baseline'],[exe,'timing']];
        for (const args of (i % 2 ? pair.reverse() : pair)) await run(browser,...args);
      } else await run(browser,exe,mode);
    }
  }
  finally {await browser.close();}
})().catch(e=>{console.error(e.message.split('token=')[0]);process.exitCode=1;});
