# Test Coverage Spec

## Overview

This spec defines the test coverage targets, test categories, and quality
criteria for the UVHTTP test suite.

## Test Suite

The suite uses Google Test (C++) for unit tests, plus standalone C programs
under `manual/` and libFuzzer harnesses. CTest registers 140 targets in the
default build (150 with all features, 103 in the minimal cut). `test/unit`
holds 155 test files, `manual/` 14 long-running programs, and `test/fuzz/`
5 harnesses.

## Coverage Targets

CI enforces a floor of **79% lines / 93% functions / 71% branches** (baseline
at v3.1.2: 80.4 / 94.8 / 72.5; a recent full-feature run measured 82% lines).
The long-term target is 80% overall. Per-module numbers live in the nightly
coverage artifact instead of a hand-copied table here, which goes stale within
one release.

## Test Categories

### Unit Tests (155 files)
Unit tests call one module in isolation under Google Test, with the libuv mock
standing in for the event loop. They cover normal paths, error paths, and
boundary conditions.

### Manual Tests (14 programs)
Standalone C servers under `manual/` start a real server on real libuv and
exercise it end to end: HTTP methods, TLS, WebSocket, the request filter, and
static files. CTest does not register them; run them by hand.

### Fuzz Tests (5 harnesses)
`fuzz_router`, `fuzz_request`, `fuzz_websocket`, `fuzz_static_path` and
`fuzz_multipart` run under ASan in `ci-fuzz.yml`. Each target gets 60 seconds;
input caps are 256 bytes for the parsers and 4096 for request/multipart.

## Test Quality Criteria

1. Every public API function has at least one test.
2. Every public function has its NULL parameter paths tested.
3. Tests cover error conditions as well as success paths.
4. Tests cover boundary conditions at the minimum and maximum values.
5. Tests share no mutable state and run independently.
6. Tests leak no memory; ASan verifies this.
7. Tests make no timing-dependent assertions, so results stay deterministic.

## Test Naming

Test files follow `test_<module>_<functionality>.cpp`. Test cases use
`TEST(<Module>Test, <TestCaseName>)` or `TEST_F(<Module>Test, <TestCaseName>)`,
and the case name describes the scenario: `CreateServer`,
`ListenWithNullHost`, `AddRouteWithNullPath`.

## Running Tests

```bash
# All tests
make test

# Specific test (via ctest)
cd build && ctest -R "test_router"

# Memory safety
make verify-memory-safety

# Coverage
make coverage
```

## Continuous Verification

PR CI (ci-pr.yml) compiles the default configuration, runs cppcheck, checks
test validity and docs, and builds the feature matrix. It does not run the
test suite or ASan. The full ASan suite runs in the pre-release gate, and the
nightly workflow (ci-nightly.yml) runs UBSan, coverage, and stress. Fuzzing
runs in ci-fuzz.yml. Coverage is generated nightly and published to the
coverage report.
