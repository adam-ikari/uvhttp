# CI/CD Workflow Guide

This page describes the workflows that exist in `.github/workflows/` today. The
workflow files are the source of truth; update this page when a trigger or job
changes.

There is no `ci-push.yml` and no `develop` branch. All changes land on `main`
through pull requests, and releases are staged with tags and GitHub
prereleases.

## Workflow Map

| Workflow | Trigger | Purpose |
|---|---|---|
| `ci-pr.yml` | PR opened/synchronized/reopened against `main` | Compile, cppcheck, test-validity check, doc sync/links, build matrix. **Does not run tests.** |
| `ci-release-gate.yml` | GitHub release published (stable or prerelease), or manual dispatch | Build, fast tests, tested build matrix, ASan gate. Skips `nightly-*` tags. |
| `ci-benchmark.yml` | Release published (non-nightly), or manual dispatch | Same-runner paired benchmark regression gate. |
| `ci-nightly.yml` | Daily 00:00 UTC, or manual dispatch | All-on build, security scan, coverage, stress, UBSan, TSAN, failure issue. |
| `ci-fuzz.yml` | Daily 03:17 UTC, or manual dispatch | libFuzzer harness runs. |
| `weekly-retro-check.yml` | Friday 11:00 UTC, or manual dispatch | Checks that `docs/dev/weekly/<YYYY>-W<WW>.md` exists. |
| `deploy-docs.yml` | Push to `main` touching docs paths, or manual dispatch | Doxygen + API Markdown + VitePress build, deploy to GitHub Pages. |

## Pull Requests (`ci-pr.yml`)

Gates that run on every PR (`ci-pr.yml`):

- **`ubuntu-build`** — Release build with `BUILD_EXAMPLES=ON`, zero-warning
  check, an installed-package consumer smoke test (CMake `find_package` and
  `pkg-config`), the `add_subdirectory` embedding example built and queried
  over HTTP, artifact upload.
- **`macos-build`** — compile-only on `macos-latest`; non-blocking because the
  runner queue can cancel it.
- **`code-quality-check`** — cppcheck over `src/` with `--error-exitcode=1`,
  plus `scripts/ci/check_test_validity.py --strict` to reject always-green
  tests.
- **`doc-sync-check`** — for EN docs changed outside `docs/zh/`, `docs/api/`,
  `docs/dev/`, and `docs/spec/`, runs `scripts/check-doc-sync.sh --check`;
  always runs `scripts/check-links.sh` and `scripts/check-brain.sh`.
- **`build-matrix`** — compiles ten configurations: `all-on`, `minimal`,
  `router-cache`, `static-files`, `no-compression`, `custom-alloc`,
  `async-stop`, `dev-mode`, `mimalloc`, and `no-tests`.
- **`build-32bit`** — full i386 build of the library, vendored dependencies,
  tests, and a minimal consumer link.

Tests intentionally do not run here. Run them locally:

```bash
make build && make test
```

## Release Gate (`ci-release-gate.yml`)

The gate fires on the `release` event with type `published`, which covers both
stable releases and prereleases created by
`gh release create <tag> --prerelease`. Drafts do not trigger it. Runs for tags
starting with `nightly-` are skipped because nightly covers them.

Jobs:

- **`ubuntu-build`** — Release build with examples.
- **`ubuntu-test-fast`** — fast suite through the reusable `run-tests` action.
- **`build-matrix`** — twelve configurations: all-on, minimal, router-cache,
  static-files, no-compression, custom-alloc, tls-only, async-stop, lto,
  dev-mode, and mimalloc run fast tests; examples-static is compile-only
  (the default examples build skips `04_static_files` behind the feature
  gate).
- **`asan-gate`** — Debug + ASan with static files and router cache enabled,
  full suite, serial execution.
- **`generate-summary`** — aggregates results.

The benchmark gate lives in `ci-benchmark.yml` and fires on the same prerelease
event, so a red benchmark blocks promotion to a stable release.

## Nightly and Scheduled Work

`ci-nightly.yml` runs:

- all-on build (`BUILD_WITH_STATIC_FILES=ON`, `BUILD_WITH_ROUTER_CACHE=ON`);
- security scan (CodeQL);
- coverage (`lcov`, report artifact, Codecov upload);
- stress tests;
- UBSan tests;
- TSAN tests (data races; the fixtures were made race-free first);
- an issue is created when the run fails.

`ci-fuzz.yml` runs the libFuzzer harnesses daily. `weekly-retro-check.yml`
enforces the Friday retro artifact described in
[development-rhythm.md](../development-rhythm.md).

## Option Coverage

Every CMake option is either exercised by a gate or explicitly left out.
An opt-in switch that no configuration turns on only protects dead source
lines (`ENABLE_ASYNC_STOP` and `ENABLE_DEV_MODE` were exactly that until they
were added to the matrix).

