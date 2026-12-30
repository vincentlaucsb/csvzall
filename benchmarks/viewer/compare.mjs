// Run against built executables or production Vite directories. See README.md.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createHash } from 'node:crypto';
import { once } from 'node:events';
import { mkdtemp, readFile, readdir, rm, writeFile } from 'node:fs/promises';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { cpus, platform, release, tmpdir } from 'node:os';
import { extname, join, resolve } from 'node:path';
import { createInterface } from 'node:readline';
import { generate, residentBytes } from './fixture.mjs';

const require = createRequire(new URL('../../src/viewer_wasm/web/package.json', import.meta.url));
const { chromium, webkit, devices } = require('@playwright/test');
const [target, before, after, count = '100000', repeats = '4'] = process.argv.slice(2);
const rows = Number(count), pairs = Number(repeats);
const native = target === 'native', ios = target === 'webkit', mobile = target === 'mobile' || ios;
const memoryOnly = !native && process.env.CSVZALL_BENCH_HEAP === '1';
if (!['native', 'wasm', 'mobile', 'webkit'].includes(target) || !before || !after ||
    !Number.isSafeInteger(rows) || rows < 2000 || !Number.isSafeInteger(pairs) || pairs < 1) {
  throw new Error('Usage: node compare.mjs native|wasm|mobile|webkit <before> <after> [rows >= 2000] [pairs]');
}
const sha = bytes => createHash('sha256').update(bytes).digest('hex');
const browser = await (ios ? webkit : chromium).launch();
const dir = await mkdtemp(join(tmpdir(), 'csvzall-document-'));
const file = join(dir, 'measurements.csv');
const profiles = { before: resolve(before), after: resolve(after) };
const server = createServer();
const assets = new Map();
const results = [];
const viewport = mobile ? devices[ios ? 'iPhone 13' : 'Pixel 7'] : { viewport: { width: 1280, height: 800 } };

// Only instrument the in-memory worker served in separate diagnostic runs.
// Chromium exposes the module's linear memory through its instance exports.
function captureMemory() {
  for (const method of ['instantiate', 'instantiateStreaming']) {
    const instantiate = WebAssembly[method];
    WebAssembly[method] = async (...args) => {
      const result = await instantiate(...args);
      const instance = result.instance ?? result;
      globalThis.benchmarkMemory = Object.values(instance.exports).find(v => v instanceof WebAssembly.Memory);
      return result;
    };
  }
}

// The host already owns a buffer before the iframe is created. Transfer it
// at ready, acknowledge the exact request and retain the bytes for verification.
async function launchWeb(page, variant) {
  await page.goto('http://127.0.0.1:' + server.address().port + '/host');
  const start = await page.evaluate(async ({ variant, mobile }) => {
    const buffer = await (await fetch('/fixture')).arrayBuffer();
    const iframe = document.createElement('iframe');
    iframe.style = 'position:fixed;inset:0;width:100%;height:100%;border:0';
    const send = (msg, transfer = []) => iframe.contentWindow.postMessage(
      { source: 'obsidian-csvzall', ...msg }, location.origin, transfer);
    addEventListener('message', ({ source, data }) => {
      if (source !== iframe.contentWindow || data?.source !== 'csvzall-wasm-viewer') return;
      if (data.type === 'ready') {
        send({ type: 'open-file', name: 'measurements.csv', buffer,
          hostUi: { version: 1, mobile } }, [buffer]);
      } else if (data.type === 'save-file') {
        window.saved = new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
        send({ type: 'save-result', requestId: data.requestId, success: true });
      }
    });
    const t = performance.timeOrigin + performance.now();
    iframe.src = '/' + variant + '/index.html';
    document.body.append(iframe);
    return t;
  }, { variant, mobile });
  await page.waitForSelector('iframe');
  return { start, frame: page.frames().find(f => f.parentFrame()) };
}

