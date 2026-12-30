# Viewer benchmark

[Historical runs and lessons from migrating to csv::Document](results/2026-12-30-document/README.md)

Compare the same CSV editor workflow in two Release builds. The driver uses the real grid and a fresh browser context per sample. It reuses the viewer project's Playwright installation. The fixture generator is shared with the older [native startup benchmark](../../src/viewer_wasm/web/e2e/bench-native.mjs).

## Build both revisions

Use separate checkouts with their pinned submodules. Run these commands from each root with Node, CMake, Ninja, the native compiler and an activated Emscripten SDK. On Windows use a Visual Studio developer shell. Use fresh build directories and the same compiler, dependency overrides and build type for both revisions.

```sh
git submodule update --init --recursive
npm install --prefix src/viewer_wasm/web
cmake -S . -B out/bench-native -G Ninja -DCMAKE_BUILD_TYPE=Release -DCSVZALL_OBSIDIAN_BUILD=ON -DCSVZALL_PREFER_SIBLING_CSV_PARSER=OFF
cmake --build out/bench-native --target csvzall --parallel
emcmake cmake -S . -B out/build/wasm -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DCSVZALL_PREFER_SIBLING_CSV_PARSER=OFF
cmake --build out/build/wasm --target csvzall_viewer_wasm --parallel
npm run build --prefix src/viewer_wasm/web
```

Install Chromium once with `npx playwright install chromium` from `src/viewer_wasm/web`. Run the driver from the candidate root, replacing `../before` with the baseline checkout. Append `.exe` to both native paths on Windows. Use a shell that writes UTF-8 for redirected stdout.

```sh
mkdir out/comparison
node benchmarks/viewer/compare.mjs native ../before/out/bench-native/csvzall out/bench-native/csvzall 100000 6 > out/comparison/small-native.json
node benchmarks/viewer/compare.mjs wasm ../before/src/viewer_wasm/web/dist src/viewer_wasm/web/dist 100000 6 > out/comparison/small-wasm.json
node benchmarks/viewer/compare.mjs mobile ../before/src/viewer_wasm/web/dist src/viewer_wasm/web/dist 100000 6 > out/comparison/small-mobile.json
node benchmarks/viewer/report.mjs out/comparison
```

Repeat with `500000 4` and new output names. The last two parameters are rows and measured pairs. The driver discards one warm-up pair, then alternates which build goes first. Progress goes to stderr. Each JSON file includes sample order, environment, input and expected SHA-256 hashes, and native executable or WASM module hashes. Record the source commits separately to identify the full web bundle. Use an idle machine and run one comparison at a time.

## What the numbers mean

- **Open** starts just before native process creation or the creation of the hosted WASM iframe. Native includes the helper's file read and HTTP startup. WASM starts with the host's file buffer in hand and includes loading the app, the worker, WASM initialization and transfer. This excludes vault I/O, starting Chromium and launching Obsidian. Service workers are blocked.
- **First values** waits for the visible first grid cell to contain `r-0` and allows a frame for paint. This is a frame-based proxy for display. At 100,000 rows or more the driver also requires a partial count before the exact count. **Indexed** uses the same start time and ends when the correct final row count appears.
- **Scroll** advances from top to bottom in 24 animation frames. Record the maximum frame gap, count gaps over 50 ms and measure from the final scroll assignment through one frame after the expected last row appears. The test fails if the row never arrives.
- **Edit** includes Playwright double-click, filling the editor, Enter and the visible change marker. The driver also records these stages separately as `doubleClickMs`, `fillMs` and `commitMs`. The initial comparison predates the stage breakdown. **Save** measures from clicking Save through an idle saved grid showing the edited cell, first for a single edit, then after renaming a column. The WASM host acknowledges the save immediately. After each timing, verify the entire file against the independently generated expected bytes.
- **Memory** samples native helper resident memory after scrolling back to the top. Set `CSVZALL_BENCH_HEAP=1` for a separate WASM run to measure allocated linear memory after scrolling and after each save. The local server instruments only its in-memory copy of the worker and omits timings. This excludes browser, JS and filesystem buffers. Neither measurement is a process peak.
- **Mobile** uses Playwright's Pixel 7 Chromium profile and the mobile host option on the same desktop CPU. For an additional iPhone 13 profile, install WebKit with `npx playwright install webkit` from the web directory and repeat the mobile command with target `webkit` and a fresh output filename. The same scripted grid actions run across targets. Test on device for touch, thermal, memory pressure and WebView behavior.

The report shows before → after medians, except `longFrames` which totals gaps over 50 ms. Compare within each target and check the raw paired deltas. Investigate repeatable changes across runs. Frame boundaries and browser scheduling can move an individual measurement by a frame. Keep the evidence for any tradeoffs alongside the report.
