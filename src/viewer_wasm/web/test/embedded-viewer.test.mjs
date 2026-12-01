import test from 'node:test';
import assert from 'node:assert/strict';
import { build } from 'vite';
import { fileURLToPath } from 'node:url';
import { runInNewContext } from 'node:vm';
import { existsSync, readFileSync } from 'node:fs';
import { webcrypto } from 'node:crypto';

test('failed WASM saves release temporary files and streams and keep original bytes', {
  skip: !existsSync(new URL('../src/generated/csvzall_viewer_wasm.wasm', import.meta.url)),
}, async () => {
  const scriptUrl = new URL('../src/generated/csvzall_viewer_wasm.js', import.meta.url);
  const source = readFileSync(scriptUrl, 'utf8').replaceAll('import.meta.url', JSON.stringify(scriptUrl.href))
    .replace('export default createCsvzallViewerModule;', 'createCsvzallViewerModule;');
  const factory = runInNewContext(source, {
    window: {}, URL, fetch, console, performance, TextDecoder, TextEncoder, atob,
    WebAssembly, ArrayBuffer, Uint8Array, setTimeout, clearTimeout, crypto: webcrypto,
  });
  const engine = await factory({ wasmBinary: readFileSync(new URL('../src/generated/csvzall_viewer_wasm.wasm', import.meta.url)) });
  const original = 'name,note\na,text\n';
  engine.FS.writeFile('/sample.csv', original);
  const view = engine.CsvViewData.open('/sample.csv');
  try {
    view.setCsvOptions(',', '', true);
    view.editCell(0, 'note', 'comma,value');
    let rejected = false;
    try { view.save(); }
    catch (error) {
      rejected = true;
      try { assert.match(engine.getExceptionMessage(error)[1], /requires quoting/); }
      finally { engine.decrementExceptionRefcount(error); }
    }
    assert.equal(rejected, true);
    assert.deepEqual(Array.from(engine.FS.readdir('/')).filter(name => name.includes('.csvzall-save-')), []);
    assert.equal(engine.FS.streams.filter(stream => stream?.path?.includes('.csvzall-save-')).length, 0);
    assert.equal(engine.FS.readFile('/sample.csv', { encoding: 'utf8' }), original);
    view.setCsvOptions(',', '"', true);
    view.save();
    assert.match(engine.FS.readFile('/sample.csv', { encoding: 'utf8' }), /"comma,value"/);
  } finally { view.delete(); }
});

