#!/usr/bin/env bash
# Reproduce the compile + fast-test surface of .github/workflows/ci-release-gate.yml
# locally, with the EXACT cmake flags each job uses.
#
# Why this exists: v3.1.2's first pre-release gate failed on four issues that
# local four-config testing never touched. The gap was the flags, not the tests:
#   - ubuntu-build passes -DBUILD_EXAMPLES=ON (local default is OFF)
#   - build-matrix covers minimal / all-on / static-files feature cuts
# Local "all green" on build/build_static/ASan/UBSan did not imply CI green.
#
# Run from anywhere:  bash scripts/ci/verify-release-gate.sh
# Override output root: BUILD_ROOT=/path bash scripts/ci/verify-release-gate.sh
# Run a subset:         CONFIG_FILTER="lto mimalloc" bash scripts/ci/verify-release-gate.sh

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_ROOT="${BUILD_ROOT:-${TMPDIR:-/tmp}/uvhttp-release-gate}"
JOBS="${JOBS:-$(nproc)}"

# The matrix is read from the workflow itself: a second copy here is what went
# stale before (the workflow gained async-stop/lto/dev-mode/mimalloc while this
# list did not). ubuntu-build is a separate job, not a matrix entry, so it is
# added by hand; its tests run in the matrix configs anyway.
MATRIX_FILE="${MATRIX_FILE:-$ROOT/.github/workflows/ci-release-gate.yml}"
CONFIGS=("ubuntu-build|-DBUILD_EXAMPLES=ON|yes")
while IFS='|' read -r name flags run_tests; do
  CONFIGS+=("$name|$flags|$run_tests")
done < <(awk '
  /^          - name: /    { name=$3 }
  /^            flags: /  { flags=$0; sub(/^ *flags: /, "", flags); gsub(/"/, "", flags) }
  /^            run-tests: / { print name "|" flags "|" ($2 == "true" ? "yes" : "no") }
' "$MATRIX_FILE")

# Strict: every matrix entry must have produced one config (+ ubuntu-build).
# A partial parse (e.g. a re-formatted entry) must fail loudly, not run fewer.
matrix_entries="$(grep -c '^          - name: ' "$MATRIX_FILE" || true)"
if [ "${#CONFIGS[@]}" -ne $((matrix_entries + 1)) ]; then
  echo "verify-release-gate: parsed ${#CONFIGS[@]} configs from $MATRIX_FILE," \
       "expected $((matrix_entries + 1))" >&2
  exit 2
fi

mkdir -p "$BUILD_ROOT"
failed=0
total=0

# shellcheck disable=SC2086
# $flags must stay unquoted: each CONFIGS entry holds several -D... arguments
# that cmake needs as separate argv entries. Quoting it collapses them into one.

for entry in "${CONFIGS[@]}"; do
  IFS='|' read -r name flags run_tests <<<"$entry"
  # Optional narrow run: CONFIG_FILTER="lto mimalloc" runs only those.
  if [ -n "${CONFIG_FILTER:-}" ] &&
     ! printf '%s\n' ${CONFIG_FILTER} | grep -qx "$name"; then
    continue
  fi
  total=$((total + 1))
  dir="$BUILD_ROOT/$name"
  # Logs live outside the build tree so they survive the per-config cleanup.
  log_cfg="$BUILD_ROOT/$name-configure.log"
  log_build="$BUILD_ROOT/$name-build.log"
  log_test="$BUILD_ROOT/$name-test.log"
  echo "==> [$name] cmake $flags"

  # Each target compiles the sources independently; many full trees exhaust
  # the disk. Clean the build tree on every exit path, keeping only the logs.
  if ! cmake -S "$ROOT" -B "$dir" -DCMAKE_BUILD_TYPE=Release $flags >"$log_cfg" 2>&1; then
    echo "FAIL [$name] configure"; tail -5 "$log_cfg"; failed=$((failed + 1)); rm -rf "$dir"; continue
  fi
  if ! cmake --build "$dir" -j"$JOBS" >"$log_build" 2>&1; then
    echo "FAIL [$name] build"; grep -E 'error:|Error [0-9]' "$log_build" | head -8; failed=$((failed + 1)); rm -rf "$dir"; continue
  fi

  if [ "$run_tests" = yes ]; then
    # Same shape as .github/actions/run-tests (test-type: fast).
    if ! ctest --test-dir "$dir" --output-on-failure -j"$JOBS" --timeout 90 --schedule-random -E "slow|stress|memory" >"$log_test" 2>&1; then
      echo "FAIL [$name] fast tests"; grep -E 'FAILED|Failure|Errors while' "$log_test" | head -8; failed=$((failed + 1)); rm -rf "$dir"; continue
    fi
    echo "PASS [$name] $(grep -oE '[0-9]+/[0-9]+ Test' "$log_test" | tail -1)"
  else
    echo "PASS [$name] (compile-only)"
  fi
  rm -rf "$dir"
done

if [ -n "${CONFIG_FILTER:-}" ] && [ "$total" -eq 0 ]; then
  echo "verify-release-gate: CONFIG_FILTER matched no configuration:" \
       "$CONFIG_FILTER" >&2
  exit 2
fi

echo ""
if [ "$failed" -eq 0 ]; then
  echo "PASS: release-gate local mirror — $total/$total configurations green."
else
  echo "FAIL: $failed/$total configurations failed (see logs in $BUILD_ROOT)."
fi
exit "$failed"