async function measure(variant, path, input, expected) {
  if (native) await writeFile(file, input);
  const page = await browser.newPage({ ...viewport, locale: 'en-US', serviceWorkers: 'block' });
  let viewer, exit, frame, start;
  const sample = {};
  try {
    if (native) {
      start = performance.timeOrigin + performance.now();
      viewer = spawn(path, ['view', file, '--edit', '--startup-json', '--no-open'], { windowsHide: true });
      exit = once(viewer, 'exit');
      const lines = createInterface({ input: viewer.stdout });
      const [line] = await Promise.race([
        once(lines, 'line', { signal: AbortSignal.timeout(30000) }),
        exit.then(([code]) => { throw new Error('Viewer exited before startup, status ' + code); }),
      ]);
      lines.close();
      sample.readyMs = performance.timeOrigin + performance.now() - start;
      await page.goto(JSON.parse(line).url, { waitUntil: 'domcontentloaded' });
      frame = page.mainFrame();
    } else {
      ({ start, frame } = await launchWeb(page, variant));
      await frame.waitForURL('**/index.html', { waitUntil: 'domcontentloaded' });
    }
    // A matching data cell must be in the viewport for a paint opportunity.
    Object.assign(sample, await frame.evaluate(async ({ start, rows }) => {
      const tick = () => new Promise(resolve => requestAnimationFrame(resolve));
      const now = () => performance.timeOrigin + performance.now() - start;
      const until = async predicate => {
        while (!predicate()) {
          if (now() > 60000) throw new Error('Timed out waiting for ' + predicate);
          await tick();
        }
      };
      const cell = i => document.querySelector('.ag-center-cols-container [row-index="' + i + '"] .ag-cell');
      await until(() => cell(0)?.textContent === 'r-0' && cell(0).getBoundingClientRect().height > 0);
      if (document.querySelector('#loading-dialog[open]')) throw new Error('Loading dialog obscures first page');
      await tick();
      const firstPaintMs = now();
      const label = () => document.querySelector('#record-count')?.textContent;
      await until(() => label()?.includes('rows,'));
      const progressive = label().startsWith('At least');
      await until(() => label()?.startsWith(rows.toLocaleString() + ' rows'));
      const indexedMs = now();
      const view = document.querySelector('.ag-body-viewport');
      let last = performance.now(), maxFrameGapMs = 0, longFrames = 0;
      const frame = async () => {
        await tick();
        const current = performance.now();
        maxFrameGapMs = Math.max(maxFrameGapMs, current - last);
        if (current - last > 50) longFrames++;
        last = current;
      };
      let finalScroll;
      for (let i = 1; i <= 24; i++) {
        if (i === 24) finalScroll = performance.now();
        view.scrollTop = (view.scrollHeight - view.clientHeight) * i / 24;
        await frame();
      }
      while (cell(rows - 1)?.textContent !== 'r-' + (rows - 1)) {
        if (performance.now() - finalScroll > 10000) throw new Error('Final row never populated');
        await frame();
      }
      await frame();
      const settleMs = performance.now() - finalScroll;
      view.scrollTop = 0;
      await until(() => cell(0)?.textContent === 'r-0');
      return { firstPaintMs, progressive, indexedMs, maxFrameGapMs, longFrames, settleMs };
    }, { start, rows }));
    if (rows >= 100000) assert.ok(sample.progressive, 'The first page did not show a partial count');
    const heap = () => page.workers().find(w => w.url().includes('csv-worker-'))
      .evaluate(() => globalThis.benchmarkMemory.buffer.byteLength / 1048576);
    const indexedMiB = memoryOnly && await heap();
    if (native) sample.cleanMiB = await residentBytes(viewer.pid) / 1048576;
    const cell = frame.getByRole('gridcell', { name: 'r-0', exact: true });
    const edit = performance.now();
    await cell.dblclick();
    sample.doubleClickMs = performance.now() - edit;
    await frame.locator('.ag-cell-inline-editing input').fill('changed-first');
    const commit = performance.now();
    sample.fillMs = commit - edit - sample.doubleClickMs;
    await page.keyboard.press('Enter');
    await frame.locator('.csvzall-edited-cell').filter({ hasText: 'changed-first' }).waitFor();
    const acknowledged = performance.now();
    sample.commitMs = acknowledged - commit;
    sample.editMs = acknowledged - edit;
    async function saveAndVerify(hash) {
      const start = performance.now();
      await frame.evaluate(() => document.querySelector('#save').click());
      await frame.waitForFunction(() => document.querySelector('#save').disabled && !document.body.inert);
      await frame.getByRole('gridcell', { name: 'changed-first', exact: true }).waitFor();
      const elapsed = performance.now() - start;
      const digest = native ? sha(await readFile(file)) : await page.evaluate(async () =>
        Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', window.saved)),
          x => x.toString(16).padStart(2, '0')).join(''));
      assert.equal(digest, hash, 'The saved file differed from the expected edit');
      return elapsed;
    }
    sample.saveMs = await saveAndVerify(expected.sparse);
    const savedMiB = memoryOnly && await heap();
    await frame.getByRole('columnheader', { name: 'row', exact: true }).click({ button: 'right' });
    await frame.getByRole('menuitem', { name: 'Rename Column', exact: true }).click();
    await frame.locator('#rename-column-name').fill('identifier');
    await frame.locator('#rename-column-name').press('Enter');
    await frame.getByRole('columnheader', { name: 'identifier', exact: true }).waitFor();
    sample.structuralSaveMs = await saveAndVerify(expected.structural);
    if (memoryOnly) return { indexedMiB, savedMiB, structuralMiB: await heap() };
    for (const [key, value] of Object.entries(sample)) {
      if (typeof value === 'number') sample[key] = Math.round(value * 10) / 10;
    }
    return sample;
  } finally {
    if (viewer) { viewer.kill(); await exit; }
    await page.close();
  }
}

