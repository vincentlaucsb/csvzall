import { execFileSync } from 'node:child_process';
import { once } from 'node:events';
import { createWriteStream } from 'node:fs';
import { readFile } from 'node:fs/promises';
import { finished } from 'node:stream/promises';

export async function generate(path, count) {
  const stream = createWriteStream(path);
  stream.write('row,series,value,description\n');
  for (let row = 0; row < count; row++) {
    if (!stream.write(`r-${row},group-${row % 5},${row + 1},description-${row}\n`)) await once(stream, 'drain');
  }
  stream.end();
  await finished(stream);
}

export async function residentBytes(pid) {
  if (process.platform === 'win32') {
    return Number(execFileSync('powershell.exe', ['-NoProfile', '-Command', `(Get-Process -Id ${pid}).WorkingSet64`], { windowsHide: true }));
  }
  if (process.platform === 'linux') {
    const status = await readFile(`/proc/${pid}/status`, 'utf8');
    return Number(/^VmRSS:\s+(\d+) kB$/m.exec(status)[1]) * 1024;
  }
  return Number(execFileSync('ps', ['-o', 'rss=', '-p', String(pid)])) * 1024;
}
