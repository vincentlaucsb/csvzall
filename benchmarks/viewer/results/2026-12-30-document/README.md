# Using csv::Document in the editor

30 December 2026 · [Reproduction guide](../../README.md) · [Intermediate runs and lessons](experiments/README.md)

Compare [b40954b](https://github.com/vincentlaucsb/csvzall/commit/b40954bad7eedcf05d7911ec681e1e54084cd5ed) (previous progressive indexed viewer, csv-parser `2e03677`) with [c38eef1](https://github.com/vincentlaucsb/csvzall/commit/c38eef1b0df4a590727fe36c0cacfa1179f45a8d) (csv-parser [v5.12.0](https://github.com/vincentlaucsb/csv-parser/releases/tag/v5.12.0), shared Document adapter and revised scroll scheduling). This comparison measures the complete viewer change. It cannot attribute every difference to the parser.

## Setup

- Windows 11 x64 build 26300, Intel Core i5-12400. Release builds with Ninja, MSVC 19.51 and Emscripten 6.0.0. Both native builds use the Obsidian helper profile with the same pinned SVGPlot. Both WASM builds use Vite 6.4.3. The new Release module enables link-time optimization.
- Node 25.9.0 and Playwright 1.65.0. Native and desktop WASM use Chromium 158 at 1280 × 800. The hosted WASM mobile tests use Chromium 158 with a Pixel 7 profile (412 × 839) and WebKit 27.2 with an iPhone 13 profile (390 × 664) on the same PC.
- The four-column fixture has 100,000 rows (3,966,704 bytes) or 500,000 rows (21,166,704 bytes). Each initial comparison alternates four measured pairs after one warm-up pair. A WebKit follow-up uses six measured pairs. A fresh context opens each sample. The OS file cache is warm.
- Times include grid updates and a frame opportunity for the first values. Native starts at process launch. WASM starts at iframe launch with the host buffer available. See the [measurement definitions](../../README.md#what-the-numbers-mean). Each sparse edit changes the first field. The structural save then renames the first column. Both output hashes must match before a sample can be reported.

## Measurements

Each row links to its complete samples. Values show median baseline → candidate in milliseconds except memory (MiB) and the total number of scroll gaps above 50 ms. Regenerate with `node benchmarks/viewer/report.mjs benchmarks/viewer/results/2026-12-30-document`.

| Run | Rows | Pairs | firstPaintMs | indexedMs | maxFrameGapMs | longFrames | settleMs | editMs | saveMs | structuralSaveMs | cleanMiB |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| [100k-mobile.json](100k-mobile.json) | 100000 | 4 | 222.1 → 210.2 | 922.7 → 910.2 | 22.4 → 22.6 | 0 → 0 | 133.3 → 100.1 | 81.4 → 84.3 | 126.1 → 68.8 | 463.6 → 116.3 | — |
| [100k-native.json](100k-native.json) | 100000 | 4 | 214.3 → 175.2 | 952.0 → 915.7 | 18.8 → 20.1 | 0 → 0 | 133.8 → 99.8 | 72.5 → 69.7 | 124.8 → 65.0 | 301.6 → 146.1 | 11.9 → 11.6 |
| [100k-wasm.json](100k-wasm.json) | 100000 | 4 | 205.7 → 194.2 | 914.0 → 893.8 | 19.9 → 22.6 | 0 → 0 | 133.2 → 100.2 | 84.0 → 81.5 | 121.2 → 45.3 | 431.0 → 97.8 | — |
| [100k-webkit.json](100k-webkit.json) | 100000 | 4 | 301.0 → 280.0 | 1010.5 → 989.0 | 30.5 → 29.0 | 0 → 0 | 147.5 → 107.0 | 117.4 → 117.8 | 118.8 → 80.3 | 517.4 → 172.7 | — |
| [500k-mobile.json](500k-mobile.json) | 500000 | 4 | 227.3 → 207.7 | 3596.2 → 3565.9 | 23.4 → 22.3 | 0 → 0 | 133.1 → 100.0 | 80.3 → 84.2 | 183.1 → 112.0 | 1791.8 → 427.4 | — |
| [500k-native.json](500k-native.json) | 500000 | 4 | 266.8 → 195.9 | 3756.3 → 3706.5 | 18.4 → 21.1 | 0 → 0 | 133.6 → 100.3 | 76.8 → 79.4 | 144.0 → 86.1 | 998.7 → 518.7 | 17.6 → 17.8 |
| [500k-wasm.json](500k-wasm.json) | 500000 | 4 | 237.6 → 211.3 | 3587.5 → 3588.1 | 22.1 → 22.1 | 0 → 0 | 140.9 → 100.5 | 83.2 → 83.2 | 184.3 → 107.7 | 1843.2 → 434.0 | — |
| [500k-webkit.json](500k-webkit.json) | 500000 | 4 | 308.5 → 268.5 | 3772.5 → 3731.0 | 31.5 → 31.5 | 1 → 0 | 151.5 → 107.0 | 115.6 → 141.2 | 240.3 → 145.2 | 1950.0 → 626.0 | — |
| [repeat-webkit.json](repeat-webkit.json) | 500000 | 6 | 315.0 → 288.5 | 3758.5 → 3749.0 | 26.0 → 31.0 | 1 → 0 | 145.5 → 110.0 | 121.2 → 127.3 | 249.3 → 127.9 | 2102.8 → 625.9 | — |

| Run | Rows | Pairs | indexedMiB | savedMiB | structuralMiB |
| --- | --- | --- | --- | --- | --- |
| [heap-mobile.json](heap-mobile.json) | 500000 | 1 | 69.7 → 27.9 | 69.7 → 27.9 | 69.7 → 33.6 |

## What changed

- In Chromium, the first values arrived sooner at both sizes on all three targets. The 500k-row native median improved by 71 ms. Desktop WASM improved by 26 ms and Pixel 7 emulation by 20 ms. Full indexing on desktop WASM stayed within 1 ms at 500k. Every measured open showed a partial count before the final count.
- Limiting the 40 ms debounce to vertical movement brought median time to the last row down to about 100 ms across the Chromium runs. No Chromium scroll gaps exceeded 50 ms. Median maximum gaps varied by up to 3 ms between builds.
- Sparse and structural saves became faster in every Chromium comparison. At 500k the structural operation fell from about 1.0 to 0.52 seconds native and from about 1.8 to 0.43 seconds WASM. Ordinary saves adopt Document's output index. Reordered output, dialect changes and incompatible headers still use the viewer's conversion writer and are outside these timings.
- The Pixel 7 profile showed a 3–4 ms increase in median edit interaction time. Individual paired differences changed sign. These short runs include browser input dispatch and cannot establish a change in isolated cell-write cost. Native helper memory moved by at most 0.3 MiB. The production WASM module grew from 530,258 to 543,818 bytes (+2.6%).
- A separate instrumented Pixel 7 run at 500k rows showed 69.7 → 27.9 MiB of allocated WASM linear memory after scrolling, and 69.7 → 33.6 MiB after the structural save. This is one pair with a warm-up. It excludes JS buffers, MEMFS storage and all other browser memory.
- WebKit's iPhone 13 profile showed earlier first values (301 → 280 ms at 100k and 309 → 269 ms at 500k) and faster saves. At 500k the full edit interaction increased from 116 to 141 ms. In [six additional pairs](repeat-webkit.json) it increased from 121 to 127 ms. Median double-click time was 96.9 → 97.8 ms, fill time 11.1 → 13.7 ms and Enter through the visible edit marker 14.6 → 14.8 ms. Stage medians need not sum to the total median. The largest paired swings were in the double-click step. In that repeat the median maximum frame gap increased by 5 ms, while final scroll latency fell by 36 ms. The interaction differences warrant a real-device check.
- Mobile timing uses desktop CPU and storage. Real phones, cold vault reads, sustained touch scrolling, complex quoted data, very wide schemas and constrained-device memory pressure remain unmeasured.
