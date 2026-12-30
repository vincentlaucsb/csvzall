# Intermediate measurements

All pairs compare against the previous indexed viewer at `b40954b`. See the [final comparison](../README.md) for the machine, workload, final revision and limitations. Run `node benchmarks/viewer/report.mjs benchmarks/viewer/results/2026-12-30-document/experiments` to regenerate the medians. The JSON records preserve all measured pairs. The first two sets were working builds identified by artifact hashes.

| Stage | Observation | Decision |
| --- | --- | --- |
| [initial](initial-100k-mobile.json) | Switching to Document improved structural saves. First values on Pixel 7 emulation took 210.0 → 224.7 ms, slower in all four pairs. The WASM module grew from 530,258 to 571,432 bytes. | Share the 256 KiB dialect sample, skip the single-quote probe when the sample contains no apostrophe, let MEMFS own the transferred buffer and enable link-time optimization for Release WASM. |
| [open](open-100k-mobile.json) | Across six pairs, mobile first values took 223.4 → 215.6 ms. The final scroll took 134.0 → 149.6 ms. | Repeat on a larger fixture. These changes were measured together, so this run cannot isolate the contribution of any one optimization. |
| [document](document-500k-native.json) | At `615fc28`, the short-header safeguard is included. A native single-cell save took 137.3 → 146.9 ms at 500k rows and [121.8 → 130.9 ms at 100k](document-100k-native.json). On [mobile at 500k](document-500k-mobile.json) the final scroll moved in the opposite direction from the first test. | Check the grid refresh. The old datasource restarted a 40 ms timer with each block, even on a stationary save. Start that timer only on vertical movement. This reduces end-to-end latency on both builds' shared UI path. It does not isolate native writer throughput. |

The original driver always recorded the progressive-count flag. Later runs also assert it for large fixtures. Every archived sample with that field reported a partial count.
