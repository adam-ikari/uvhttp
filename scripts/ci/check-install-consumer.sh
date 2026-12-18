#!/usr/bin/env bash
# Install the built package into a throwaway prefix and consume it the way a
# downstream project does: find_package(uvhttp) + link uvhttp::uvhttp + run.
# Guards the packaging surface (install rules, export set, config template,
# dependency imported targets) which otherwise only breaks at release time.
#
# Usage: scripts/ci/check-install-consumer.sh [build-dir]   (default: build)
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${1:-build}"
case "$BUILD_DIR" in
    /*) ;;
    *) BUILD_DIR="$REPO_ROOT/$BUILD_DIR" ;;
esac

if [ ! -f "$BUILD_DIR/CMakeCache.txt" ]; then
    echo "check-install-consumer: no configured build at $BUILD_DIR" >&2
    exit 2
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

prefix="$tmp/prefix"
consumer="$tmp/consumer"

echo "== install to $prefix"
cmake --install "$BUILD_DIR" --prefix "$prefix" >/dev/null

mkdir -p "$consumer"
cat > "$consumer/main.c" <<'EOF'
#include <stdio.h>
#include <uvhttp.h>

int main(void) {
    uv_loop_t* loop = uv_loop_new();
    uvhttp_server_t* server = NULL;
    uvhttp_error_t err = uvhttp_server_new(loop, &server);
    if (err == UVHTTP_OK) {
        uvhttp_server_free(server);
    }
    uv_loop_close(loop);
    printf("uvhttp %s server_new=%d\n", uvhttp_get_version_string(), (int)err);
    return err == UVHTTP_OK ? 0 : 1;
}
EOF
cat > "$consumer/CMakeLists.txt" <<'EOF'
cmake_minimum_required(VERSION 3.16)
project(uvhttp_consumer C)
find_package(uvhttp REQUIRED)
add_executable(app main.c)
target_link_libraries(app PRIVATE uvhttp::uvhttp)
EOF

echo "== build consumer against the installed package"
cmake -S "$consumer" -B "$consumer/build" \
    -DCMAKE_PREFIX_PATH="$prefix" >/dev/null
cmake --build "$consumer/build" -j >/dev/null

echo "== run consumer"
out="$("$consumer/build/app")"
echo "$out"
case "$out" in
    "uvhttp "*" server_new=0") ;;
    *)
        echo "check-install-consumer: unexpected consumer output" >&2
        exit 1
        ;;
esac

# ---------------------------------------------------------------------------
# pkg-config consumer (the other documented way in: INSTALL_CMAKE.md).
# The .pc pins prefix at configure time, so `cmake --install --prefix` does
# not rewrite it (accepted tradeoff). Override it here to the real prefix;
# a consumer that configured CMAKE_INSTALL_PREFIX gets it for free.
# ---------------------------------------------------------------------------
if ! command -v pkg-config >/dev/null 2>&1; then
    echo "check-install-consumer: pkg-config not installed" >&2
    exit 1
fi

echo "== pkg-config consumer"
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
pkg_cflags="$(pkg-config --define-variable=prefix="$prefix" --cflags uvhttp)"
pkg_libs="$(pkg-config --define-variable=prefix="$prefix" --static --libs uvhttp)"
# shellcheck disable=SC2086  # the flags must split into separate words
"${CC:-cc}" "$consumer/main.c" $pkg_cflags $pkg_libs -o "$consumer/pkgapp"
pkg_out="$("$consumer/pkgapp")"
echo "$pkg_out"
case "$pkg_out" in
    "uvhttp "*" server_new=0") ;;
    *)
        echo "check-install-consumer: unexpected pkg-config consumer output" >&2
        exit 1
        ;;
esac

echo "check-install-consumer: OK"