try {
  await generate(file, rows);
  const input = await readFile(file);
  const edited = input.toString().replace('\nr-0,', '\nchanged-first,');
  const expected = { sparse: sha(edited), structural: sha(edited.replace(/^row,/, 'identifier,')) };
  const binaries = {};
  for (const [variant, path] of Object.entries(profiles)) {
    if (native) binaries[variant] = sha(await readFile(path));
    else {
      const files = ['index.html', ...(await readdir(join(path, 'assets'))).map(f => 'assets/' + f)];
      for (const name of files) {
        let bytes = await readFile(join(path, name));
        if (memoryOnly && name.startsWith('assets/csv-worker-') && name.endsWith('.js')) {
          bytes = Buffer.concat([Buffer.from('(' + captureMemory.toString() + ')();\n'), bytes]);
        }
        assets.set('/' + variant + '/' + name, bytes);
        if (name.endsWith('.wasm')) binaries[variant] = sha(bytes);
      }
    }
  }
  if (!native) {
    assets.set('/host', Buffer.from('<!doctype html><meta name="viewport" content="width=device-width"><body>'));
    assets.set('/fixture', input);
    const mime = { '.html': 'text/html', '.js': 'text/javascript', '.wasm': 'application/wasm', '.css': 'text/css' };
    server.on('request', (req, res) => {
      const body = assets.get(req.url);
      res.writeHead(body ? 200 : 404, { 'content-type': mime[extname(req.url)] ?? 'text/html' });
      res.end(body);
    });
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
  }
  for (let pair = -1; pair < pairs; pair++) {
    for (const variant of pair % 2 ? ['after', 'before'] : ['before', 'after']) {
      const run = await measure(variant, profiles[variant], input, expected);
      console.error(target, pair, variant, JSON.stringify(run));
      if (pair >= 0) results.push({ pair, variant, ...run });
    }
  }
  console.log(JSON.stringify({ target, rows, bytes: input.length, input: sha(input), expected, binaries,
    [browser.browserType().name()]: browser.version(), node: process.version, os: [platform(), release()], cpu: cpus()[0].model,
    viewport: viewport.viewport, memoryOnly, warmupPairs: 1, pairs, results }, null, 2));
} finally {
  server.close();
  await browser.close();
  await rm(dir, { recursive: true, force: true });
}
