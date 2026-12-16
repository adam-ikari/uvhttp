# Contributing

Thank you for your interest in UVHTTP! This document explains how to contribute to the UVHTTP library.

## Development workflow

### Build modes

UVHTTP defines three build modes (Release, Debug, Coverage). For the full build-mode specification see [docs/dev/BUILD_MODES.md](docs/dev/BUILD_MODES.md).

**Important**: performance tests must run in Release mode, otherwise the numbers are meaningless.

### Performance measurement: never conclude from this machine

**Do not run performance measurements on this machine to draw conclusions** -- no paired A/B, no alternating runs, no median ratios. Numbers measured here may only serve non-performance judgments such as "the code path was actually executed", and must not go into a commit, a PR, or any conclusion.

The reason is that thermal throttling dominates the variance here: over 10 consecutive load runs the first 3 run at turbo clocks and the rest drop back, with CV above 40%; a different machine does not help -- cross-run variance on CI is also up to ~40% (shared VM). **Any local measurement spanning several rounds hits thermal drift**, and dropping "disturbed rounds" is a subjective choice that cannot be reproduced.

Do this instead:

1. **Compute the bound first; usually you do not need to measure** -- if the expected effect is below the noise floor (runner cross-run variance is ~40% here), skip measuring and write "expected impact below the measurement threshold".
2. **When you must measure, use the CI gate** -- the same-machine paired comparison in `.github/workflows/ci-benchmark.yml`: head and base are built in the same job on the same runner and measured alternately, then per-round ratios are paired and the median is taken.
3. **Ad-hoc manual runs** -- trigger the benchmark on CI with `workflow_dispatch`; do not run wrk locally.

Rule of thumb: before running wrk locally ask -- where will this conclusion go? Have I computed the bound? Do I really need to measure? If yes, measure on CI, not here.

### Branch strategy

`main` is the only long-lived branch and it is protected; there is no `develop` branch. Every change goes through a short-lived branch and a PR into `main`; releases trigger the gate via tag / prerelease.

**Branch naming**:
- `feat/description` - new feature
- `fix/description` - bug fix
- `refactor/description` - refactor
- `docs/description` - documentation
- `test/description` - tests
- `chore/description` - build, CI, dependency maintenance

### Steps

1. **Branch from the latest main**
   ```bash
   git switch main
   git pull --ff-only
   git switch -c fix/your-fix
   ```

2. **Develop and verify locally**
   ```bash
   make build          # Debug build
   make test           # ctest, runs every registered test
   make check-syntax   # source syntax check
   make check-docs     # EN/ZH sync + internal links
   ```
   New behavior needs a test that turns red when the implementation is broken, and must follow the style guide.

3. **Commit**
   ```bash
   git add <files>
   git commit -m "feat: describe the new feature"
   ```

4. **Push and open a PR**
   ```bash
   git push -u origin fix/your-fix
   gh pr create --base main
   ```

5. **Wait for the gates**
   - PR CI (`ci-pr.yml`) only compiles, runs cppcheck, checks doc sync and builds reduced configurations; it **does not run the full test suite**. The full suite runs in `ci-release-gate.yml` on a prerelease.
   - So `make test` must pass locally before you open the PR; "CI is not red" is not evidence that the tests pass.
   - Documentation changes must update English and Chinese in the same commit; `doc-sync-check` compares the commit times of the two files.

6. **Merge the PR**
   - At least one approving review
   - Merge into `main` once all required checks pass (the repo uses merge commits); never push to `main` directly

## Code conventions

### Commit message format

