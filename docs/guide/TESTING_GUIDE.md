# UVHTTP Testing Guide

This page covers how tests are built, registered, and run. It applies to
UVHTTP 3.x.

## How Tests Are Discovered

The top-level `CMakeLists.txt` globs `test/unit/test_*.cpp`. Each file becomes a
standalone GoogleTest binary under `build/dist/bin/<test_name>` and is
registered with `add_test`, so `ctest` picks it up automatically.

There is no `test/CMakeLists.txt`. Do not add one, and do not maintain a manual
list of test files.

Files under `manual/` are compiled but deliberately **not** registered in ctest,
because they run `uv_run(UV_RUN_DEFAULT)` and never return. Put assertion tests
in `test/unit/`.

## Test Layout

```text
test/
├── unit/                 # gtest *.cpp, auto-globbed and registered
├── mock/                 # libuv_mock.c/.h used by link-wrapped tests
├── certs/                # TLS test certificates
├── scripts/              # certificate / helper scripts
├── coverage/             # coverage helpers
└── README.md
manual/                   # long-running manual servers, not in ctest
```

Naming has build effects:

- `test_*_mock*.cpp` and `test_*_libuv_fail*.cpp` link `libuv_mock` and receive
  the `-Wl,--wrap=uv_*` options automatically.
- Files matching `*websocket*`, `*tls*`, or `*compression*` are skipped when the
  corresponding feature is disabled in the build.

## Running Tests

```bash
# Debug build, then every registered test
make build
make test

# Equivalent direct invocation
ctest --test-dir build --output-on-failure

# One test by name (or run its binary directly)
ctest --test-dir build -R test_router --output-on-failure
build/dist/bin/test_router_full_coverage

# Memory-safety gate: ASan and UBSan over the full suite
make verify-memory-safety

# Coverage report at build_coverage/coverage_html/index.html
make build-coverage
make coverage
```

`make test` is the local equivalent of what the release gate runs. PR CI only
compiles and runs static analysis, so a green PR does not prove tests pass.

## Writing a Test

```cpp
#include <gtest/gtest.h>

#include "uvhttp_router.h"

TEST(RouterTest, CreateRouter) {
    uvhttp_router_t* router = nullptr;

    uvhttp_error_t result = uvhttp_router_new(&router);

    EXPECT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_router_free(router);
}
```

Rules that matter in this repository:

1. **Include what you use.** Minimal builds disable features and drop
   transitive includes; a test must include every header it calls directly.
2. **Use the real API.** Do not invent functions or drive internals that normal
   embedding code cannot reach.
3. **Clean up every path.** Free connections/servers and close socket fds on
   every early return. ASan does not detect fd leaks.
4. **Assert something.** Tests with no assertions, commented-out assertions, or
   assertions hidden behind unconditional control flow are rejected by
   `scripts/ci/check_test_validity.py --strict`.
5. **Mutation-check new tests.** Break the implementation the test is supposed
   to protect and confirm the test turns red. A test that stays green when the
   bug is reintroduced provides no protection.

## Mocking libuv

`test/mock/libuv_mock.c` replaces libuv symbols at link time. CMake applies the
wrap options for you based on the filename; do not copy them into test files.

```cpp
#include "libuv_mock.h"

TEST(ServerTest, ListenFailure) {
    libuv_mock_reset();
    libuv_mock_set_enabled(true);
    libuv_mock_set_uv_listen_result(-1);

    /* ...drive the code under test... */

    libuv_mock_reset();
}
```

The mock records calls and can trigger callbacks manually:

```cpp
size_t calls = 0;
libuv_mock_get_call_count("uv_listen", &calls);
EXPECT_EQ(calls, 1);
```

See `test/mock/libuv_mock.h` for the complete control, return-value, and
callback-trigger interfaces.

## Sanitizers and Coverage

| Command | Build | What it checks |
|---|---|---|
| `make verify-memory-safety` | `build_asan`, `build_ubsan` | Leaks, use-after-free, overflows, undefined behavior |
| `make build-coverage && make coverage` | `build_coverage` | Line/function/branch coverage |

