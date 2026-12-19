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

# name|cmake flags|run fast tests (matches matrix run-tests + ubuntu-test-fast)
CONFIGS=(
  "examples|-DBUILD_EXAMPLES=ON|yes"
  "all-on|-DBUILD_WITH_STATIC_FILES=ON -DBUILD_WITH_ROUTER_CACHE=ON|yes"
  "minimal|-DBUILD_WITH_WEBSOCKET=OFF -DBUILD_WITH_HTTPS=OFF -DBUILD_WITH_STATIC_FILES=OFF -DBUILD_WITH_COMPRESSION=OFF -DBUILD_WITH_MIMALLOC=OFF|yes"
  "router-cache|-DBUILD_WITH_ROUTER_CACHE=ON|yes"
  "static-files|-DBUILD_WITH_STATIC_FILES=ON|yes"
  "no-compression|-DBUILD_WITH_COMPRESSION=OFF|yes"
  "custom-alloc|-DUVHTTP_ALLOCATOR_TYPE=2 -DBUILD_WITH_MIMALLOC=OFF|yes"
  "examples-static|-DBUILD_EXAMPLES=ON -DBUILD_WITH_STATIC_FILES=ON|no"
  "tls-only|-DBUILD_WITH_HTTPS=ON -DBUILD_WITH_WEBSOCKET=OFF|yes"
  "async-stop|-DENABLE_ASYNC_STOP=ON|yes"
  "lto|-DENABLE_LTO=ON|yes"
  "dev-mode|-DENABLE_DEV_MODE=ON|yes"
  "mimalloc|-DUVHTTP_ALLOCATOR_TYPE=1 -DBUILD_WITH_MIMALLOC=ON|yes"
)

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

echo ""
if [ "$failed" -eq 0 ]; then
  echo "PASS: release-gate local mirror — $total/$total configurations green."
else
  echo "FAIL: $failed/$total configurations failed (see logs in $BUILD_ROOT)."
fi
exit "$failed"
