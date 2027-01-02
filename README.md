# csvzall

<img src="https://raw.githubusercontent.com/vincentlaucsb/csvzall/master/assets/csvzall-logo-theme-safe.png" alt="csvzall logo: a reciprocating saw cutting through a spreadsheet" width="760">

A fast, single-binary CSV transformation CLI for Unix-style pipelines. Pipe CSVs through `filter`, `derive`, `summarize`, and `head` â€” each command reads stdin, writes stdout, logs to stderr.
For local inspection workflows, `csvzall view <file.csv>` starts a read-only browser table view backed by the same CSV parser.
Run `csvzall view settings.json` to open the offline JSON editor. Compact files expand for reading and save compactly. Use **Save** or Ctrl+S (Cmd+S on macOS).

Useful links:

- [csvzall Browser](https://vincentlaucsb.github.io/csvzall/viewer/) opens and edits local CSVs in the browser through the experimental browser editor.
- [obsidian-csvzall](https://github.com/vincentlaucsb/obsidian-csvzall) integrates csvzall workflows with Obsidian notes.
- [Source repository](https://github.com/vincentlaucsb/csvzall) hosts the CLI, native viewer, and browser editor code.

## Quick example

Compute estimated 1-rep maxes from a [FitNotes](https://www.fitnotesapp.com/) export using the [Epley formula](https://en.wikipedia.org/wiki/One-repetition_maximum#Epley_formula), then show the best set per exercise:

```sh
csvzall filter "Weight > 0 && Reps > 0" FitNotes_Export.csv \
  | csvzall derive "Epley1RM = Weight * (1 + Reps / 30)" - \
  | csvzall summarize --group-by Exercise --max Epley1RM --show Date - \
  | csvzall head -
```

```
+-----------------------+------------+------------------+
| Exercise              | Date       | max_Epley1RM     |
+-----------------------+------------+------------------+
| Overhead Press        | 2025-03-07 | 110.833333333333 |
| Flat Barbell Bench    | 2024-04-20 | 175.666666666667 |
| Deadlift              | 2026-01-18 | 302.5            |
| ...                   | ...        | ...              |
+-----------------------+------------+------------------+
```

## Local API-to-report workflow

Let a host script own API pagination and authentication, then hand deterministic
tabular steps to csvzall:

```sh
# 1. Extract API-shaped JSON into incoming CSV.
csvzall json extract todoist-activities.json --map todoist-map.json > incoming.csv

# 2. Rerunnable keyed import: existing rows win, duplicates are skipped.
#    --create starts the store from incoming on the first run.
csvzall merge activity-store.csv incoming.csv --key event_id --in-place --create

# 3. Inspect the source table in a browser when Markdown tables get cramped.
csvzall view activity-store.csv

# 4. Produce an Obsidian-ready Markdown summary table.
csvzall sql query --csv activity-store.csv --format markdown --sql \
  "SELECT substr(completed_at, 1, 7) AS month, COUNT(DISTINCT due_date) AS days FROM data GROUP BY month ORDER BY month" \
  > monthly-summary.md

# 5. Render a calendar heatmap SVG.
csvzall heatmap activity-store.csv --date due_date --start 2026-01-01 --end 2026-12-31 \
  --title "Gym Attendance" > gym-heatmap.svg
```

## Commands

### `filter <expression> [input]`

Keep rows where the expression evaluates to non-zero. Supports arithmetic, comparisons (`>`, `<`, `>=`, `<=`, `==`, `!=`), and boolean logic (`&&`/`and`, `||`/`or`).

Column matching is case-insensitive by default. Use `--exact` to require exact case-sensitive column names.

```sh
csvzall filter "Salary > 50000 && Department == 1" employees.csv
csvzall filter --exact "Salary > 50000 && Department == 1" employees.csv
csvzall filter "Score >= 90 || Bonus > 0" -          # read from stdin
```

### `derive <assignment> [input]`

Add a new column computed from an expression. The expression can reference any existing numeric column.

Column matching is case-insensitive by default. Use `--exact` to require exact case-sensitive column names.

```sh
csvzall derive "Tax = Salary * 0.22" employees.csv
csvzall derive --exact "Tax = Salary * 0.22" employees.csv
csvzall derive "BMI = Weight / (Height * Height)" -
```

### `summarize [input]`

Group rows and compute per-group aggregates. The row that produced the winning value is retained, so `--show` columns (e.g. a date or label) come from that row.

```
--group-by <col>     Column to group on (required)
--max <col>          Column to compute the maximum of (required)
--show <col>         Additional columns to carry from the winning row (repeatable)
--exact              Use exact case-sensitive column matching
```

```sh
csvzall summarize --group-by Region --max Revenue --show Quarter sales.csv
csvzall summarize --exact --group-by Region --max Revenue --show Quarter sales.csv
```

Output column is named `max_<col>`.

### `head [input]`

Print the header and first N rows as a formatted ASCII table. Useful for inspecting pipeline output.

```
-n, --rows <N>    Number of data rows to show (default: 50)
```

```sh
csvzall head -n 10 data.csv
some-command | csvzall head -
```

### `json extract <input.json> --map <mapping.json>`

Extract rows from JSON into stable CSV using an explicit mapping file. This is
not a general JSON query command; it supports a small deterministic path subset:
`$`, `.field`, `["field name"]`, `['field name']`, `[0]`, and `[*]`.

```json
{
  "rows": "$.results[*]",
  "columns": {
    "event_id": "$.id",
    "event_type": "$.event_type",
    "completed_at": "$.event_date",
    "content": "$.extra_data.content",
    "due_date": "$.extra_data.due_date",
    "was_overdue": "$.extra_data.was_overdue"
  }
}
```

```sh
csvzall json extract todoist_activities.json --map todoist_activity_map.json > incoming.csv
csvzall merge todoist_activity_store.csv incoming.csv --key event_id --in-place --create
```

Optional, missing, and null values become empty CSV cells. Nested API payload
paths such as `$.extra_data.content` are evaluated relative to each selected
row. Start a column path with `$$` to read from the document root instead; for
example, `"fetched_at": "$$.as_of"` copies snapshot metadata onto every row.
Scalars are emitted as stable text; objects and arrays selected as column
values are rejected.

### `sql query --csv <input.csv> --sql <query>`

Query CSV directly with SQLite SQL. CSV input is loaded into a table named
`data` by default; override it with `--table <name>`. Use `--csv -` to read
CSV from stdin, or `--db <path>` to query an existing SQLite database file.
Query results are streamed as CSV to stdout by default. Pass
`--format markdown` for a deterministic, escaped Markdown table suitable for
Obsidian notes. When loading CSV, csvzall infers SQLite column affinity with
csv-parser: numeric columns stay numeric for comparisons and arithmetic, while
text-like columns and very large integer-looking identifiers are stored as
`TEXT` so row projections preserve exact CSV values.

```sh
csvzall sql query --csv gym-attendance.csv --sql \
  "SELECT substr(date, 1, 7) AS month, COUNT(*) AS attendance_days FROM data GROUP BY month ORDER BY month"

csvzall sql query --csv gym-events.csv --sql \
  "SELECT COUNT(DISTINCT date) AS attendance_days FROM data"

csvzall sql query --csv gym-attendance.csv --format markdown --sql \
  "SELECT substr(date, 1, 7) AS month, COUNT(*) AS attendance_days FROM data GROUP BY month ORDER BY month"
```

SQLite-backed commands support PCRE2 regular expressions through the `REGEXP`
operator, `regexp_like(value, pattern)`, `regexp_substr`, `regexp_capture`, and
`regexp_replace`. Matching is UTF-8 and Unicode-aware; start a pattern with
`(?i)` for case-insensitive matching.

```sh
csvzall sql query --csv gym-events.csv --sql \
  "SELECT content FROM data WHERE regexp_like(content, '(?i)\b(gym|workout|lift|weights)\b')"
```

Hand-entered dates such as `5/26/2026`, `4/??/2026`, or `2026` become ISO dates
with `parse_date(value [, 'mdy'|'dmy'])`; `date_precision` reports `day`,
`month`, or `year`. SQLite math functions (`sqrt`, `pow`, `ln`, ...) and
compiled-in [sqlean](https://github.com/nalgeon/sqlean) modules (`fuzzy_leven`,
`median`, `percentile`, `sha256`, `uuid4`, ...) are also available. See
[SQLite capabilities](docs/sqlite-capabilities.md) for the full list.

Repeat `--csv <name>=<path>` to load several CSVs as named tables in one
database and `JOIN` them without a temporary `.db` file:

```sh
csvzall sql query --csv rides=strava.csv --csv log=maintenance.csv --sql \
  "SELECT log.Item, SUM(rides.distance) AS km FROM log JOIN rides ON rides.date >= parse_date(log.Date) GROUP BY log.Item"
```

`csvzall sql load <input.csv> --dest work.db --table <name>` writes a SQLite
database file. Pass `--add-table` to add another table to an existing database,
or `--replace-table` to replace one. In query mode, `--load-extension <path>`
loads a native SQLite extension through the C API; SQL's `load_extension()`
stays disabled, and chart configs and the viewer cannot load extensions.

### `max [input] --column <name>`

Stream a CSV and print the maximum value in one column without loading SQLite.
Numeric cells compare as numbers through csv-parser's scalar classification;
other scalar text, including ISO timestamp strings, compares deterministically
as text.

```sh
csvzall max todoist_activities.csv --column completed_at
```

### `min [input] --column <name>`

Companion to `max`: stream a CSV and print the minimum value in one column with
the same numeric and deterministic text comparison behavior.

```sh
csvzall min todoist_activities.csv --column completed_at
```

### View and edit JSON

`csvzall view settings.json` opens a syntax-highlighted JSON editor. Compact files expand for reading and save compactly. Save with Ctrl+S or Cmd+S. Opening a file leaves its contents untouched.

### `view <input.csv> [--no-open]`

The Obsidian plugin passes `--obsidian` to own automatic chart regeneration after
CSV saves. Explicit chart actions and `.csvzall` JSON configuration remain available.
With `--startup-json`, this mode adds an `obsidianMode` acknowledgment to the startup
metadata. Standalone launches without the flag retain native automatic generation.

Start a local-only read-only HTTP viewer for one plain local CSV file. The
server binds to `127.0.0.1`, prints the full viewer URL to stdout, and opens a
browser by default unless `--no-open` is passed. API requests are gated by a
random session token, and the file path is fixed for the lifetime of the
process. Pass `--startup-json` to print `{"url":"http://127.0.0.1:..."}` for
host integrations such as
[obsidian-csvzall](https://github.com/vincentlaucsb/obsidian-csvzall).

The viewer builds a compact row-offset index and serves rows through paged
`/api/rows?offset=...&limit=...` requests for all file sizes instead of loading
the whole table in the server. AG Grid Community handles column resizing and
virtual scrolling, while the local API (`/api/schema`, `/api/rows`,
`/api/health`) keeps the default experience read-only by design. Viewer HTML,
CSS, JavaScript, and AG Grid assets are embedded in the binary. The view is a
startup-time snapshot of the CSV; reopen the viewer to pick up on-disk file
changes.

For viewer development, pass `--viewer-assets <dir>` or set
`CSVZALL_VIEWER_ASSETS=<dir>` to serve first-party `index.html`, `viewer.css`,
and `viewer.js` from disk on every request. AG Grid and Popright remain
embedded.

Pass `--edit` to enable explicit editable mode. Editable mode uses the same
row-offset index, keeps unsaved cell/row/column changes in an overlay, tracks
dirty state, supports reset from disk, and saves by writing a temporary sibling
CSV before atomically replacing the source. Save refuses if the source file size
or mtime changed after the viewer opened.

Choose **SQLite query**, beside **Charts**, to open a full-width query toolbar
above the data. Query the CSV as SQLite table `data`, including unsaved edits,
and view read-only results in a separate grid. **Exit query** restores the
editable table and preserves its changes. Use **Run query** or Ctrl/Cmd+Enter,
then **Copy Markdown** to copy the result table.
Right-click a column header and choose **Query column** to prepare a safely
quoted query for that column. The query opens for editing and runs only when
you choose Run query or Ctrl/Cmd+Enter.
The initial query limits results to 100 rows. Each run loads the full CSV into
an in-memory SQLite database, so large files need additional memory even with
a result limit. This SQL viewer is available in the native desktop viewer.
See the [SQLite capabilities reference](docs/sqlite-capabilities.md) for
functions, regex and JSON examples, and query limitations.

Current limitation: `view` is optimized for plain local CSV files. stdin,
`.gz`, and `.zip` inputs are rejected in this pass. Server-side global
sort/search/filter are deferred for paged mode. Edit mode uses the same paged
row loading path and applies visible-row edits through the backend overlay.

```sh
csvzall view todoist_activities.csv
csvzall view todoist_activities.csv --edit
csvzall view todoist_activities.csv --no-open --port 43117
csvzall view todoist_activities.csv --no-open --startup-json
csvzall view todoist_activities.csv --view-mode paged
csvzall view todoist_activities.csv --viewer-assets src/viewer
```

### `calendar [input] --start <YYYY-MM-DD> --end <YYYY-MM-DD>`

Render fixed-shape `date,content` CSV as plain Markdown month tables suitable
for Obsidian notes. The input must contain exact `date` and `content` columns;
`date` must be ISO `YYYY-MM-DD`. Duplicate dates are rejected.

```sh
csvzall calendar habit_days.csv --start 2026-05-01 --end 2026-05-31
csvzall calendar habit_days.csv --start 2026-05-01 --end 2026-06-30 \
  --month-header "{month-name} {year}"
```

Additional columns are ignored. Cells outside the requested range or outside the
current month are left empty, and the `content` value is used as the date cell
body.

### `heatmap [input] --start <date> --end <date>`

Render dated CSV rows as a self-contained SVG calendar heatmap. The input must
contain a date column. Dates may be `YYYY-MM-DD`, American `M/D/YYYY` or
`M-D-YYYY`, or European `D/M/YYYY` or `D-M-YYYY`. Ambiguous numeric dates use a
column-wide inference when an unambiguous clue exists; otherwise they are read
month-first. If `--value` is omitted, each row contributes `1`; otherwise the
named numeric column is summed per date. Use `--label` to include cell tooltip
text.

```sh
csvzall heatmap gym-attendance.csv --start 2025-05-15 --end 2026-05-15 \
  --date date --title "Gym Attendance" > gym.svg

csvzall heatmap daily-counts.csv --start 2026-01-01 --end 2026-12-31 \
  --date day --value count --label note > heatmap.svg
```

Duplicate dates are aggregated, rows outside the requested range are ignored by
the chart renderer, and the SVG is written to stdout so it can be redirected or
piped like any other csvzall command. The command is built when csvzall is
configured with a local `svgplot` checkout.

### `charts run [id] [--config <path>]`

Run configured generated artifacts from `.csvzall/charts.json`. Existing chart
types render SVG (`heatmap`, `bar`, `line`); `markdown-table` renders an
escaped Markdown table note that can be embedded in Obsidian with
`![[path/to/output]]`. Relative `input` and `output` paths resolve against the
vault or config root, and `runOnSave` lets companion integrations such as
[obsidian-csvzall](https://github.com/vincentlaucsb/obsidian-csvzall)
regenerate the artifact when the source CSV changes.

```json
{
  "charts": [
    {
      "id": "monthly-summary",
      "type": "markdown-table",
      "input": "activity-store.csv",
      "output": "Reports/generated/monthly-summary.md",
      "runOnSave": true,
      "options": {
        "sql": "SELECT substr(completed_at, 1, 7) AS month, COUNT(*) AS days FROM data GROUP BY month ORDER BY month"
      }
    },
    {
      "id": "recent-events",
      "type": "markdown-table",
      "input": "activity-store.csv",
      "output": "Reports/generated/recent-events.md",
      "options": {
        "columns": ["completed_at", "content", "due_date"]
      }
    }
  ]
}
```

If neither `sql` nor `columns` is provided, `markdown-table` exports all CSV
columns. Pass `--validate` to check selected configs without writing output.
Use `csvzall charts schema` for the full generated config reference, including
per-chart option keys and accepted value forms such as heatmap `lookback`.

### `append <existing.csv> <incoming.csv> [--in-place]`

Append one CSV to another after validating that headers match exactly. Without
`--in-place`, the combined CSV is written to stdout. With `--in-place`, csvzall
writes a temporary sibling file and replaces the original only after validation
and output writing succeed. `append` does not inspect keys or deduplicate rows;
use `merge` for rerunnable keyed imports.

```sh
csvzall append existing.csv incoming.csv > combined.csv
csvzall append existing.csv incoming.csv --in-place
```

### `merge <existing.csv> <incoming.csv> --key <column> [--in-place] [--create]`

Merge incoming rows into an existing CSV for rerunnable local imports. Headers
must match exactly. The key column must exist in both files. Duplicate keys
within existing fail, duplicate keys within incoming fail, and incoming rows
whose key already exists are skipped so existing rows win.

Without `--in-place`, the merged CSV is written to stdout. With `--in-place`,
csvzall writes a temporary sibling file and replaces the original only after
validation and output writing succeed. Added/skipped counts are reported on
stderr unless `--quiet` is set.

By default a missing existing file is an error, so a mistyped store path fails
loudly. With `--create`, a missing existing file is treated as empty: the output
is incoming's header and rows after the same key validation (duplicate or missing
keys still fail and nothing is created). Combined with `--in-place`, the store is
created at the existing path through the same temporary-file replace. When the
existing file is present, `--create` changes nothing; a directory or unreadable
file at that path still fails.

```sh
csvzall merge activity-store.csv incoming.csv --key event_id > merged.csv
csvzall merge activity-store.csv incoming.csv --key event_id --in-place

# First run creates activity-store.csv; later runs merge into it.
csvzall json extract activities.json --map map.json > incoming.csv
csvzall merge activity-store.csv incoming.csv --key event_id --in-place --create
```

### `infer [input]`

Infer the PostgreSQL schema that `postgres` export would use, without connecting to a database or loading rows. This is useful for inspecting type inference and timing inference separately from `COPY`.

```sh
csvzall infer vehicles.csv --table used_cars --verbose
```

### `postgres [input]`

Export CSV rows into PostgreSQL with full-file schema inference followed by `COPY`.

```sh
csvzall postgres vehicles.csv --dbname postgres --user postgres --table used_cars
```

Files ending in `.gz` are read as gzip-compressed CSV automatically:

```sh
csvzall head vehicles.csv.gz
csvzall postgres vehicles.csv.gz --dbname postgres --user postgres --table used_cars
```

Files ending in `.zip` are read as ZIP-compressed CSV automatically when the
archive contains exactly one file. For archives with multiple files, pass
`--zip-entry <name>` to select the CSV member:

```sh
csvzall head vehicles.zip
csvzall head archive.zip --zip-entry exports/vehicles.csv
```

Credential storage is optional. Save a PostgreSQL password to the OS keychain:

```sh
csvzall postgres --save --host localhost --port 5432 --dbname postgres --user postgres
```

Normal `postgres` runs try the keychain first, then prompt with masked input if
no credential is found. `--password` remains available for automation but prints
a warning because command-line passwords are visible in shell history and process
lists. `--password-env VARNAME` reads the password from an environment variable.

Remove stored PostgreSQL credentials:

```sh
csvzall forget postgres
csvzall forget postgres --host localhost --port 5432 --dbname postgres --user postgres
```

`--copy-batch-rows <N>` tunes the producer batch size for the COPY pipeline. The default is `10000`, which keeps memory bounded well on large files; larger values may increase peak memory without improving throughput.

`--parallel-copy [N]` runs multiple PostgreSQL COPY workers, each with its own
connection. This can improve throughput when a single COPY stream is the
bottleneck, but physical insertion order is not preserved. The default is `1`
when the flag is omitted. Passing `--parallel-copy` without a value uses
`min(hardware_concurrency / 2, 8)`, and explicit values are capped at hardware
concurrency.

## Pipelines are shell scripts

There is no built-in pipeline format. Save complex chains as PowerShell, Bash, or batch scripts â€” they're already shareable, version-controllable, and composable with the rest of your toolbox.

## Building

Requires CMake 3.25+ and a C++23 compiler. A local [csv-parser](https://github.com/vincentlaucsb/csv-parser) checkout is preferred for development, the in-repo submodule is used for CI/release builds, and CMake can fetch a pinned fallback when no local checkout or submodule is configured.

```sh
# csv-parser can live at ../csv-parser, external/csv-parser, or a custom path.
# When both local paths exist, ../csv-parser is preferred by default.
cmake -S . -B build
cmake --build build --config Release
```

To specify a custom csv-parser location:

```sh
cmake -S . -B build -DCSV_PARSER_ROOT=/path/to/csv-parser
```

To enable SVG chart output, install `svgplot`, keep it as a sibling checkout, let
CMake fetch it from GitHub, or pass its location explicitly:

```sh
cmake -S . -B build -DSVGPLOT_ROOT=/path/to/svgplot
```

The binary is at `build/Release/csvzall.exe` (Windows) or `build/csvzall` (Linux/macOS).

The C++ implementation is also built as `csvzall_core`, with the alias target
`csvzall::core`, and the CLI executable links that library from a thin
`main.cpp` layer. This is an early library target for custom C++ programs and
in-tree tests; the installed SDK/header surface is still intentionally rough.

### API documentation

If Doxygen is installed, generate local API documentation with:

```sh
cmake --build build --target docs
```

The generated HTML is written to `docs/doxygen/html`. The GitHub Pages
documentation workflow generates the same site from `Doxyfile` on pushes to
`main` or `master`.

### Windows install helper

Windows users can build, install, and add `csvzall` to PATH with:

```powershell
.\scripts\Install-csvzall.ps1
```

By default this installs to `C:\Program Files\csvzall`, adds
`C:\Program Files\csvzall\bin` to the machine PATH, and relaunches with a
Windows UAC prompt if Administrator rights are required. The installer refuses
to install a build without SVG chart support because `csvzall view` and
companion integration chart workflows rely on the `charts` command.

For a per-user install that does not require elevation:

```powershell
.\scripts\Install-csvzall.ps1 -InstallPrefix "$env:LOCALAPPDATA\csvzall" -PathScope User
```

For intentionally minimal installs without chart rendering, pass `-AllowNoSvg`.

### Release build flavors

Release builds publish the full CLI artifacts for each desktop platform.
The [Obsidian plugin](https://github.com/vincentlaucsb/obsidian-csvzall) builds
and bundles its own slim helpers from a pinned csvzall source commit; these are
no longer separate assets on csvzall releases. Those helpers keep CSV
viewing/editing, SVG charting, and SQLite queries through `view`, `charts`,
and `sql query`. ETL commands, JSON extraction, calendar/terminal previews,
credential commands, and `sql load` are omitted, along with terminal progress
bars and their indicators dependency. The helpers also disable PostgreSQL
export, OS keychain integration, and compressed
`.gz`/`.zip` CSV input. Obsidian helper artifacts are checked so they package
only the native `csvzall` executable and no bundled runtime shared libraries.
They also force pinned in-tree dependency sources for simdjson, nlohmann/json,
and svgplot instead of using system packages that happen to be installed on the
release runner.

See the [benchmark directory](benchmarks/README.md) for reproducible viewer comparisons and historical results.

### Optional native File History

History is off by default. Build with `-DCSVZALL_HISTORY=ON` and opt in at runtime with `CSVZALL_HISTORY_DIR=auto` for a per-directory `.history/history.db` with 30 revisions per document. An existing absolute `CSVZALL_HISTORY_DIR` keeps its `revisions.sqlite` catalog and 1,000-revision policy. Use that option for a private directory outside shared or synced folders. A dot prefix does not prevent sync. Unset the variable or set `CSVZALL_HISTORY_DIR=off` to disable capture, or rebuild with `-DCSVZALL_HISTORY=OFF` to omit the dependency. CMake fetches the pinned [history.cpp revision](https://github.com/vincentlaucsb/history-cpp/commit/4fb8f78c4079937cf0d83db50ca368f6b8dc6f11) when enabled. To use an existing checkout at that revision, pass `-DFETCHCONTENT_SOURCE_DIR_HISTORY_CPP=<absolute-checkout>` to CMake.

Open a CSV with `csvzall view weights.csv --edit`. File History appears after the initial grid opens. Choose any saved document from the menu, including one whose source is missing. Select a revision to preview, compare the first differing byte against the open disk file, or export a copy. A restore applies only to the active document and requires confirmation with a clean editor. The editor explicitly captures a recovery point after initial rendering. Preview reads 200 records at a time using a forward cursor and three cached pages. Older pages can require replay. The total stays unknown until EOF. Parsing starts with a 512 KiB window and retries wide records up to 16 MiB. The viewer checks a bounded sample for the delimiter and quote style. A Zstd reference may require decoding the entire base before reading the selected revision. Preview leaves unread bytes unverified. Export verifies a temporary file before serving the download. Protect the history directory like the original files. An authenticated viewer session can read the whole selected store.

The currently bound path is authoritative for external replacements. Renames require verified identity and bytes or a manual decision. If a path is reused for unrelated files, isolate their stores. The native server observes on viewer startup after rendering starts, change checks, reload and save. The editor uses a bound history.cpp save with the existing sibling replacement and a reusable SQLite/Zstandard context. No database conversion is required. Back up older stores before enabling retention. An interrupted replacement can leave an unconfirmed version. Review and export it before retrying. A transient write can outlast the sampling interval. Missed events cannot be recovered. There is no background watcher or shared sync database.

A save captures previous bytes and stages the desired version before sibling replacement. SQLite publication, replacement and save confirmation are separate operations. Failed replacement can leave an extra pending snapshot. After interruption, inspect pending versions and actual disk contents before recovery. The viewer never replays them automatically. A concurrent external writer can still race the final check. SQLiteCpp 3.3.2 keeps its text bind patch and SQLite 3.46.1 uses a rollback journal. Keep databases local.

Run the enabled Catch2 executable with `"[history]"` for exact-byte and two-store tests. With Chrome and Playwright Core installed, run `node tests/history_browser.cjs <csvzall-binary> [screenshot.png]` to exercise restart, preview, export and confirmed restore through the viewer.

## Dependencies

### Core runtime

| Library | Author / maintainer | Role | How it's sourced |
|---|---|---|---|
| [csv-parser 5.12.0](https://github.com/vincentlaucsb/csv-parser/releases/tag/v5.12.0) | [Vincent La](https://github.com/vincentlaucsb) | CSV parsing, writing, scalar type classification and file-backed editing with `csv::Document` | Local checkout preferred, in-repo submodule for CI/release builds, pinned FetchContent fallback |
| [simdjson](https://github.com/simdjson/simdjson) v3.13.0 | [Daniel Lemire](https://github.com/lemire), [Geoff Langdale](https://github.com/geofflangdale), and contributors | Chart configuration parsing and mapping-driven `json extract` | System package if `CSVZALL_PREFER_SYSTEM_SIMDJSON=ON`; FetchContent fallback; release workflows force FetchContent/static linkage |
| [JSON for Modern C++](https://github.com/nlohmann/json) v3.12.0 | [Niels Lohmann](https://github.com/nlohmann) and contributors | JSON serialization and configuration helpers | System package if `CSVZALL_PREFER_SYSTEM_NLOHMANN_JSON=ON`; FetchContent fallback; release workflows force FetchContent |
| [argparse](https://github.com/p-ranav/argparse) v3.1 | [Pranav](https://github.com/p-ranav) | CLI argument parsing | FetchContent |
| [indicators](https://github.com/p-ranav/indicators) v2.3 | [Pranav](https://github.com/p-ranav) | Terminal progress bars for long-running imports | FetchContent; omitted from Obsidian helper builds |
| [zlib](https://github.com/madler/zlib) v1.3.1 | [Mark Adler](https://github.com/madler) and contributors | Optional gzip and ZIP/deflate decompression for compressed CSV inputs | System package if available; FetchContent fallback; omitted when `CSVZALL_ENABLE_COMPRESSED_INPUT=OFF` |
| [keychain](https://github.com/hrantzsch/keychain) v1.3.1 | [hrantzsch](https://github.com/hrantzsch) | Optional OS credential storage for PostgreSQL passwords | System package if available; FetchContent fallback; Linux requires libsecret |
| [history.cpp](https://github.com/vincentlaucsb/history-cpp) | [Vincent La](https://github.com/vincentlaucsb) | Optional native revision history with [Microsoft cpp-async](https://github.com/microsoft/cpp-async), [xxHash](https://github.com/Cyan4973/xxHash) and [Zstandard](https://github.com/facebook/zstd) | FetchContent, disabled by default, shares patched SQLiteCpp |
| [SQLiteCpp](https://github.com/SRombauts/SQLiteCpp) v3.3.2 | [SÃ©bastien Rombauts](https://github.com/SRombauts) | SQLite C++ wrapper using bundled SQLite (built with `SQLITE_ENABLE_MATH_FUNCTIONS`) | FetchContent, with a local CMake patch |
| [sqlean](https://github.com/nalgeon/sqlean) 0.28.5 (MIT) | [Anton Zhiyanov](https://github.com/nalgeon) and contributors | SQL functions compiled into every csvzall SQLite connection: the `fuzzy`, `stats`, `text`, `crypto`, `uuid`, and `regexp` modules | FetchContent (pinned tag); module sources compiled statically; `cmake/sqlean_patches.cmake` writes patched copies of two files into the build tree |
| [PCRE2](https://github.com/PCRE2Project/pcre2) 10.42 (BSD-3-Clause) | [Philip Hazel](https://github.com/PhilipHazel) and contributors | Regular-expression engine behind `REGEXP` and the `regexp_*` SQL functions | Vendored inside sqlean's `regexp` module; compiled statically with Unicode support, without JIT |
| [SQLite `sqlite3ext.h`](https://github.com/sqlite/sqlite/blob/version-3.46.1/src/sqlite3ext.h) 3.46.1 | [SQLite developers](https://sqlite.org/crew.html) | Loadable-extension header for the test extension used by `--load-extension` tests | Test-only download with a pinned SHA-256; skipped when offline |
| [libpqxx](https://github.com/jtv/libpqxx) v7.10.1 | [Jeroen T. Vermeulen](https://pqxx.org/libpqxx/) | PostgreSQL C++ client API used by the `postgres` command | System package if available; FetchContent fallback |
| [PostgreSQL libpq](https://www.postgresql.org/docs/current/libpq.html) | [PostgreSQL Global Development Group](https://www.postgresql.org/community/) | PostgreSQL client C library required by libpqxx | System PostgreSQL installation |

### Charts

| Library | Author / maintainer | Role | How it's sourced |
|---|---|---|---|
| [svgplot](https://github.com/vincentlaucsb/svgplot) v0.4.2 | [Vincent La](https://github.com/vincentlaucsb) | SVG chart rendering for `heatmap`, `bar`, and `line` chart outputs | CMake package if `CSVZALL_PREFER_SYSTEM_SVGPLOT=ON`; local checkout via `SVGPLOT_ROOT` or sibling `../svgplot`; pinned FetchContent fallback; release workflows force local or FetchContent sources |

### Viewer

| Library | Author / maintainer | Role | How it's sourced |
|---|---|---|---|
| [cpp-httplib](https://github.com/yhirose/cpp-httplib) v0.18.5 | [Yuji Hirose](https://github.com/yhirose) and contributors | Embedded local HTTP server for the `view` command | Vendored single header under `vendor/httplib` |
| [esbuild](https://esbuild.github.io/) 0.25.12 | Evan Wallace and contributors | Bundles native viewer JavaScript at build time | CMake downloads a checksum-pinned host binary on Windows, macOS and Linux x64/arm64, or accepts `CSVZALL_ESBUILD_EXECUTABLE` |
| [AG Grid Community](https://www.ag-grid.com/javascript-data-grid/getting-started/) v32.3.9 | [AG Grid Ltd.](https://www.ag-grid.com/) | Interactive browser table for the `view` command | The npm package's `dist/ag-grid-community.min.noStyle.js`, `styles/ag-grid.css`, and `styles/ag-theme-alpine.css` are vendored under `vendor/ag-grid` and embedded at build time |
| [CodeMirror 6](https://codemirror.net/) | [Marijn Haverbeke and contributors](https://github.com/codemirror) | JSON text editing and highlighting | Offline bundle built from the locked packages in `vendor/codemirror-json` with `npm ci && npm run build` |
| [Popright](https://github.com/vincentlaucsb/popright) v0.1.2 | [Vincent La](https://github.com/vincentlaucsb) | Context menu and dropdown menu primitives for the native `view` command and csvzall Browser web app | Vendored npm package under `vendor/popright`, embedded into csvzall at build time and linked into the browser editor Vite app via a local file dependency |
| [Tabler Icons](https://github.com/tabler/tabler-icons) | [PaweÅ‚ Kuna](https://github.com/codecalm) and contributors | Viewer toolbar and context menu icons | Selected inline SVG paths in `src/viewer/viewer.js` |

### Browser editor

| Library | Author / maintainer | Role | How it's sourced |
|---|---|---|---|
| [AG Grid Community](https://www.ag-grid.com/javascript-data-grid/getting-started/) ^32.3.3 | [AG Grid Ltd.](https://www.ag-grid.com/) | Interactive grid for the experimental csvzall Browser web app | npm dependency under `src/viewer_wasm/web` |
| [Vite](https://vite.dev/) ^6.0.0 | [Evan You](https://github.com/yyx990803) and contributors | Bundles csvzall Browser for local preview and GitHub Pages deployment | npm dev dependency under `src/viewer_wasm/web` |
| [Playwright](https://playwright.dev/) | [Microsoft](https://github.com/microsoft/playwright) | Tests the browser viewer and captures screenshots | npm dev dependency under `src/viewer_wasm/web` |
| [Emscripten](https://emscripten.org/) | [Emscripten contributors](https://github.com/emscripten-core/emscripten) | Builds the experimental browser CSV editor release asset | Local Emscripten SDK for development; GitHub Actions clones `emscripten-core/emsdk` for CI/release builds |

### Tests

| Library | Author / maintainer | Role | How it's sourced |
|---|---|---|---|
| [Catch2](https://github.com/catchorg/Catch2) v3.4.0 | [Catch2 contributors](https://github.com/catchorg/Catch2) | Test framework | FetchContent, tests only |
| [gcovr](https://github.com/gcovr/gcovr) | [gcovr contributors](https://github.com/gcovr/gcovr/graphs/contributors) | Coverage report generation for CI | GitHub Actions coverage workflow only |

### CI and release

| Library | Author / maintainer | Role | How it's sourced |
|---|---|---|---|
| [actions/cache](https://github.com/actions/cache) v5.0.5 | [GitHub](https://github.com/actions) | Cache CMake FetchContent dependencies and compiler results in CI | GitHub Actions workflows only |
| [ccache](https://ccache.dev/) | [ccache contributors](https://github.com/ccache/ccache) | Reuse Linux/macOS compiler results in native and coverage CI | Ubuntu/Homebrew package, CI only |
| [sccache](https://github.com/mozilla/sccache) v0.18.0 | [Mozilla](https://github.com/mozilla) and contributors | Reuse MSVC compiler results in native CI | Pinned [mozilla-actions/sccache-action](https://github.com/mozilla-actions/sccache-action) v0.0.11, CI only |
| [ilammy/msvc-dev-cmd](https://github.com/ilammy/msvc-dev-cmd) v1.13.0 | [Alexey Orlenko](https://github.com/ilammy) and contributors | Set up MSVC for the Ninja CI generator | Pinned GitHub Action, CI only |
| [lukka/get-cmake](https://github.com/lukka/get-cmake) v4.3.3 | [Luca K.](https://github.com/lukka) and contributors | Install CMake for release binary builds | GitHub Actions release workflow only |
| [Codecov GitHub Action](https://github.com/codecov/codecov-action) v6.0.1 | [Codecov](https://about.codecov.io/) | Upload coverage reports to Codecov | GitHub Actions coverage workflow only |

### Documentation

| Library | Author / maintainer | Role | How it's sourced |
|---|---|---|---|
| [Doxygen](https://www.doxygen.nl/) | [Dimitri van Heesch](https://github.com/doxygen) and contributors | Generate C++ API documentation | Optional local tool; installed in the GitHub Pages documentation workflow |
| [actions/configure-pages](https://github.com/actions/configure-pages) v5 | [GitHub](https://github.com/actions) | Configure GitHub Pages metadata for API docs publishing | GitHub Actions documentation workflow only |
| [actions/upload-pages-artifact](https://github.com/actions/upload-pages-artifact) v4 | [GitHub](https://github.com/actions) | Upload generated Doxygen HTML for GitHub Pages deployment | GitHub Actions documentation workflow only |
| [actions/deploy-pages](https://github.com/actions/deploy-pages) v4 | [GitHub](https://github.com/actions) | Deploy generated Doxygen HTML to GitHub Pages | GitHub Actions documentation workflow only |

## Design notes

- Data flows on **stdout**, diagnostics on **stderr**. Every command is safe to pipe.
- `-` as the input path means stdin. All commands accept it.
- `filter` and `derive` use SQL syntax â€” standard `WHERE` clauses and SQL expressions.
- SQLite-backed commands support PCRE2 `REGEXP` and `regexp_*` functions;
  NULL input does not match, and NULL or invalid patterns fail the query.
- `merge` is the keyed rerunnable import primitive; `append` is only exact-header concatenation.
- Column matching is case-insensitive by default (SQLite identifier resolution).
- `calendar` consumes fixed-shape `date,content` CSV, rejects duplicate dates, and renders locale-independent Sunday-first month tables.
- `heatmap` consumes generic dated CSV, aggregates duplicate dates, and renders a self-contained SVG through svgplot when that library is configured.

## License

csvzall is licensed under the MIT License. See [LICENSE](LICENSE).
