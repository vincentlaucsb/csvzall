export function currentGridColumns(api, columns) {
  const knownColumns = new Set(columns);
  const gridColumns = typeof api.getAllDisplayedColumns === 'function'
    ? api.getAllDisplayedColumns().map((column) => column.getColId ? column.getColId() : (column.colId || ''))
    : [];
  const columnIds = gridColumns.length > 0 || typeof api.getColumnState !== 'function'
    ? gridColumns
    : api.getColumnState().map((column) => column.colId);
  return columnIds.filter((column) => knownColumns.has(column));
}

export const sourceRowId = Symbol('_csvzallRowId');
export const insertedRow = Symbol('csvzallInsertedRow');
export const editedColumns = Symbol('csvzallEditedColumns');
export const entryRow = Symbol('csvzallEntryRow');

export function makeEntryRow(columns) {
  return { ...Object.fromEntries(columns.map(column => [column, ''])), [entryRow]: true };
}

export function extendEntryRowBlock(api, node, data, rowCount, blockSize, columns) {
  const index = rowCount - 1;
  const cached = node.data === data && node.rowIndex === index;
  if (cached) node.updateData(data);
  api.setRowCount(rowCount + 1, true);
  if (!cached) {
    api.refreshInfiniteCache();
  } else if (rowCount % blockSize !== 0) {
    // Initialize the unused slot the same way AG Grid's InfiniteBlock does.
    // updateData alone leaves the slot without an ID when it becomes a real row.
    const next = api.getDisplayedRowAtIndex(rowCount);
    if (next?.setDataAndId) next.setDataAndId(makeEntryRow(columns), String(rowCount));
    else api.refreshInfiniteCache();
  }
  // At a block boundary the datasource supplies the new entry on demand.
}

// Debounce viewport movement, not block requests. An idle grid can reload
// immediately after a save, even when the visible block is far from row zero.
export function createPagedDatasource(readRows, isBlockCached) {
  let firstRequest = true;
  let closed = false;
  let pending = [];
  let timer;

  function onVerticalScroll() {
    if (closed) return;
    clearTimeout(timer);
    timer = setTimeout(() => {
      timer = undefined;
      const batch = pending;
      pending = [];
      for (const params of batch) {
        if (isBlockCached(params.startRow)) readRows(params);
        else params.failCallback();
      }
    }, 40);
  }

  return {
    getRows(params) {
      if (closed) return params.failCallback();
      const immediate = firstRequest && params.startRow === 0;
      firstRequest = false;
      if (immediate || timer === undefined) return readRows(params);
      pending.push(params);
    },
    onVerticalScroll,
    destroy() {
      closed = true;
      clearTimeout(timer);
      const batch = pending;
      pending = [];
      for (const params of batch) params.failCallback();
    },
  };
}

export function rowsToObjects(columns, rows, offset = 0, rowIds, changes) {
  const changesById = changes?.length ? new Map(changes.map(change => [change.rowId, change])) : null;
  return rows.map((values, index) => {
    const row = Object.fromEntries(columns.map((column, columnIndex) => [column, values[columnIndex] ?? '']));
    row[sourceRowId] = rowIds ? rowIds[index] : offset + index;
    const change = changesById?.get(row[sourceRowId]);
    if (change?.inserted) row[insertedRow] = true;
    const edited = change?.columnIds ?? change?.columns;
    if (edited?.length) row[editedColumns] = new Set(edited);
    return row;
  });
}

export function rowInsertionIndex(anchorRow, rowCount, offset) {
  const count = Number.isInteger(rowCount) && rowCount > 0 ? rowCount : 0;
  if (!Number.isInteger(anchorRow)) {
    return count;
  }
  const clampedAnchor = Math.max(0, Math.min(anchorRow, count));
  return Math.max(0, Math.min(clampedAnchor + offset, count));
}

export function installColumnContextMenu({
  createContextMenu, gridElement, getColumns, queryColumn, renameColumn, deleteColumn, createIcon,
}) {
  if (typeof createContextMenu !== 'function') return;
  const items = [{ id: 'query-column', label: 'Query column', icon: () => createIcon('player-play') }];
  if (renameColumn) items.push({ id: 'rename-column', label: 'Rename Column', icon: () => createIcon('pencil') });
  if (deleteColumn) items.push({ type: 'separator' }, {
    id: 'delete-column', label: 'Delete Column', icon: () => createIcon('column-remove'), variant: 'danger',
  });
  const menu = createContextMenu({
    trigger: 'manual',
    theme: 'system',
    items,
    onSelect(event) {
      const column = event.context.data?.column;
      if (!getColumns().includes(column)) return;
      if (event.id === 'query-column') {
        // Popright restores the old focus on close; close before focusing SQL.
        event.close();
        queryColumn(column);
      } else if (event.id === 'rename-column') {
        renameColumn?.(column);
      } else if (event.id === 'delete-column') {
        void deleteColumn?.(column);
      }
    },
  });
  gridElement.addEventListener('contextmenu', (event) => {
    const headerCell = event.target?.closest?.('.ag-header-cell[col-id]');
    const column = headerCell?.getAttribute('col-id');
    if (!getColumns().includes(column)) return;
    event.preventDefault();
    menu.open({
      x: event.clientX, y: event.clientY, target: headerCell,
      triggerEvent: event, context: { column },
    });
  });
}