Use [Conventional Commits](https://www.conventionalcommits.org/):

```
<type>(<scope>): <subject>

<body>

<footer>
```

**Types**:
- `feat`: new feature
- `fix`: bug fix
- `docs`: documentation
- `style`: formatting (no behavior change)
- `refactor`: refactor
- `test`: tests
- `chore`: build / tooling
- `perf`: performance

**Example**:
```
feat(server): add WebSocket connection pool support

- Implement connection pool management
- Add connection timeout detection
- Optimize connection reuse

Closes #123
```

### Style

- C99
- 4-space indentation
- K&R braces
- Functions: `uvhttp_module_action`
- Types: `uvhttp_name_t`
- Constants: `UVHTTP_UPPER_CASE`

### Review checklist

Before opening a PR, make sure that:

- [ ] The code follows the project style
- [ ] Necessary unit tests were added
- [ ] All tests pass
- [ ] There are no compiler warnings
- [ ] Related documentation was updated
- [ ] Commit messages are well-formed
- [ ] No new security holes were introduced
- [ ] Memory management is correct (use `uvhttp_alloc`/`uvhttp_free`, never mix in `malloc`/`free`)
- [ ] Error handling is complete

### Easy-to-miss checkpoints in this project

Each of these caused real rework here, and each is the kind of thing that "reading the code does not show and running once may not expose":

- [ ] **The test actually runs** -- `manual/*.c` is compiled by CMake but **not registered in ctest** (only tests with `add_test` run). A test dropped into the manual directory never runs in CI. To be gated it must live in `test/unit/`.
- [ ] **A new test file compiles in reduced builds** -- the `minimal` configuration of `build-matrix` disables WebSocket/HTTPS/static-files/LRU/compression, which cuts off transitively included headers. Test files must **include the headers they call directly**, not rely on transitive includes (same reason `fuzz_*.c` needs `uvhttp_features.h`).
- [ ] **`.clang-format` has no duplicate keys** -- clang-format 18 refuses a config with a duplicate mapping key. Validate with a tool instead of by eye; PyYAML's `safe_load` **accepts** duplicate keys by default, which is a false negative.
- [ ] **fd and handle release in socket/loop tests** -- ASan cannot see fd leaks (fds are not malloc memory). Every `return`/early-exit path in a fixture must `close(fd)`; a read loop's exit condition must be based on the **body length actually received**, not a mix with the `Content-Length` value, or TCP segmentation yields a truncated body and a false failure.
- [ ] **CI step order is itself part of correctness** -- `upload-artifact`/`if: failure()` only apply to steps that **already ran**. Cleanup steps such as crash artifact upload must come after **every** Run step that a crash could interrupt, or you lose the evidence exactly when you need it most.
- [ ] **Response body length is in bytes, not characters** -- the body length argument of `uvhttp_respond` is the **byte** count of a C string. UTF-8 text counts by bytes: `"middleware test"` is 15 bytes, not 15 characters (and a Chinese string of 5 characters is 15 bytes). A wrong value truncates the response or leaves a trailing NUL, and `JSON.parse` on the front end fails outright. Prefer `strlen("...")` so the compiler computes it; examples are scanned by `scripts/ci/check_response_lengths.py` in the PR and release gates.
- [ ] **Mutation-verify that a new test has teeth** -- create the bug the test is supposed to catch (drop an iovec, break a threshold boundary) and confirm the test **turns red**. A new test that stays green when the code is broken is no test at all. The same goes for gates: the length gate was verified by changing a 15 to a 5 and confirming exit 1.
- [ ] **A new fuzz harness reaches its callback on an empty corpus** -- run a short session from an empty corpus; coverage stuck in the single digits means the target function is never reached. Drive the harness with the real API instead of inventing interfaces that do not exist (the old `fuzz_request.c` referenced a nonexistent `uvhttp_request_parse` and never compiled).

## Documentation conventions

### Language policy

UVHTTP is an international open-source project: source code, comments, and project documentation are written in English. Only the documentation website (`docs/` and `docs/zh/` under VitePress) is multilingual; README_CN.md stays as the Chinese landing page of that site.

- Keep the paired EN/ZH site pages updated in the **same commit**; `doc-sync-check` compares the last commit time of each pair, and the Chinese side must not be older than the English one.
- Local check: `bash scripts/check-doc-sync.sh --check`. CI pairs only user-facing English docs: `docs/api/`, `docs/dev/`, `docs/spec/`, `docs/releases/`, `docs/superpowers/`, `docs/code-review/` and process docs such as `AGILE.md`, `development-rhythm.md`, `release-strategy.md` are excluded, and `docs/zh/` is handled as the Chinese side; see `is_in_scope` in the script for the full list.
- Internal links: `bash scripts/check-links.sh`; or just run `make check-docs`.
- Markdown style: [docs/dev/MARKDOWN_STYLE_GUIDE.md](docs/dev/MARKDOWN_STYLE_GUIDE.md).

### Documentation categories

#### 1. Generated docs (no translation)

**Location**: `docs/api/.doxygen/xml/` (Doxygen XML) and `docs/api/generated/` (converted Markdown)

Generated from code comments; never translate or hand-edit. Regenerate with `make docs`.

#### 2. Hand-maintained docs (English)

Project docs outside the website are English only. Website pages are bilingual:
- `docs/index.md` <-> `docs/zh/index.md`
- `docs/MEMORY_SAFETY.md` <-> `docs/zh/MEMORY_SAFETY.md`
- `docs/guide/CHANGELOG.md` <-> `docs/zh/guide/CHANGELOG.md`
- `docs/guide/FAQ.md` <-> `docs/zh/guide/FAQ.md`
- `docs/guide/SECURITY.md` <-> `docs/zh/guide/SECURITY.md`
- `docs/guide/DEVELOPER_GUIDE.md` <-> `docs/zh/guide/DEVELOPER_GUIDE.md`
- `docs/guide/TESTING_GUIDE.md` <-> `docs/zh/guide/TESTING_GUIDE.md`
- `docs/dev/ARCHITECTURE.md` <-> `docs/zh/dev/ARCHITECTURE.md`
- `docs/dev/BUILD_MODES.md` <-> `docs/zh/dev/BUILD_MODES.md`
- `docs/dev/CI_CD.md` <-> `docs/zh/dev/CI_CD.md`

### File naming

- Website English page: `docs/xxx/yyy.md`
- Website Chinese page: `docs/zh/xxx/yyy.md`

### Documentation workflow

#### New page

1. Create the English page: `docs/xxx/yyy.md`
2. Create the Chinese page at the same time: `docs/zh/xxx/yyy.md`
3. Keep both in sync

#### Updating a page

1. Update the English and Chinese pages together
2. Commit both files together
3. Commit message: `docs: update <title> (EN/ZH)`

#### Code comments

Code comments are written in English so Doxygen can generate the English API reference.

### Documentation review checklist

- [ ] English and Chinese site pages both exist and are in sync
- [ ] Terminology is consistent
- [ ] Formatting is correct
- [ ] Code samples are unchanged (they are language-neutral)
- [ ] Links resolve
- [ ] Project docs (outside the website) are English only

## Testing requirements

### Running tests

```bash
cd build
make
ctest
```

### Coverage

- Target: 80%
- New features must come with tests
- Bug fixes must come with regression tests

### Choosing the test form

Not every test belongs in the same directory. The criterion is **who runs it**:

| Form | Location | Run by | Use for |
|---|---|---|---|
| Unit test | `test/unit/*.cpp` | ctest -> `ubuntu-test-fast` + `asan-gate` | Logic needing assertions, wire-level behavior, regressions |
| Fuzz harness | `test/fuzz/*.c` | nightly `ci-fuzz` | Parsing/decoding paths fed untrusted bytes |
| Manual test tool | `manual/*.c` | **Nobody** (compile only) | Long-running server processes driven by external curl |

**Every file in `manual/` is a long-running server, not an automated test.** They were moved out of `test/integration/` precisely so nobody believes CI runs them: all are `uv_run(loop, UV_RUN_DEFAULT)` that never returns, plus a printed usage line for curl. CMake calls `add_test` only for `test/unit/*.cpp`; files in the manual directory are compiled and **never executed** -- registering them would just hit `ctest --timeout 90` and be killed.

**Do not use `assert()` for verification in those files.** CI only compiles them; a Release build defines `NDEBUG`, so `assert()` disappears entirely and `exit=0` proves nothing. A local `make build` is Debug, where `assert()` does fire -- neither outcome is a reproducible test signal. If you need assertions, write a gtest in `test/unit/`.

**Before editing a `.c` file, confirm which configurations compile it.** Some source files are wrapped whole in `#if UVHTTP_FEATURE_*` (e.g. `src/uvhttp_lru_cache.c` is wrapped in `UVHTTP_FEATURE_STATIC_FILES`), and the local default `build/` has that feature off -- **the file does not compile locally at all**, so a local `make` passing proves nothing. Check with:

```bash
grep -n 'if UVHTTP_FEATURE' src/<file>.c
```

If the file is wrapped, build once with that feature enabled (only the matching `build-matrix` entry does). Likewise, if you use `UVHTTP_UNUSED` (defined in `uvhttp_features.h`), make sure the file includes it -- getting `UVHTTP_FEATURE_*` through an indirect include does not mean you got `UVHTTP_UNUSED`.

To test real socket behavior, start a real server with gtest (`uv_tcp_getsockname` for the actual port + a blocking socket + a `uv_run(UV_RUN_NOWAIT)` pump loop); see `test/unit/test_zerocopy_threshold_wire.cpp`. Derive size/threshold parameters from the macro under test (e.g. `UVHTTP_ZEROCOPY_MIN_BODY`) rather than hard-coding them, so changing the configuration does not require changing the test.

## Release process

The full process is in [`docs/release-strategy.md`](docs/release-strategy.md). In short:

1. **Prerelease**: full tests pass (ASan/UBSan/ctest) -> update the `VERSION` file + `docs/guide/CHANGELOG.md` (EN+ZH) -> create and push the Git tag `vX.Y.Z` -> `gh release create vX.Y.Z --prerelease` -> the same-machine paired benchmark gate (`ci-benchmark`, head vs the previous release, 10% threshold) runs automatically.
2. **Promote**: once the benchmark gate is green -> `gh release edit vX.Y.Z --latest` (drop the prerelease flag) -> merging main through a PR triggers the docs deployment.

### Pre-release checklist

- [ ] All tests pass (`make test`)
- [ ] ASan clean (`asan-gate`)
- [ ] UBSan clean (`test-ubsan` in `ci-nightly`)
- [ ] `build-matrix` compiles in every configuration (all-on / minimal / router-cache / static-files / no-compression)
- [ ] `code-quality-check` (cppcheck) passes
- [ ] `doc-sync-check` + `check-links` pass
- [ ] The four ci-fuzz harnesses do not crash
- [ ] CHANGELOG updated (EN+ZH)
- [ ] VERSION updated
- [ ] Git tag created and pushed
- [ ] **Benchmark regression gate passes** (CI / gate green) -- the core quality gate, comparing head against the previous release
- [ ] Prerelease created (`--prerelease`)
- [ ] Final release confirmed once the gate is green (`--latest`)

### Hotfix

Create `hotfix/vX.Y.Z` from main -> fix and test -> merge back into main via PR -> go through the same two-stage prerelease + gate (never skip the gate).

## Reporting problems

### Bug reports

Use GitHub Issues and include:

- A clear title and description
- Reproduction steps
- Expected behavior
- Actual behavior
- Environment (OS, compiler version, ...)
- Relevant logs or error messages

### Feature requests

Use GitHub Issues and describe:

- The feature and its use cases
- The expected behavior
- Possible implementation approaches
- Priority (low/medium/high)

## Code of conduct

- Respect all contributors
- Give constructive criticism
- Focus on code quality
- Stay professional and friendly

## License

By contributing code you agree that your contribution is released under the MIT license.

## Contact

- Homepage: https://github.com/adam-ikari/uvhttp
- Issues: https://github.com/adam-ikari/uvhttp/issues
- Discussions: https://github.com/adam-ikari/uvhttp/discussions

Thank you for contributing!
