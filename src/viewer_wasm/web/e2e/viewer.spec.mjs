import { expect, test } from '@playwright/test';
import { readFile } from 'node:fs/promises';

test('hosted grids use upright text for data and named headers', async ({ page, baseURL, colorScheme }) => {
  // A host theme switches the grid from auto-dark to the Alpine base class.
  await page.setContent(`<iframe src="${baseURL}" width="960" height="600"></iframe>`);
  const viewer = page.frameLocator('iframe');
  await page.locator('iframe').evaluate((frame, mode) => {
    frame.contentWindow.postMessage({
      source: 'obsidian-csvzall', type: 'theme', version: 1, mode, variables: {},
    }, '*');
  }, colorScheme);
  await expect(viewer.locator('html')).toHaveAttribute('data-csvzall-host-theme', colorScheme);
  await viewer.locator('#file-input').setInputFiles({
    name: 'series.csv', mimeType: 'text/csv', buffer: Buffer.from('Series,Value\nNorth,24\nSouth,18\n'),
  });
  await expect(viewer.getByRole('gridcell', { name: 'North' })).toHaveCSS('font-style', 'normal');
  await expect(viewer.getByRole('columnheader', { name: 'Series' }).locator('.ag-header-cell-text'))
    .toHaveCSS('font-style', 'normal');
});

test('opens a CSV in the grid @screenshots', async ({ page }, testInfo) => {
  await page.goto('/');
  await page.locator('#file-input').setInputFiles({
    name: 'measurements.csv',
    mimeType: 'text/csv',
    buffer: Buffer.from([
      'Date,Series,Value',
      '2026-01-05,North,24',
      '2026-01-05,South,18',
      '2026-01-06,North,27',
      '2026-01-06,South,21',
    ].join('\n')),
  });
  await expect(page.getByRole('columnheader', { name: 'Series', exact: true })).toBeVisible();
  await expect(page.getByRole('gridcell', { name: '21', exact: true })).toBeVisible();
  await page.screenshot({
    path: testInfo.outputPath(`viewer-${testInfo.project.name}.png`),
    animations: 'disabled',
    caret: 'hide',
    scale: 'css',
  });
});

test('progressive indexing preserves a live edit and distinguishes generated columns @screenshots', async ({ page }, testInfo) => {
  await page.addInitScript(() => {
    const continuations = [];
    let resumed = false;
    window.resumeCsvIndex = () => {
      resumed = true;
      for (const continueIndex of continuations.splice(0)) continueIndex();
    };
    window.Worker = class extends Worker {
      postMessage(message, options) {
        if (!resumed && message.type === 'advanceIndex') {
          continuations.push(() => super.postMessage(message, options));
          return;
        }
        super.postMessage(message, options);
      }
    };
  });
  const header = 'Name,Column 5,,Value';
  const records = Array.from({ length: 10_000 }, (_, index) =>
    `row-${String(index).padStart(5, '0')},${index},,${index * 2}`);
  const editedIndex = 20;
  records[editedIndex] = 'row-00020,20,"line one\r\nline two",40';
  records[6_500] += ',late value';
  const csv = () => Buffer.from([header, ...records].join('\r\n'));
  const open = (buffer, name = 'records.csv') => page.locator('#file-input').setInputFiles({
    name, mimeType: 'text/csv', buffer,
  });

  await page.goto('/');
  await open(csv());
  const count = page.locator('#record-count');
  const cell = name => page.getByRole('gridcell', { name, exact: true });
  const column = name => page.getByRole('columnheader', { name, exact: true });
  const generated = column('Column 5 (generated)');
  await expect(cell('row-00000')).toBeVisible();
  await expect(count).toHaveText('At least 500 rows, 4 columns');
  await expect(generated).toHaveCount(0);
  await expect(page.locator('#loading-dialog')).toBeHidden();
  await expect(column('(Blank header)')).toBeVisible();
  const screenshot = name => page.screenshot({ path: testInfo.outputPath(`${name}-${testInfo.project.name}.png`),
    animations: 'disabled', caret: 'hide', scale: 'css' });
  await screenshot('first-page');

  const viewport = page.locator('.ag-body-viewport');
  await viewport.evaluate(element => { element.scrollTop = 400; });
  await cell('row-00020').dblclick();
  const editor = page.locator('.ag-cell-inline-editing input');
  await editor.fill('edited row');
  const originalEditor = await editor.elementHandle();
  const scrollTop = await viewport.evaluate(element => element.scrollTop);
  expect(scrollTop).toBeGreaterThan(0);
  await page.evaluate(() => window.resumeCsvIndex());
  await expect(count).toHaveText('10,000 rows, 5 columns');
  await expect(generated).toBeVisible();
  await expect(editor).toBeFocused();
  await expect(editor).toHaveValue('edited row');
  expect(await originalEditor.evaluate(input => input === document.activeElement)).toBe(true);
  await editor.press('Enter');
  await expect(cell('edited row')).toBeVisible();
  await expect(column('Name')).toBeVisible();
  await expect(column('Column 5')).toBeVisible();
  await expect(generated).toBeVisible();
  await expect(generated.locator('.ag-header-cell-text')).toHaveCSS('font-style', 'italic');
  expect(await viewport.evaluate(element => element.scrollTop)).toBe(scrollTop);
  await expect(generated).toHaveAttribute('aria-colindex', '5');
  expect(await column('Column 5').getAttribute('col-id')).not.toBe(await generated.getAttribute('col-id'));
  await screenshot('progressive');

  await cell('edited row').click({ button: 'right' });
  await page.getByRole('menuitem', { name: 'Move Down', exact: true }).click();
  await expect(page.locator(`.ag-center-cols-container [row-index="${editedIndex + 1}"]`).getByText('edited row', { exact: true })).toBeVisible();
  const [download] = await Promise.all([
    page.waitForEvent('download'), page.getByRole('button', { name: 'Download CSV', exact: true }).click(),
  ]);
  const saved = await readFile(await download.path());
  const editedRecord = records[editedIndex].replace('row-00020', 'edited row');
  records[editedIndex] = records[editedIndex + 1];
  records[editedIndex + 1] = editedRecord;
  expect(saved.equals(csv())).toBe(true);
  await expect(page.locator('#status')).toHaveText('Saved records.csv.');

  await open(saved, 'reopened-records.csv');
  await expect(page.locator('#status')).toHaveText('Loaded reopened-records.csv.');
  await expect(count).toHaveText('10,000 rows, 5 columns');
  await viewport.evaluate(element => { element.scrollTop = 400; });
  await expect(cell('edited row')).toBeVisible();
  await expect(generated).toBeVisible();
  await generated.click();
  await expect(generated).toHaveAttribute('aria-sort', 'ascending');
  await generated.click();
  await expect(generated).toHaveAttribute('aria-sort', 'descending');
  await viewport.evaluate(element => { element.scrollTop = 0; });
  await expect(page.locator('.ag-center-cols-container [row-index="0"]').getByText('late value', { exact: true })).toBeVisible();
  await screenshot('generated-sort');
});