Coverage floors are enforced: `make coverage` and the nightly job fail when
library coverage drops below **79% lines, 93% functions or 71% branches**
(baseline at v3.1.2: 80.4 / 94.8 / 72.5). The floor catches regressions; raise
it when the baseline improves.

`make verify-memory-safety` builds Debug with ASan, then Debug with UBSan, and
runs the full registered suite in both trees. The CI release gate runs a
separate ASan job with static files and router cache enabled; nightly adds
coverage, stress, and UBSan jobs.

To inspect a single finding:

```bash
cd build_asan
ctest --output-on-failure -R <test_name>
```

## CI Responsibilities

| Stage | Tests run |
|---|---|
| PR (`ci-pr.yml`) | None — compile, cppcheck, doc sync, build matrix only |
| Prerelease (`ci-release-gate.yml`) | Fast suite, build matrix, ASan |
| Nightly (`ci-nightly.yml`) | Coverage, stress, UBSan |

Because PR CI does not execute tests, run `make test` locally before opening a
PR.

## Common Questions

### Q1: How do I test asynchronous callbacks?

Use the mock to feed bytes and fire the read callback directly. See
[Mocking libuv](#mocking-libuv) for the wrap mechanics.

```cpp
const char* data = "GET / HTTP/1.1\r\n\r\n";
libuv_mock_set_read_data(data, strlen(data));
uv_buf_t buf = uv_buf_init((char*)data, strlen(data));
libuv_mock_trigger_read_cb((uv_stream_t*)&conn->tcp_handle, strlen(data), &buf);
EXPECT_NE(conn->request, nullptr);
```

### Q2: How do I test timeout scenarios?

Start the timer, then invoke its callback to force the timeout path.

```cpp
uvhttp_connection_start_timeout(conn);
uv_timer_t* timer = &conn->timeout_timer;
timer->cb(timer);
EXPECT_EQ(conn->state, UVHTTP_CONN_STATE_CLOSING);
```

### Q3: How do I test for memory leaks?

[Sanitizers and Coverage](#sanitizers-and-coverage) runs the whole suite under
ASan and UBSan via `make verify-memory-safety`. To build ASan manually:

```bash
cmake -B build_asan -DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN=ON
cmake --build build_asan -j$(nproc)
cd build_asan && ctest --output-on-failure
```

### Q4: How do I test concurrency?

Drive several connections through one server and assert each reaches the
expected state.

```cpp
for (int i = 0; i < num_connections; i++) {
    uvhttp_connection_new(server, &conns[i]);
    EXPECT_EQ(conns[i]->state, UVHTTP_CONN_STATE_NEW);
}
```

### Q5: How do I test WebSocket?

Feed a handshake request through the mock, then assert the connection upgraded.

```cpp
libuv_mock_set_read_data(request, strlen(request));
uv_buf_t buf = uv_buf_init((char*)request, strlen(request));
libuv_mock_trigger_read_cb((uv_stream_t*)&conn->tcp_handle, strlen(request), &buf);
EXPECT_EQ(conn->is_websocket, 1);
EXPECT_NE(conn->ws_connection, nullptr);
```

## Improving Coverage

1. **Analyze uncovered code.** Build and open the report:

   ```bash
   make build-coverage && make coverage
   ```

   The HTML report lands at `build_coverage/coverage_html/index.html`.

2. **Identify scenarios** for uncovered lines: error returns, null/zero/max
   boundaries, state transitions, concurrent connections.

3. **Write tests** for each scenario, following [Writing a Test](#writing-a-test).

4. **Verify the gain:**

   ```bash
   make test
   lcov --list build_coverage/coverage.info | grep uvhttp_connection
   ```

## Further Reading

- [Developer Guide](DEVELOPER_GUIDE.md)
- [Testing Standards](../dev/TESTING_STANDARDS.md)
- [Testability Guide](../dev/TESTABILITY_GUIDE.md)
- [CI/CD Guide](../dev/CI_CD.md)
- [Manual test tools](https://github.com/adam-ikari/uvhttp/blob/main/manual/README.md)
