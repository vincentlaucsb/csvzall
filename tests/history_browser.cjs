const { chromium } = require('playwright-core'),
  fs = require('node:fs'),
  os = require('node:os'),
  path = require('node:path'),
  { spawn } = require('node:child_process'),
  assert = require('node:assert/strict');
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hist-')),
  file = path.join(dir, 'weights.csv'),
  db = path.join(dir, 'store'),
  exe = path.resolve(process.argv[2]);
const a = '\ufefflift,weight\r\n"squat, low",185';
fs.writeFileSync(file, a);
let child, browser;
async function open(page) {
  child = spawn(exe, ['view', file, '--edit', '--no-open', '--startup-json'], {
    env: { ...process.env, CSVZALL_HISTORY_DIR: db },
    windowsHide: true,
  });
  child.stderr.resume();
  const url = await new Promise((r) =>
    child.stdout.once('data', (buf) => r(JSON.parse(buf.toString()).url)),
  );
  await page.goto(url);
  await page.waitForSelector('#grid .ag-cell');
  await page.waitForSelector('#file-history');
  const send = async (op, body) => {
    let res = await page.request.post(new URL('/api/' + op, url).href, {
      headers: { 'X-Session-Token': new URL(url).searchParams.get('token') },
      data: body,
    });
    if (!res.ok()) throw Error(await res.text());
    return res.json();
  };
  return send;
}
(async () => {
  browser = await chromium.launch({ channel: 'chrome', headless: true });
  const p = await browser.newPage({ viewport: { width: 1280, height: 720 } });
  p.setDefaultTimeout(7000);
  p.on('pageerror', (e) => {
    console.error(e.message);
    process.exitCode = 1;
  });
  let send = await open(p);
  await send('edit-cell', { row: 0, column: '@csvzall:1', value: '1850' });
  await send('save', {});
  let b = fs.readFileSync(file, 'utf8');
  assert(b.includes('1850'));
  child.kill();
  await new Promise((r) => child.once('exit', r));
  fs.writeFileSync(file, a.replace('185', '200'));
  send = await open(p);
  await p.click('#file-history');
  const nav = p.locator('#history-panel nav button');
  await nav.first().waitFor();
  console.log(await nav.allTextContents());
  await nav.nth(1).click();
  await p.waitForSelector('#history-panel .ag-cell');
  assert((await p.locator('#history-panel .ag-cell').allTextContents()).includes('1850'));
  await p.click('[data-op=compare]');
  await p.waitForFunction(() =>
    document.querySelector('#history-panel output').textContent.includes('difference'),
  );
  if (process.argv[3]) await p.screenshot({ path: process.argv[3] });
  const download = p.waitForEvent('download');
  await p.click('[data-op=export]');
  assert.equal(fs.readFileSync(await (await download).path(), 'utf8'), b);
  p.on('dialog', (d) => d.accept());
  await Promise.all([p.waitForEvent('load'), p.click('[data-op=restore]')]);
  await p.waitForSelector('#file-history');
  assert.equal(fs.readFileSync(file, 'utf8'), b);
  await p.click('#file-history');
  await nav.first().waitFor();
  assert((await nav.first().textContent()).includes('Restore'));
  await nav.last().click();
  const original = p.waitForEvent('download');
  await p.click('[data-op=export]');
  assert.equal(fs.readFileSync(await (await original).path(), 'utf8'), a);
  // The selected document still supports a new preview and export after deletion.
  fs.unlinkSync(file);
  await nav.nth(1).click();
  await p.waitForSelector('#history-panel .ag-cell');
  await nav.last().click();
  await p.locator('#history-panel .ag-cell').filter({hasText:/^185$/}).first().waitFor();
  const missing = p.waitForEvent('download');
  await p.click('[data-op=export]');
  assert.equal(fs.readFileSync(await (await missing).path(), 'utf8'), a);
  assert.equal(fs.existsSync(file), false);
  console.log('preview, compare, export, restore and missing-source recovery OK');
})()
  .catch((e) => {
    console.error(e.message.split('token=')[0]);
    process.exitCode = 1;
  })
  .finally(async () => {
    child?.kill();
    await browser?.close();
    fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5 });
  });
