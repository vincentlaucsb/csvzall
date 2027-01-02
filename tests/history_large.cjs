// node tests/history_large.cjs <enabled executable> [screenshot directory]
const { chromium } = require('playwright-core');
const { spawn, execFileSync } = require('node:child_process');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const os = require('node:os');
const exe = path.resolve(process.argv[2]);
const rows = 'weight,description\r\n' + '185,weighted squat\r\n'.repeat(2499999);
assert.equal(rows.length, 50000000);
async function trial(browser, enabled) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'history-bench-'));
  const file = path.join(dir, 'big.csv');
  fs.writeFileSync(file, rows);
  const child = spawn(exe, ['view', file, '--edit', '--no-open', '--startup-json'], {
    windowsHide: true,
    env: { ...process.env, CSVZALL_HISTORY_DIR: enabled ? path.join(dir, 'store') : 'off' },
  });
  child.stderr.resume();
  const p = await browser.newPage({ viewport: { width: 1280, height: 720 } });
  try {
    const url = new URL(
      await new Promise((resolve) =>
        child.stdout.once('data', (buf) => resolve(JSON.parse(buf).url)),
      ),
    );
    const send = async (op, data) => {
      const result = await p.request.post(new URL('/api/' + op, url).href, {
        headers: { 'X-Session-Token': url.searchParams.get('token') },
        data,
        timeout: 60000,
      });
      if (!result.ok()) throw Error(await result.text());
      return result.json();
    };
    const observed = enabled
      ? p.waitForResponse((r) => r.url().endsWith('/api/history'))
      : undefined;
    await p.goto(url.href);
    await p.waitForSelector('#grid .ag-cell');
    await observed;
    const times = [];
    for (const value of ['1850', '186', '187']) {
      await send('edit-cell', { row: 0, column: '@csvzall:0', value });
      const t = performance.now();
      await send('save', {});
      times.push(Math.round(performance.now() - t));
      assert.ok(fs.readFileSync(file, 'utf8').startsWith('weight,description\r\n' + value + ','));
    }
    const peak = () =>
      process.platform === 'win32'
        ? Number(
            execFileSync(
              'powershell.exe',
              ['-NoProfile', '-Command', '(Get-Process -Id ' + child.pid + ').PeakWorkingSet64'],
              { windowsHide: true },
            ),
          )
        : undefined;
    console.log({ enabled, saveResponseMs: times, peakBytes: peak() });
    if (enabled) {
      await p.click('#file-history');
      const nav = p.locator('#history-panel nav button');
      await nav.first().waitFor();
      assert.equal(await nav.count(), 4);
      const previewStart = performance.now();
      await nav.last().click();
      await p.locator('#history-panel .ag-cell').filter({hasText: /^185$/}).first().waitFor();
      console.log({ firstPopulatedPreviewMs: Math.round(performance.now()-previewStart) });
      if (process.argv[3]) await p.screenshot({ path: path.join(process.argv[3], 'large.png') });
      p.on('dialog', (d) => d.accept());
      await Promise.all([p.waitForEvent('load'), p.click('[data-op=restore]')]);
      assert.ok(fs.readFileSync(file, 'utf8') === rows);
      console.log('Restored all 50,000,000 bytes.');
    }
  } finally {
    child.kill();
    await p.close();
    fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5 });
  }
}
(async () => {
  const browser = await chromium.launch({ channel: 'chrome' });
  try {
    await trial(browser, false);
    await trial(browser, true);
  } finally {
    await browser.close();
  }
})().catch((e) => {
  console.error(e.message.split('token=')[0]);
  process.exitCode = 1;
});
