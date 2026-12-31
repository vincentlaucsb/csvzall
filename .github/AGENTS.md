# GitHub Actions

These rules apply to workflows and local actions in `.github/`. Keep
`.github/CLAUDE.md` identical to this file in the same commit.

- Give every parallel compiler build an explicit positive job limit, including
  builds in scripts called by workflows. Bare `--parallel` or `make -j` can
  start unlimited compiler processes with Unix Makefiles.
- Use up to four jobs on hosted Linux and Windows runners and two on macOS.
  Keep coverage builds at two. Check a clean build on the affected runner
  before raising a limit. Compiler cache hits can hide memory pressure.
- Use `./.github/actions/build-wasm` after checkout for the WASM viewer in CI,
  releases and Pages. Keep the SDK version and job limit in that action.
- When changing a shared build, check all callers and their path filters.
  Verify packaging without publishing a release from a test branch.