test('embedded build contains its worker and engine while the standalone release keeps split assets', {
  skip: !existsSync(new URL('../src/generated/csvzall_viewer_wasm.wasm', import.meta.url))
    ? 'Build the WASM core and run npm run copy:wasm for this integration check.' : false,
}, async () => {
  for (const mode of ['embedded', 'production']) {
    const result = await build({
      configFile: fileURLToPath(new URL('../vite.config.js', import.meta.url)),
      root: fileURLToPath(new URL('../', import.meta.url)), mode, logLevel: 'silent',
      build: { write: false },
    });
    const outputs = result.output;
    const main = outputs.find(file => file.type === 'chunk' && file.isEntry).code;
    if (mode === 'embedded') {
      assert.equal(outputs.some(file => file.fileName.endsWith('.wasm')), false);
      const worker = outputs.find(file => /csv-worker.*\.js$/.test(file.fileName));
      const html = outputs.find(file => file.fileName === 'index.html').source;
      assert.ok(html.includes(`rel="csvzall-worker" href="./${worker.fileName}"`));
      assert.match(main, /new Worker/);
      assert.doesNotMatch(main, /data:application\/wasm;base64,/);
      const workerSource = Buffer.from(worker.source).toString('utf8');
      const engine = workerSource.match(/data:application\/wasm;base64,([A-Za-z0-9+/=]+)/);
      assert.ok(engine, 'the shared worker script must carry its real WASM engine');
      assert.ok(WebAssembly.validate(Buffer.from(engine[1], 'base64')));
      let receive;
      const pending = new Map();
      const self = {
        location: { href: 'blob:app://obsidian.md/worker' },
        addEventListener(type, listener) { if (type === 'message') receive = listener; },
        postMessage(message) { pending.get(message.id)(message); },
      };
      // Match Electron workers which expose process even though this is a
      // browser-only runtime. Exercise the real compiled engine and CSV I/O.
      runInNewContext(workerSource, {
        self, location: self.location, process: { versions: { node: '24.0.0' } },
        WorkerGlobalScope: class {}, navigator: { userAgent: 'Chrome/140.0.0.0' },
        URL, fetch, console, performance, TextDecoder, TextEncoder, atob,
        WebAssembly, ArrayBuffer, Uint8Array, setTimeout, clearTimeout, crypto: webcrypto,
      });
      let id = 0;
      const request = (type, payload = {}) => new Promise(resolve => {
        pending.set(++id, resolve);
        receive({ data: { id, type, payload } });
      });
      const initialized = await request('init');
      assert.equal(initialized.ok, true, initialized.error);
      const opened = await request('open', { name: 'test.csv', buffer: new TextEncoder().encode('id,title\n1,hello\n').buffer });
      assert.equal(opened.ok, true, opened.error);
      assert.equal(opened.result.rowCount, 1);
      const rows = await request('readRows', { offset: 0, limit: 1 });
      assert.equal(rows.result.rows[0][1], 'hello');
      const check = async (type, payload) => {
        const reply = await request(type, payload);
        assert.equal(reply.ok, true, reply.error);
        return reply.result;
      };
      const embeddedNul = 'préfixe\0🌿끝';
      const leadingBom = '\ufeffA value with a literal leading BOM';
      await check('open', { name: 'unicode.csv', buffer: new TextEncoder().encode(
        `id,note\na,${embeddedNul}\nb,${leadingBom}\n`).buffer });
      const unicode = await check('readRows', { offset: 0, limit: 2 });
      assert.ok(Array.isArray(unicode.rows));
      assert.ok(Array.isArray(unicode.rows[0]));
      assert.equal(unicode.rows[0][1], embeddedNul);
      assert.equal(unicode.rows[1][1], leadingBom);
      const unicodeSorted = await check('readRows', { offset: 0, limit: 2,
        sortColumn: unicode.columnIds[0], sortDirection: 'desc' });
      assert.deepEqual(Array.from(unicodeSorted.rowIds), [1, 0]);
      assert.equal(unicodeSorted.rows[0][1], leadingBom);
      assert.equal(unicodeSorted.rows[1][1], embeddedNul);
      const savedText = async () => {
        const saved = await check('prepareSave');
        await check('finishSave', { saveId: saved.saveId, commit: true });
        return new TextDecoder('utf-8', { ignoreBOM: true }).decode(new Uint8Array(saved.buffer, saved.byteOffset, saved.byteLength));
      };
      const sortableCsv = 'id,score\nalpha,10\nbeta,2\ngamma,2\n';
      const sortable = await check('open', { name: 'sorting.csv', buffer: new TextEncoder().encode(sortableCsv).buffer });
      const score = sortable.columnIds[1];
      const readSorted = (offset, limit, sortDirection = 'asc') =>
        check('readRows', { offset, limit, sortColumn: score, sortDirection });
      const firstPage = await readSorted(0, 2);
      const lastPage = await readSorted(2, 2);
      assert.deepEqual(Array.from(firstPage.rowIds), [1, 2]);
      assert.deepEqual(Array.from(lastPage.rowIds), [0]);
      assert.equal(firstPage.rows[0][0], 'beta');
      assert.equal(await savedText(), sortableCsv);
      const beta = firstPage.rowIds[0];
      assert.equal((await check('editCell', { rowIndex: beta, column: 'score', value: '25' })).edited, true);
      assert.equal((await check('editCell', { rowIndex: beta, column: 'id', value: 'beta' })).edited, false);
      await check('insertRow', { values: ['draft', 'text'] });
      assert.deepEqual(Array.from((await readSorted(0, 2)).rowIds), [1, 2]);
      assert.deepEqual(Array.from((await readSorted(2, 2)).rowIds), [0, 3]);
      assert.deepEqual(Array.from((await readSorted(0, 4, 'desc')).rowIds), [0, 1, 2, 3]);
      const changes = JSON.parse(JSON.stringify((await readSorted(0, 4)).changes));
      assert.deepEqual(changes, [
        { rowId: 1, inserted: false, columns: ['score'], columnIds: [score] },
        { rowId: 3, inserted: true, columns: [], columnIds: [] },
      ]);
      const rejectedSave = await check('prepareSave');
      assert.deepEqual(Array.from((await readSorted(0, 4)).rowIds), [1, 2, 0, 3]);
      await check('finishSave', { saveId: rejectedSave.saveId, commit: false });
      assert.deepEqual(Array.from((await readSorted(0, 4)).rowIds), [1, 2, 0, 3]);
      assert.deepEqual(JSON.parse(JSON.stringify((await readSorted(0, 4)).changes)), changes);

      assert.equal((await check('editCell', { rowIndex: beta, column: 'score', value: '2' })).edited, false);
      assert.equal((await readSorted(0, 2)).changes.length, 0);
      await check('editCell', { rowIndex: beta, column: 'score', value: '25' });
      await check('editCell', { rowIndex: 3, column: 'score', value: '1' });
      assert.equal(await savedText(), 'id,score\nalpha,10\nbeta,25\ngamma,2\ndraft,1\n');
      assert.deepEqual(Array.from((await readSorted(0, 4)).rowIds), [3, 2, 0, 1]);
      assert.equal((await readSorted(0, 4)).changes.length, 0);
      for (const value of ["'hello'", "'semi;colon'", "'pipe|value'", "'it''s'", "O'Brien"]) {
        const csv = `name,note\na,${value}\n`;
        const opened = await check('open', { name: 'literal.csv', buffer: new TextEncoder().encode(csv).buffer });
        assert.equal(opened.csvOptions.quote, '"');
        assert.equal((await check('readRows', { offset: 0, limit: 1 })).rows[0][1], value);
        assert.equal(await savedText(), csv);
      }
      for (const quote of ["'", '~']) {
        await check('open', { name: 'ambiguous.csv', buffer: new TextEncoder().encode("name,note\na,O'Brien~literal\n").buffer });
        await check('csvOptions', { delimiter: ',', quote, hasHeaders: true });
        const saved = await check('prepareSave');
        const savedBytes = new Uint8Array(saved.buffer, saved.byteOffset, saved.byteLength);
        await check('open', { name: 'ambiguous.csv', buffer: savedBytes.slice().buffer });
        await check('readCsvOptions', { delimiter: ',', quote, hasHeaders: true });
        assert.equal((await check('readRows', { offset: 0, limit: 1 })).rows[0][1], "O'Brien~literal");
        assert.equal(await savedText(), new TextDecoder().decode(savedBytes));
        await check('editCell', { rowIndex: 0, column: 'name', value: 'changed' });
        const rejected = await request('readCsvOptions', { delimiter: ';', quote: '"', hasHeaders: false });
        assert.equal(rejected.ok, false);
        assert.match(rejected.error, /Save or reset changes/);
        assert.equal((await check('readRows', { offset: 0, limit: 1 })).rows[0][0], 'changed');
        await check('reset');
        const invalid = await request('csvOptions', { delimiter: ',', quote: ',', hasHeaders: true });
        assert.equal(invalid.ok, false);
        assert.match(invalid.error, /must differ/);
        assert.equal((await check('readRows', { offset: 0, limit: 1 })).rows[0][0], 'a');
      }
      for (const delimiter of [',', ';', '\t', '|']) {
        for (const quote of ['"', "'"]) {
          for (const bom of ['', '\ufeff']) {
            const csv = `${bom}name${delimiter}note\r\nalice${delimiter}${quote}two${delimiter}values${quote}\r\n`;
            const opened = await check('open', { name: 'dialect.csv', buffer: new TextEncoder().encode(csv).buffer });
            assert.equal(opened.csvOptions.delimiter, delimiter);
            assert.equal(opened.csvOptions.quote, quote);
            assert.equal(opened.csvOptions.bom, !!bom);
            assert.equal(await savedText(), csv);
            await check('editCell', { rowIndex: 0, column: 'name', value: 'edited' });
            const headerless = await check('csvOptions', { delimiter, quote, hasHeaders: false });
            assert.equal(headerless.columns.join(','), 'A,B');
            assert.equal(headerless.rowCount, 2);
            assert.equal((await check('readRows', { offset: 1, limit: 1 })).rows[0][0], 'edited');
            assert.equal(await savedText(), csv.replace('alice', 'edited'));
            await check('csvOptions', { delimiter: ',', quote: '"', hasHeaders: false });
            const converted = await savedText();
            assert.ok(converted.startsWith(`${bom}name,note\r\n`));
            assert.ok(!converted.includes('A,B'));
            await check('deleteRow', { row: 1 });
            await check('deleteRow', { row: 0 });
            assert.equal(await savedText(), bom);
            assert.equal((await check('insertRow', { row: 0, values: ['again', ''] })).rowCount, 1);
            assert.equal(await savedText(), `${bom}again,\r\n`);
          }
        }
      }
      for (const delimiter of ['\t', ';']) {
        const contents = `name, role\nAlice, admin${delimiter}London\nBob${delimiter}Paris\nCarol${delimiter}Rome\nDan${delimiter}Berlin\n`;
        const opened = await check('open', { name: 'later-fields.csv', buffer: new TextEncoder().encode(contents).buffer });
        assert.equal(opened.csvOptions.delimiter, delimiter);
        assert.equal(opened.csvOptions.hasHeaders, true);
        assert.deepEqual(Array.from(opened.columns), ['name, role', 'Column 2']);
        assert.deepEqual(Array.from(opened.generatedColumns), [false, true]);
        const expected = [['Alice, admin', 'London'], ['Bob', 'Paris'], ['Carol', 'Rome'], ['Dan', 'Berlin']];
        assert.equal(JSON.stringify((await check('readRows', { offset: 0, limit: 100 })).rows), JSON.stringify(expected));
        assert.equal(await savedText(), contents);
        assert.equal(JSON.stringify((await check('readRows', { offset: 0, limit: 100 })).rows), JSON.stringify(expected));
      }
      const sparse = await check('open', { name: 'sparse.tsv', buffer: new TextEncoder().encode('cargo\tdestination\nGlitter\tMoon\nThunder\tCloud\tEXTRA\nSpoon\n').buffer });
      assert.equal(sparse.csvOptions.delimiter, '\t');
      assert.equal(sparse.csvOptions.hasHeaders, true);
      assert.equal(sparse.rowCount, 3);
      const ragged = await check('open', { name: 'ragged.tsv', buffer: new TextEncoder().encode('Column 3\tb\n1\t2\n3\t4\tEXTRA\n5\t6\n').buffer });
      assert.equal(ragged.csvOptions.hasHeaders, true);
      assert.deepEqual(Array.from(ragged.columns), ['Column 3', 'b', 'Column 3']);
      assert.deepEqual(Array.from(ragged.generatedColumns), [false, false, true]);
      assert.notEqual(ragged.columnIds[0], ragged.columnIds[2]);
      assert.equal(ragged.rowCount, 3);
      const expected = [['1', '2', ''], ['3', '4', 'EXTRA'], ['5', '6', '']];
      assert.equal(JSON.stringify((await check('readRows', { offset: 0, limit: 100 })).rows), JSON.stringify(expected));
      for (let i = 0; i < expected.length; ++i) {
        assert.equal(JSON.stringify((await check('readRows', { offset: i, limit: 1 })).rows[0]), JSON.stringify(expected[i]));
      }
      await check('editCell', { rowIndex: 0, column: ragged.columnIds[2], value: 'c' });
      assert.equal(await savedText(), 'Column 3\tb\n1\t2\tc\n3\t4\tEXTRA\n5\t6\n');
      assert.deepEqual(Array.from((await check('readRows', { offset: 0, limit: 1 })).rows[0]), ['1', '2', 'c']);
    } else {
      assert.equal(outputs.filter(file => file.fileName.endsWith('.wasm')).length, 1);
      assert.equal(outputs.filter(file => /csv-worker.*\.js$/.test(file.fileName)).length, 1);
      assert.doesNotMatch(main, /data:application\/wasm;base64,/);
    }
  }
});
