const origins = ['Initial snapshot', 'Local save', 'External change', 'Restore', 'Pending · save unconfirmed'];

export function mountHistory(shell) {
  const launch = document.createElement('button');
  launch.textContent = 'File History';
  launch.id = 'file-history';
  document.querySelector('#save').after(launch);
  const dialog = document.createElement('dialog');
  dialog.id = 'history-panel';
  dialog.innerHTML = `
    <style>
      #history-panel {width:min(1000px,92vw); padding:20px; border:1px solid var(--csvzall-border);
        color:var(--csvzall-text-normal); background:var(--csvzall-background-primary);
        border-radius:12px; box-shadow:0 24px 80px #0003; font:14px var(--csvzall-font-family)}
      #history-panel::backdrop {background:#151d3059}
      #history-panel header, #history-panel footer {display:flex; gap:10px; align-items:center; flex-wrap:wrap}
      #history-panel h2 {margin:0 auto 0 0; font-size:19px}
      #history-panel button, #history-panel select {border:1px solid var(--csvzall-border); border-radius:6px;
        background:var(--csvzall-background-primary); color:inherit; padding:7px 11px; font:inherit; cursor:pointer}
      #history-panel button:hover {background:var(--csvzall-background-hover)}
      #history-panel select {display:block; width:100%; margin:10px 0}
      #history-panel main {display:grid;grid-template-columns:minmax(220px,30%) minmax(0,1fr); gap:14px;height:48vh;margin:14px 0}
      #history-panel nav {overflow:auto}
      #history-panel nav button {display:block; text-align:left; width:100%; margin:0 0 6px; line-height:1.6}
      #history-panel nav button[aria-pressed=true] {background:var(--csvzall-background-secondary); border-color:var(--csvzall-accent)}
      #history-panel small {display:block; color:var(--csvzall-text-muted)}
      #history-panel [data-op=restore] {margin-left:auto}
      #history-panel output {display:block;overflow-wrap:anywhere}
    </style>
    <header><h2>File History</h2><button data-op="close">Close</button></header>
    <select aria-label="Saved histories"></select><output></output>
    <main><nav aria-label="Revisions"></nav><div class="ag-theme-alpine-auto-dark"></div></main>
    <footer><button data-op="compare">Compare with disk</button><button data-op="export">Export a copy</button>
      <button data-op="undo">Undo move</button><button data-op="relink">Reconnect history…</button>
      <button data-op="separate">Start separate history</button><button data-op="restore">Restore…</button></footer>`;
  document.body.append(dialog);
  const find = selector => dialog.querySelector(selector);
  const select = find('select'), nav = find('nav'), message = find('output');
  const button = op => find('[data-op=' + op + ']');
  const session = crypto.randomUUID();
  let catalog, grid, revision, controller, listing, serial = 0;
  const current = () => catalog.docs[select.selectedIndex];
  async function request(action, extra = {}, signal) {
    const token = new URLSearchParams(location.search).get('token');
    const response = await fetch('/api/history', { method:'POST', signal, keepalive:action==='release',
      headers:{'X-Session-Token': token, 'Content-Type':'application/json'},
      body:JSON.stringify({action, doc:select.value, revision, session, serial, path:catalog && current()?.path, ...extra}) });
    if (!response.ok) throw new Error(await response.text());
    return action === 'export' ? response.blob() : response.json();
  }
  function report(error) {
    if (error.name !== 'AbortError') message.textContent = error.message;
  }
  function clear() {
    controller?.abort();
    if (controller) request('release').catch(() => {});
    controller = undefined;
    grid?.destroy();
    grid = revision = undefined;
  }
  async function preview(item, target) {
    clear();
    revision = item.id;
    ++serial;
    const {signal} = controller = new AbortController();
    for (const b of nav.children) b.setAttribute('aria-pressed', b === target);
    message.textContent = item.size.toLocaleString() + ' bytes · Read-only preview';
    let first;
    try { first = await request('page', {}, signal); }
    catch (error) { if (!signal.aborted) report(error); return; }
    if (signal.aborted) return;
    const columns = headers => headers.map((headerName,i) =>
      ({headerName, field:String(i), sortable:false, flex:1, minWidth:100}));
    let width = first.headers.length;
    grid = shell.createGrid(find('main > div'), {
      rowModelType:'infinite', cacheBlockSize:200, maxBlocksInCache:4, maxConcurrentDatasourceRequests:1,
      columnDefs:columns(first.headers),
      datasource:{ async getRows(p) {
        try {
          const page = p.startRow ? await request('page',{offset:p.startRow},signal) : first;
          if (signal.aborted) return;
          if (page.headers.length > width) {
            width = page.headers.length;
            grid.setGridOption('columnDefs', columns(page.headers));
          }
          p.successCallback(page.rows,page.count ?? undefined);
        } catch(error) { if (!signal.aborted) { p.failCallback(); report(error); } }
      }}
    });
  }
  function display() {
    clear();
    nav.replaceChildren();
    const doc = current(), active = doc && doc.id === catalog.active;
    button('undo').hidden = !active || !catalog.previous;
    button('restore').hidden = !active || !shell.schema.editable;
    button('relink').hidden = active || !doc || !!catalog.active;
    button('separate').hidden = !!catalog.active || !shell.schema.editable;
    if (!shell.schema.editable) button('undo').hidden = button('relink').hidden = true;
    message.textContent = active && catalog.previous ? 'Previous path · ' + catalog.previous :
      catalog.evidence || 'Source unavailable. Select a revision to preview or export.';
    if (doc?.revisions.some(item => item.origin === 4)) {
      message.textContent += ' · Pending saves are unconfirmed. Check disk before restoring.';
    }
    for (const [i,item] of [...(doc?.revisions ?? [])].reverse().entries()) {
      const b = document.createElement('button');
      b.textContent = (!i && active && item.origin !== 4 ? 'Current · ' : '') + origins[item.origin];
      const detail = document.createElement('small');
      detail.textContent = new Date(item.time).toLocaleString() + ' · #' + item.id;
      b.append(detail);
      b.onclick = () => preview(item,b).catch(report);
      nav.append(b);
    }
  }
  async function refresh(action) {
    if (!dialog.open) return;
    listing?.abort();
    const {signal} = listing = new AbortController();
    const result = await request(action, {}, signal);
    if (signal.aborted || !dialog.open) return;
    catalog = result;
    select.replaceChildren(...catalog.docs.map(doc => {
      const date = doc.revisions.at(-1)?.time;
      const label = (catalog.candidates?.includes(doc.id) ? 'Possible match · ' : '') + (doc.path || doc.id) +
        ' · ' + doc.revisions.length + ' revisions' + (date ? ' · ' + new Date(date).toLocaleString() : '');
      return new Option(label,doc.id);
    }));
    if (catalog.active) select.value = catalog.active;
    else if (catalog.candidates?.length) select.value = catalog.candidates[0];
    display();
  }
  async function act(action) {
    if (action === 'close') return dialog.close();
    if (['undo','relink','separate'].includes(action)) {
      if (confirm('Change the history binding for this file?')) await refresh(action);
      return;
    }
    if (!revision) throw new Error('Select a revision first.');
    const {signal} = controller;
    if (action === 'compare') {
      const r = await request(action, {}, signal);
      if (signal.aborted) return;
      message.textContent = r.equal ? 'Identical to disk' : 'First difference at byte ' + r.offset +
        ' · Revision ' + r.saved + ' bytes · Disk ' + r.disk + ' bytes';
    } else if (action === 'export') {
      const link = document.createElement('a');
      link.download = 'revision-' + revision + '.csv';
      const blob = await request(action, {}, signal);
      if (signal.aborted) return;
      link.href = URL.createObjectURL(blob);
      link.click();
      setTimeout(() => URL.revokeObjectURL(link.href), 30000);
    } else if (action === 'restore') {
      await shell.finishEditing();
      if (signal.aborted) return;
      if (shell.dirty || shell.saving) throw new Error('Save your edits first.');
      if (confirm('Replace this file with revision #' + revision + '? The current bytes will remain in history.')) {
        const result = await request(action,{confirmed:true});
        if (result.warning) alert(result.warning);
        location.reload();
      }
    }
  }
  select.onchange = display;
  dialog.onclose = () => { listing?.abort(); clear(); };
  window.addEventListener('pagehide', clear, {once:true});
  for (const b of dialog.querySelectorAll('[data-op]')) b.onclick = () => {
    const selected = controller;
    act(b.dataset.op).catch(error => { if (selected === controller) report(error); });
  };
  launch.onclick = () => {dialog.showModal(); initial.then(() => refresh('list')).catch(report);};
  const initial = request('observe').then(r => {
    if (r.previous || r.candidates?.length) launch.textContent = 'File History · Review';
  }).catch(e => shell.setStatus(e.message));
}
