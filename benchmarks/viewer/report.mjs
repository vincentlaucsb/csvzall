// Print the paired medians for a results directory as Markdown.
import assert from 'node:assert/strict';
import { readFile, readdir } from 'node:fs/promises';
import { join } from 'node:path';

const directory = process.argv[2];
if (!directory) throw new Error('Usage: node report.mjs <results-directory>');

function median(values) {
  assert.ok(values.every(Number.isFinite));
  values.sort((a, b) => a - b);
  const mid = Math.floor(values.length / 2);
  return values.length % 2 ? values[mid] : (values[mid - 1] + values[mid]) / 2;
}

const timings = ['firstPaintMs', 'indexedMs', 'maxFrameGapMs', 'longFrames', 'settleMs', 'editMs',
  'saveMs', 'structuralSaveMs', 'cleanMiB'];
const memory = ['indexedMiB', 'savedMiB', 'structuralMiB'];
const reports = [];
for (const file of (await readdir(directory)).filter(f => f.endsWith('.json')).sort()) {
  const data = JSON.parse((await readFile(join(directory, file), 'utf8')).replace(/^\uFEFF/, ''));
  const { results, pairs } = data;
  assert.ok(pairs > 0 && results.length === pairs * 2, file);
  const groups = ['before', 'after'].map(variant => {
    const samples = results.filter(r => r.variant === variant).sort((a, b) => a.pair - b.pair);
    assert.deepEqual(samples.map(r => r.pair), Array.from({ length: pairs }, (_, i) => i), file);
    return samples;
  });
  reports.push({ file, ...data, groups });
}
assert.ok(reports.length, 'No benchmark results in ' + directory);
for (const metrics of [timings, memory]) {
  const runs = reports.filter(r => Boolean(r.memoryOnly) === (metrics === memory));
  if (!runs.length) continue;
  const header = ['Run', 'Rows', 'Pairs', ...metrics];
  console.log('| ' + header.join(' | ') + ' |');
  console.log('| ' + header.map(() => '---').join(' | ') + ' |');
  for (const { file, rows, pairs, groups, target } of runs) {
    const cells = metrics.map(key => {
      if (key === 'cleanMiB' && target !== 'native') return '—';
      if (key === 'longFrames') return groups.map(group => group.reduce((n, r) => n + r.longFrames, 0)).join(' → ');
      return groups.map(group => median(group.map(r => r[key])).toFixed(1)).join(' → ');
    });
    console.log('| ' + ['[' + file + '](' + file + ')', rows, pairs, ...cells].join(' | ') + ' |');
  }
  console.log();
}
