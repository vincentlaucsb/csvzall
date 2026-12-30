# csvzall benchmarks

Run these opt-in benchmarks from the repository root. Each directory contains a workload, commands and dated results, following the [csv-parser benchmark layout](https://github.com/vincentlaucsb/csv-parser/tree/master/benchmarks).

| Case | Workload | History |
| --- | --- | --- |
| [Viewer](viewer/README.md) | First visible values, indexing, rapid scrolling, editing, saving and memory in native and WASM viewers | [Document migration](viewer/results/2026-12-30-document/README.md) |

For each comparison, keep the raw samples, revisions, build settings, input identity and interpretation together under `results/YYYY-MM-DD-description/`. Record unsuccessful experiments and follow-up measurements. Keep binaries, generated CSVs and scratch results under the ignored `out/` directory.
