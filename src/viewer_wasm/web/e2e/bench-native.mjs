// node e2e/bench-native.mjs <baseline-executable> <candidate-executable>
import { chromium } from '@playwright/test';
import { spawn, execFileSync } from 'node:child_process';
import { once } from 'node:events';
import { createWriteStream } from 'node:fs';
import { mkdtemp, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { createInterface } from 'node:readline';
import { finished } from 'node:stream/promises';

const binaries = process.argv.slice(2).map(path => resolve(path));
if (binaries.length < 1 || binaries.length > 2) throw new Error('Pass one or two native csvzall executables');

async function generate(path, count) {
  const stream = createWriteStream(path);
  stream.write('row,series,value,description\n');
  for (let row = 0; row < count; row++) {
    if (!stream.write(`r-${row},group-${row % 5},${row + 1},description-${row}\n`)) await once(stream, 'drain');
  }
  stream.end();
  await finished(stream);
}

async function residentBytes(pid) {
  if (process.platform === 'win32') {
    return Number(execFileSync('powershell.exe', ['-NoProfile', '-Command', `(Get-Process -Id ${pid}).WorkingSet64`], { windowsHide: true }));
  }
  if (process.platform === 'linux') {
    const status = await readFile(`/proc/${pid}/status`, 'utf8');
    return Number(/^VmRSS:\s+(\d+) kB$/m.exec(status)[1]) * 1024;
  }
  return Number(execFileSync('ps', ['-o', 'rss=', '-p', String(pid)])) * 1024;
}

async function measure(browser, binary, path, expectedRows) {
  const page = await browser.newPage();
  const start = performance.now();
  const viewer = spawn(binary, ['view', path, '--edit', '--startup-json', '--no-open'], { windowsHide: true });
  const exit = once(viewer, 'exit');
  const lines = createInterface({ input: viewer.stdout });
  try {
    const [line] = await Promise.race([
      once(lines, 'line', { signal: AbortSignal.timeout(30000) }),
      exit.then(([code]) => { throw new Error(`Viewer exited before startup, status ${code}`); }),
    ]);
    const readyMs = performance.now() - start;
    await page.goto(JSON.parse(line).url, { waitUntil: 'domcontentloaded' });
    const cell = page.getByRole('gridcell', { name: 'r-0', exact: true });
    await cell.waitFor();
    await page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
    const populatedMs = performance.now() - start;
    const firstPageBytes = await residentBytes(viewer.pid);
    await page.waitForFunction(count => {
      const expected = count.toLocaleString() + ' rows';
      return document.querySelector('#record-count')?.textContent.startsWith(expected);
    }, expectedRows);
    const cleanBytes = await residentBytes(viewer.pid);
    const editStart = performance.now();
    await cell.dblclick();
    await page.locator('.ag-cell-inline-editing input').fill('changed-first');
    await page.keyboard.press('Enter');
    await page.locator('.csvzall-edited-cell').filter({ hasText: 'changed-first' }).waitFor();
    const editMs = performance.now() - editStart;
    return { readyMs, populatedMs, editMs, firstPageBytes, cleanBytes, editedBytes: await residentBytes(viewer.pid) };
  } finally {
    lines.close();
    viewer.kill();
    await exit;
    await page.close();
  }
}

const dir = await mkdtemp(join(tmpdir(), 'csvzall-bench-'));
const browser = await chromium.launch();
try {
  for (const rows of [100000, 500000]) {
    const path = join(dir, 'measurements.csv');
    await generate(path, rows);
    for (let pair = 0; pair < 4; pair++) {
      const order = pair % 2 ? [...binaries].reverse() : binaries;
      for (const binary of order) {
        const result = await measure(browser, binary, path, rows);
        console.log(JSON.stringify({ rows, pair, binary, ...result }));
      }
    }
  }
} finally {
  await browser.close();
  await rm(dir, { recursive: true, force: true });
}
