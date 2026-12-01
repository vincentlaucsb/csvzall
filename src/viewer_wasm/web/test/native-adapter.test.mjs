import assert from 'node:assert/strict';
import { test } from 'node:test';
import { createNativeAdapter } from '../../../viewer/modules/adapters/native.mjs';

test('an unaccepted index response cannot replace the schema cached after a mutation', async () => {
  let deliverIndex;
  const pending = new Promise(resolve => { deliverIndex = resolve; });
  const before = { columns: ['name', 'size'], totalRows: 500, indexComplete: false };
  const after = { columns: ['name'], totalRows: 650, indexComplete: true };
  let current = before;
  const adapter = createNativeAdapter({ token: 'test', windowRef: { location: { origin: 'http://localhost' } },
    fetchRef: async ({ pathname }) => {
      let data;
      if (pathname === '/api/schema') data = current;
      else if (pathname === '/api/index') data = await pending;
      else if (pathname === '/api/delete-column') { current = after; data = {}; }
      else if (pathname === '/api/insert-row') data = { totalRows: 651 };
      else assert.fail(`Unexpected request: ${pathname}`);
      return { ok: true, text: () => JSON.stringify(data) };
    },
  });
  await adapter.request('init');
  const observation = adapter.request('advanceIndex');
  assert.deepEqual((await adapter.request('deleteColumn', { column: 'size' })).columns, ['name']);
  deliverIndex({ ...before, totalRows: 650, indexComplete: true });
  await observation;
  assert.deepEqual(await adapter.request('insertRow', { values: ['added'] }),
    { ...after, totalRows: 651, rowCount: 651 });
});