`scripts/ci/check-option-table.py` enforces this table in two directions: every
`option()` in `CMakeLists.txt` must have a row, and every `-D` flag passed from
`.github/workflows` must either be a row or a standard CMake/CTest variable
(for example `CMAKE_BUILD_TYPE` or `CMAKE_EXPORT_COMPILE_COMMANDS`). A new
workflow flag without a table entry fails the PR gate instead of being
rediscovered later.

| Option | Default | Exercised by |
|---|---|---|
| `BUILD_WITH_WEBSOCKET` | ON | default; `minimal` builds it OFF |
| `BUILD_WITH_HTTPS` | ON | default; `minimal` builds it OFF |
| `BUILD_WITH_COMPRESSION` | ON | default; `no-compression` builds it OFF |
| `BUILD_WITH_MIMALLOC` | OFF unless `UVHTTP_ALLOCATOR_TYPE=1` | `mimalloc` turns it ON; `custom-alloc` and `minimal` OFF |
| `BUILD_BENCHMARKS` | ON | built everywhere; `ci-benchmark.yml` runs them |
| `BUILD_WITH_STATIC_FILES` | OFF | `static-files`, `all-on`, ASan, nightly, TSAN, LTO |
| `BUILD_WITH_ROUTER_CACHE` | OFF | `router-cache`, `all-on`, ASan, nightly, TSAN |
| `BUILD_EXAMPLES` | OFF | `ubuntu-build`, `examples-static`, `examples/embedding` |
| `BUILD_TESTS` | ON | `no-tests` builds it OFF |
| `ENABLE_ASYNC_STOP` | OFF | `async-stop` |
| `ENABLE_DEV_MODE` | OFF | `dev-mode` |
| `ENABLE_LTO` | OFF | `lto` (release gate) |
| `ENABLE_FASTER_MATH` | OFF | `faster-math` (compile) |
| `ENABLE_ASAN` | OFF | `asan-gate`, nightly |
| `ENABLE_UBSAN` | OFF | nightly |
| `ENABLE_TSAN` | OFF | nightly |
| `ENABLE_COVERAGE` | OFF | nightly |
| `ENABLE_DEBUG` | OFF | not gated: `CMAKE_BUILD_TYPE=Debug` already gives `-O0 -g`, and the logging it enables is covered by `dev-mode` |
| `ENABLE_HARDENING`, `ENABLE_STACK_PROTECTION`, `ENABLE_FORTIFY_SOURCE` | ON | always on; ON/OFF flag changes were verified manually in the v3.0 mechanism audit |
| `UVHTTP_ALLOCATOR_TYPE` | 0 | `custom-alloc` (2), `mimalloc` (1) |

## Benchmark Gate (`ci-benchmark.yml`)

The benchmark gate compares head and base on the same runner in the same job,
alternating rounds, and gates on the median of paired ratios. Gate endpoints
are `/`, `/json`, and `/large`; a missing endpoint fails closed.

- Default base: previous published release.
- Manual runs accept `rounds`, `duration`, `endpoints`, and `base_ref`.
- Do not derive performance conclusions from local multi-round runs. See the
  measurement policy in [CONTRIBUTING.md](https://github.com/adam-ikari/uvhttp/blob/main/CONTRIBUTING.md).

## Documentation Deployment (`deploy-docs.yml`)

Triggers on pushes to `main` that touch `docs/**`, `docs/Doxyfile`,
`scripts/docs/convert_xml_to_markdown.js`, or the workflow itself. It runs
Doxygen, converts XML to Markdown, refreshes the doc-sync status, builds
VitePress, and deploys `docs/.vitepress/dist` to GitHub Pages.

Local equivalent:

```bash
make docs          # Doxygen + API Markdown + VitePress build
make check-docs    # doc sync + internal links
```

## Reproducing CI Locally

| CI job | Local command |
|---|---|
| `ubuntu-build` | `make build-release CMAKE_FLAGS="-DBUILD_EXAMPLES=ON"` |
| `code-quality-check` | `cppcheck --enable=warning,performance,portability --error-exitcode=1 --suppress=toomanyconfigs -D'UVHTTP_STRINGIFY(x)=#x' -DUVHTTP_FEATURE_TLS=1 src/` |
| `doc-sync-check` | `make check-docs` (also `bash scripts/check-brain.sh`) |
| `build-matrix` | `make build-release CMAKE_FLAGS="<matrix flags>"` |
| `ubuntu-test-fast` | `ctest --test-dir build_release --output-on-failure` |
| `asan-gate` | `make verify-memory-safety` |
| coverage | `make build-coverage && make coverage` |
| docs deployment | `make docs` |

## Common Failures

| Symptom | Cause and fix |
|---|---|
| `doc-sync-check` red | EN and ZH must be updated in the same commit; ZH must not be older. |
| `minimal` matrix red | Test or source relies on a transitive include that feature trimming removed. Include headers directly. |
| ASan job sees zero tests | Static-file tests are skipped when `BUILD_WITH_STATIC_FILES=OFF`; the gate enables it explicitly. |
| Release gate did not run | A draft release does not fire `published`; publish the prerelease. |
| Benchmark gate fails closed | An endpoint in `GATE_ENDPOINTS` produced no CSV row. |
