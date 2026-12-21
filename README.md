# UVHTTP

<div align="center">

![uvhttp](https://img.shields.io/badge/uvhttp-4.0.0-blue.svg)
![License](https://img.shields.io/badge/license-MIT-green.svg)
![Build](https://img.shields.io/badge/build-passing-brightgreen.svg)
![Platform](https://img.shields.io/badge/platform-linux%20%7C%2032--bit-orange.svg)
![Tests](https://img.shields.io/badge/tests-140%2F140%20passing-success.svg)
[![ASan](https://img.shields.io/badge/ASan-clean-success.svg)](https://github.com/adam-ikari/uvhttp/actions/workflows/ci-nightly.yml)
[![UBSan](https://img.shields.io/badge/UBSan-clean-success.svg)](https://github.com/adam-ikari/uvhttp/actions/workflows/ci-nightly.yml)
![Performance](https://img.shields.io/badge/performance-~83K%20RPS%20(CI)-brightgreen.svg)

**Memory-Safety-Verified C HTTP/1.1 & WebSocket Server Library**

Lightweight & Embeddable • 32-bit Support • Zero-Copy • ASan/UBSan-Verified Production Grade

</div>

## 🎯 Overview

UVHTTP is a production-grade, event-driven HTTP server library built on libuv for modern C applications. It delivers exceptional performance with minimal resource consumption, making it ideal for both high-performance servers and embedded systems.

### Key Metrics (v3.2.0, GitHub CI baseline)

Performance baselines are measured on **GitHub Actions `ubuntu-latest` runners** for hardware consistency. Previous local baselines (v2.6.x, ~20K RPS) were measured on developer hardware with 40%+ variance from CPU thermal throttling. The CI runner eliminates this variance (CV 0.4–2.4%), providing an authoritative, reproducible baseline.

| Metric | Value | Context |
|--------|-------|---------|
| **Peak Throughput** | ~83K RPS | HTTP/1.1, 10 conn, GitHub CI runner |
| **High Concurrency** | ~55K RPS | 1000 concurrent connections |
| **Static Files** | 8.8K RPS | ~100KB body, `benchmark_unified`, zero-copy writev |
| **API Routing** | 81K RPS | JSON endpoint |
| **Average Latency** | ~117µs | P50, 10 connections |
| **Error Rate** | 0% | Zero socket errors under load (10 conn) |
| **Test Suite** | 140/140 pass | Default build; 150/150 with all features; ASan + UBSan clean |

## 🌍 Platform Support

| Platform | Status | Architecture |
|----------|--------|--------------|
| **Linux** | ✅ Fully Supported | x86_64, x86 (32-bit) |
| **macOS** | ✅ Built on GitHub runners (non-blocking) | x86_64, ARM64 |
| **Windows** | 📋 Planned | x86_64 |
| **FreeBSD** | 📋 Planned | x86_64 |
| **WebAssembly** | 📋 Planned | wasm32, wasm64 |

### 32-bit Embedded Systems
UVHTTP provides full support for 32-bit architectures with optimizations for resource-constrained environments, making it suitable for embedded devices and IoT applications.

## ✨ Core Features

### Performance
- ⚡ **Exceptional Performance**: 83K RPS on GitHub CI runners (Platinum tier), with 0.4–2.4% variance across 10 rounds
- 💾 **Zero-Copy Transmission**: Native sendfile integration for large files (>1MB)
- 🧠 **Intelligent Caching**: LRU cache with automatic preheating mechanisms
- 🚀 **Keep-Alive Optimization**: ~1000x performance improvement through connection reuse

### Architecture
- 🔧 **Modular Design**: Compile-time feature selection for WebSocket, static files, TLS
- ⚙️ **Zero Overhead**: All abstractions are compile-time macros with zero runtime cost
- 📐 **Event-Driven**: Non-blocking I/O based on libuv event loop
- 🎯 **Direct API Calls**: No abstraction layer between application and libuv

### Security
- 🔒 **Security-First**: Comprehensive buffer overflow protection and input validation
- 🛡️ **TLS 1.2/1.3 Support**: Encryption through mbedtls integration
- ✅ **Memory Safety**: Verified clean under AddressSanitizer (no leaks, no use-after-free, no overflows) and UndefinedBehaviorSanitizer across the full 101-test suite
- 🚨 **Resource Limits**: Configurable limits for connections, headers, and body size

### Developer Experience
- 📘 **Professional API**: Consistent naming conventions and intuitive design
- 📝 **Comprehensive Documentation**: Extensive guides, API reference, and examples
- 🔍 **Detailed Error Handling**: Unified error system with diagnostics and recovery guidance
- 🧪 **Zero Compilation Warnings**: Strict code quality standards

### Advanced Features
- 🔄 **Connection Management**: Connection pool, timeout detection, heartbeat monitoring
- 📊 **Request Filter**: Pre-dispatch seam - rate limiting and admission control are yours to write
- 🌐 **WebSocket**: Full-duplex communication with Ping/Pong support
- ⚙️ **Highly Configurable**: 27 compile-time options for different deployment scenarios
- 🎛️ **Memory Optimization**: Optional mimalloc for faster allocations

## 🚀 Quick Start

### Build System

UVHTTP uses **CMake** as the build system and **Make** as the command entry point. The `Makefile` wraps CMake with familiar targets — no extra tools needed.

#### Option 1: Make (Recommended)

```bash
# Clone repository
git clone --recurse-submodules https://github.com/adam-ikari/uvhttp.git
cd uvhttp

# Build (Debug)
make build

# Run tests
make test

# Verify memory safety (ASan + UBSan)
make verify-memory-safety

# Clean build artifacts
make clean
```

**Advantages:**
- ✅ Universal — pre-installed on virtually all Linux/macOS systems
- ✅ Familiar to embedded C developers
- ✅ Zero additional dependencies
- ✅ Wraps CMake directly — transparent, debuggable
- ✅ Cross-platform (Linux, macOS, WSL)

#### Option 2: Direct CMake

For CI scripts or custom workflows:

```bash
# Clone repository
git clone --recurse-submodules https://github.com/adam-ikari/uvhttp.git
cd uvhttp

# Configure
mkdir build && cd build
cmake ..

# Build
cmake --build . -j$(nproc)

# Run tests
ctest --output-on-failure

# Install (optional)
sudo cmake --install .
```

### Build Examples

```bash
# After building UVHTTP, compile examples easily
cd examples
make -f Makefile.examples

# Run an example
export LD_LIBRARY_PATH=../build/dist/lib:$LD_LIBRARY_PATH
./bin/simple_server
```

### Prerequisites

- **Just Command Runner**: Optional, for developers who prefer `just` (`cargo install just` or see [just.systems](https://just.systems))
- **C Compiler**: GCC 4.8+ or Clang 3.4+ with C99 support
- **CMake**: Version 3.10 or higher
- **Build Tools**: make, git
- **Optional**: mimalloc for improved memory performance
- **Node.js** (for llhttp): Required for building llhttp from source

### Building llhttp

Before building UVHTTP, you need to build the llhttp library:

```bash
# Option 1: Using npm (recommended)
cd deps/llhttp
npm install
npm run build

# Option 2: Using make (if npm not available)
cd deps/llhttp
make build/libllhttp.a

# Return to project root
cd ../..
```

**Note**: The llhttp library is cached after the first build, so you only need to build it once.

### Advanced Build Options

```bash
# Enable mimalloc allocator
cmake -DBUILD_WITH_MIMALLOC=ON ..

# Build with debugging symbols
cmake -DCMAKE_BUILD_TYPE=Debug ..

# Enable code coverage
cmake -DENABLE_COVERAGE=ON ..

# Disable WebSocket support
cmake -DBUILD_WITH_WEBSOCKET=OFF ..

# 32-bit build for embedded systems
cmake -DCMAKE_C_FLAGS="-m32" ..
```

### Basic Usage

```c
#include <uvhttp.h>
#include <uv.h>
#include <string.h>

// Request handler
int hello_handler(uvhttp_request_t* req, uvhttp_response_t* res) {
    (void)req;
    /* One atomic call: validates status/type/body, then sends. */
    return uvhttp_respond(res, 200, "text/plain", "Hello from UVHTTP v4.0.0!", 24);
}

int main() {
    // Create event loop
    uv_loop_t* loop = uv_default_loop();

    // One atomic call: create server + router + route, then start listening.
    // On any failure *server stays NULL, so there is no rollback code and no
    // ambiguity about who owns the router.
    uvhttp_route_t routes[] = {{"/hello", UVHTTP_ANY, hello_handler}};
    uvhttp_server_t* server = NULL;
    uvhttp_error_t result = uvhttp_server_listen_routes(
        loop, routes, 1, "0.0.0.0", 8080, &server);
    if (result != UVHTTP_OK) {
        fprintf(stderr, "Failed to start server: %s\n", uvhttp_error_string(result));
        return 1;
    }

    printf("Server listening on http://0.0.0.0:8080\n");
    uv_run(loop, UV_RUN_DEFAULT);

    return 0;
}
```

**Compile and Run** (from the repository root):
```bash
gcc -o server server.c \
    -I./include -Ideps/libuv/include -Ideps/uthash/src \
    -Ideps/llhttp/include -Ideps/mbedtls/include \
    -L./build/dist/lib -Ldeps/libuv/build -Ldeps/mbedtls/build/library \
    -Ldeps/llhttp/build -Ldeps/xxhash \
    -luvhttp -luv -lmbedtls -lmbedx509 -lmbedcrypto \
    -lxxhash -lllhttp -lminiz -lpthread -lm -ldl
./server
```

### Getting Help

- **Make Targets**: `make help` (shows all available targets)
- **CMake Options**: `make cmake-options` (shows all CMake build options)
- **Design Philosophy**: See [docs/PHILOSOPHY.md](docs/PHILOSOPHY.md)
- **Embedding Checklist**: See [docs/embedding-checklist.md](docs/embedding-checklist.md)
- **Quick Start Guide**: See [docs/guide/getting-started.md](docs/guide/getting-started.md)
- **Examples Makefile**: `make -f examples/Makefile.examples help`
- **Documentation**: See [docs/guide/getting-started.md](docs/guide/getting-started.md)

## 🏗️ Architecture

UVHTTP follows a modular, event-driven architecture designed for performance and flexibility:

```
┌─────────────────────────────────────────────────────────┐
│                   Application Layer                      │
│  ┌───────────────────────────────────────────────────┐  │
│  │  Business Logic & Request Handlers                │  │
│  │  - Authentication                                 │  │
│  │  - Data Processing                                │  │
│  │  - Response Generation                            │  │
│  └───────────────────────────────────────────────────┘  │
└─────────────────────┬───────────────────────────────────┘
                      │
┌─────────────────────▼───────────────────────────────────┐
│                 UVHTTP Framework Layer                  │
│  ┌──────────┐  ┌──────────┐  ┌──────────┐            │  │
│  │ Router   │  │Middleware│  │WebSocket │            │  │
│  │ O(1)     │  │ Pipeline  │  │ Support  │            │  │
│  └──────────┘  └──────────┘  └──────────┘            │  │
│  ┌──────────┐  ┌──────────┐  ┌──────────┐            │  │
│  │ Static   │  │  Filter  │  │  TLS     │            │  │
│  │ Files    │  │  Seam    │  │ Support  │            │  │
│  └──────────┘  └──────────┘  └──────────┘            │  │
└─────────────────────┬───────────────────────────────────┘
                      │
┌─────────────────────▼───────────────────────────────────┐
│                   libuv Event Loop                      │
│  ┌──────────┐  ┌──────────┐  ┌──────────┐            │  │
│  │  I/O     │  │  Timer   │  │  Signal  │            │  │
│  │ Events   │  │ Events   │  │ Events   │            │  │
│  └──────────┘  └──────────┘  └──────────┘            │  │
└─────────────────────────────────────────────────────────┘
```

### Key Design Principles

1. **Zero Global Variables**: All state managed through libuv data pointers
2. **Zero Overhead Abstractions**: Compile-time macros, no runtime cost
3. **Modular Design**: Feature selection at compile time
4. **Direct libuv Integration**: No intermediate abstraction layers
5. **Resource Safety**: Comprehensive error handling and memory management

## 📚 Documentation

### User Guides
- **[Getting Started](docs/guide/getting-started.md)** - 5-minute quick start guide
- **[API Reference](docs/api/introduction.md)** - Complete API documentation
- **[Build Guide](docs/guide/CMAKE_CONFIGURATION.md)** - Build system configuration
- **[Performance Benchmarks](docs/guide/performance.md)** - Performance analysis and metrics

### Developer Resources
- **[Architecture Design](docs/dev/ARCHITECTURE.md)** - System architecture and design decisions
- **[Developer Guide](docs/guide/DEVELOPER_GUIDE.md)** - Development best practices
- **[Testing Standards](docs/dev/TESTING_STANDARDS.md)** - Testing guidelines and coverage
- **[Migration Guide (LRU Cache)](docs/guide/MIGRATION_GUIDE_LRU_CACHE.md)** - Upgrading to the LRU cache

### Advanced Topics
- **[WebSocket Guide](docs/guide/websocket.md)** - Real-time communication
- **[Static File Server](docs/guide/STATIC_FILE_SERVER.md)** - File serving optimization
- **[Request Filter API](docs/guide/REQUEST_FILTER_API.md)** - Pre-dispatch admission policy (rate limiting, allow/deny lists)

## 🏗️ Project Structure

```
uvhttp/
├── include/              # Public API headers (29 files)
│   ├── uvhttp.h         # Main header file
│   ├── uvhttp_*.h       # Module headers
│   └── uvhttp_features.h # Feature configuration
├── src/                 # Implementation (22 .c files)
│   ├── uvhttp_*.c       # Core modules
│   └── uvhttp_websocket.c # WebSocket implementation
├── docs/                # Documentation
│   ├── api/             # API documentation
│   ├── guide/           # User guides
│   └── dev/             # Developer documentation
├── examples/            # Example programs (organized by topic)
│   ├── 01_basics/       # Basic examples
│   ├── 02_routing/      # Routing examples
│   └── 05_websocket/    # WebSocket examples
├── test/                # Test suite
│   ├── unit/            # Unit tests (155 test files)
│   └── fuzz/            # libFuzzer harnesses (5)
├── benchmark/           # Performance benchmarks
├── deps/                # Third-party dependencies (submodules)
│   ├── libuv/           # Asynchronous I/O
│   ├── llhttp/          # HTTP parser
│   ├── mbedtls/         # TLS/SSL
│   └── mimalloc/        # Memory allocator
└── CMakeLists.txt       # Build configuration
```

## 🧪 Testing & Quality Assurance

### Test Coverage
- **Test Suite**: 140 CTest targets in the default build (150 with all features), all passing
- **Memory Safety**: Full suite verified clean under AddressSanitizer (no leaks, no use-after-free, no buffer overflows) and UndefinedBehaviorSanitizer (no undefined behavior)
- **CI/CD**: Automated testing on multiple platforms; nightly ASan + UBSan jobs
- **Code Quality**: Zero compilation warnings, strict linting (`-Werror`)

### Running Tests

```bash
# Run all tests
make test

# Run tests with coverage report
make coverage

# Run specific test
cd build
./uvhttp_unit_tests --gtest_filter=TestSuite.TestName

# Memory-safety verification (AddressSanitizer, with leak detection)
cmake -B build_asan -DCMAKE_BUILD_TYPE=Debug -DENABLE_ASAN=ON
cmake --build build_asan -j$(nproc)
cd build_asan && ctest --output-on-failure

# Undefined-behavior verification (UBSan)
cmake -B build_ubsan -DCMAKE_BUILD_TYPE=Debug -DENABLE_UBSAN=ON
cmake --build build_ubsan -j$(nproc)
cd build_ubsan && ctest --output-on-failure
```

### Performance Testing

```bash
# Start the performance test server (built-in endpoints: /simple /json /large ...)
./build/dist/bin/test_performance_e2e 8080
#   ...or the unified benchmark server:
./build/dist/bin/benchmark_unified 8080

# Run wrk benchmark
wrk -t4 -c100 -d30s http://localhost:8080/simple

# Run Apache Bench
ab -n 10000 -c 100 http://localhost:8080/
```

## 🤝 Contributing

We welcome contributions! Please follow these guidelines:

1. Read [CONTRIBUTING.md](CONTRIBUTING.md) for contribution guidelines
2. Follow the code style: C99 standard, 4-space indentation, K&R braces
3. Ensure all tests pass: `make test`
4. Zero compilation warnings: `-Werror` enabled
5. Add tests for new features
6. Update documentation for API changes

### Pull Request Process

1. Fork the repository
2. Create a feature branch: `git checkout -b feature/amazing-feature`
3. Commit changes: `git commit -m 'feat: Add amazing feature'`
4. Push to branch: `git push origin feature/amazing-feature`
5. Open a Pull Request

## 📄 License

This project is licensed under the MIT License - see the [LICENSE](LICENSE) file for details.

### License Summary

- ✅ Free for commercial and personal use
- ✅ No attribution required (but appreciated)
- ✅ Can modify and distribute
- ✅ No warranty provided

## 🙏 Acknowledgments

UVHTTP is built upon excellent open-source projects:

- **[libuv](https://github.com/libuv/libuv)** - Asynchronous I/O library
- **[llhttp](https://github.com/nodejs/llhttp)** - HTTP parser
- **[mbedtls](https://github.com/Mbed-TLS/mbedtls)** - TLS/SSL library
- **[mimalloc](https://github.com/microsoft/mimalloc)** - Memory allocator
- **[xxHash](https://github.com/Cyan4973/xxHash)** - Fast hashing algorithm
- **[Google Test](https://github.com/google/googletest)** - Testing framework

## 📞 Support & Community

### Getting Help
- **GitHub Issues**: [https://github.com/adam-ikari/uvhttp/issues](https://github.com/adam-ikari/uvhttp/issues)
- **Discussions**: [https://github.com/adam-ikari/uvhttp/discussions](https://github.com/adam-ikari/uvhttp/discussions)
- **Documentation**: [https://adam-ikari.github.io/uvhttp](https://adam-ikari.github.io/uvhttp)

### Community
- Star us on [GitHub](https://github.com/adam-ikari/uvhttp)
- Fork us and contribute
- Share your projects using UVHTTP
- Report bugs and suggest features

## 🗺️ Roadmap

### v2.7.0 (Released 2026-08-21)
- [x] TLS session cache (2048 entries, 24h timeout)
- [x] CI performance benchmark workflow
- [x] Code quality fixes (L3-L5)
- [x] Brain knowledge base documentation
- [x] Platinum tier baseline (83K RPS on CI)


### v2.7.1 (Released 2026-08-26)
- [x] CI fuzz fixes (C11 alignment, PR #364)
- [x] Embedding CMake dependency visibility (PR #365)
- [x] Performance regression gate (10% RPS threshold, PR #366)

### v2.7.2 (Released 2026-09-07)
- [x] 34 code-review defect fixes (P0-P3): query-string routing, MAX_PARAMS boundary, WS send short-write, If-Modified-Since timezone/date formats, accept underflow
- [x] Large-response zero-copy writev — /large RPS 5.1K → 8.8K
- [x] TLS EINTR retry, If-None-Match weak/multi-value ETag, directory listing TOCTOU fix
- [x] X-Forwarded-For not trusted by default (`trust_proxy_headers` opt-in), listen param validation, idempotent `server_stop`

### v2.8.1 (Released 2026-09-29)
- [x] Zero-copy writev now gated by `UVHTTP_ZEROCOPY_MIN_BODY` (default 4096) — small responses return to the copy path (`/` +23.4%, `/json` +27.6%, `/large` gain preserved) (PR #387)
- [x] Benchmark regression gate rewritten as same-runner paired comparison (head 18081 vs base 18082, 10 alternating rounds, median ratio + majority rule); absolute RPS baselines demoted to report-only (PR #388)

### v2.8.0 (Released 2026-09-23)
- [x] Large-response zero-copy writev — /large RPS 5.1K → 8.8K, per-request 200KB memcpy eliminated (PR #378)
- [x] Second-round code-review fixes — 17 defects: LRU OOM use-after-free, config double-free, error-code mapping, gzip budget bypass, JSON escaping (PR #380)
- [x] Public API / build-system fixes — install no longer ships third-party artifacts, feature macros propagate PUBLIC, `find_package`/pkg-config work end-to-end (PR #381)
- [x] Benchmark coverage for SSE / streaming / WebSocket (PR #379)
- [x] `BUILD_TESTS` option, real PR gates, examples compiled in CI (PR #376/#377/#385)

### v3.0.0 (Released 2026-10-18)
- [x] API atomization: removed 14 dead config fields, builder layer, built-in rate limiter; `take_*` ownership naming
- [x] Added `uvhttp_server_listen_routes` and `uvhttp_server_set_request_filter`
- [x] Atomic `set_body` replacement and cache setter validation

### v3.0.1 (Released 2026-11-23)
- [x] Security/correctness patch: response header heap overflow, directory-listing XSS, pipeline UAF, static TOCTOU, 304 conditional responses

### v3.1.0 (Released 2026-11-26)
- [x] API atomization finished: `uvhttp_respond` / `_with_headers` / `response_prepare` replace public setters
- [x] Single config channel (`take_config` / `get_config`), stats, draining, error observer, opt-in async stop
- [x] RFC correctness: HEAD bodyless, `Connection: close`, 413 oversized body, sendfile keep-alive ordering, WS coalesced frame
- [x] mbedTLS 3.6.8; 32-bit blocking CI gate; production embedder example + Web dashboard

### v4.0.0 (Released 2026-12-21)
- [x] MAJOR: `uvhttp_server_new_with_loop` removed - the caller owns the event loop
- [x] Protocol hardening: Host validation, CONNECT 501, asterisk-form, %00/mixed-encoding traversal, WS control frames/close codes/UTF-8
- [x] TLS 1.3 toggle keeps 1.2, CRL enforcement, RFC 6125 hostname verification; static negotiation and preconditions; IPv6 listening

### v3.2.0 (Released 2026-12-15)
- [x] HTTP primitives: 100-continue, cookies, conditional helpers, streaming bodies, multipart, static byte ranges
- [x] Deployment: Unix-domain socket listening, TLS SNI, SO_REUSEPORT, WebSocket subprotocols
- [x] Faster response header building (-26% instructions/request); coverage floor gate; custom-alloc CI config

### v3.1.2 (Released 2026-11-27)
- [x] Example reachability: all 52 examples auto-discovered by Makefile.examples, README rewritten around real commands
- [x] umbrella header exposes logging macros; stale API strings and LD_LIBRARY_PATH hint cleaned

### v3.1.1 (Released 2026-11-26)
- [x] TLS WANT_WRITE deadlock fix; custom-upgrade first-frame preservation (ownership callback now carries buffered bytes)
- [x] Response body length CI gate; all examples use byte lengths

## 📊 Version History

| Version | Date | Highlights |
|---------|------|------------|
| **v4.0.0** | 2026-12-21 | MAJOR: caller-owned event loop / protocol hardening / IPv6 listening |
| **v3.2.0** | 2026-12-15 | HTTP primitives (Range/100-continue/Cookie/multipart/streaming body) / Unix socket / SNI / response-header speedup -26% |
| **v3.1.2** | 2026-11-27 | Example reachability (52 make targets) / logging API exposed via the umbrella header / stale API string cleanup |
| **v3.1.1** | 2026-11-26 | TLS WANT_WRITE deadlock fix, custom-upgrade first-frame preservation, response body length gate |
| **v3.1.0** | 2026-11-26 | API atomization wrap-up / production seam / RFC correctness / mbedTLS 3.6.8 / 32-bit CI |
| **v3.0.1** | 2026-11-23 | Security and correctness patch: header overflow / directory-listing XSS / pipelining UAF / TOCTOU / 304 |
| **v3.0.0** | 2026-10-18 | Breaking API atomization: removed 14 dead fields / builder / rate limiter, added listen_routes and request filter |
| **v2.8.1** | 2026-09-29 | Zero-copy threshold `UVHTTP_ZEROCOPY_MIN_BODY` restores small-response throughput (PR #387), benchmark gate rewritten as same-runner paired comparison (PR #388) |
| **v2.8.0** | 2026-09-23 | Large-response zero-copy writev (/large 5.1K→8.8K RPS, PR #378), second-round review fixes (17 defects, PR #380), public API / build-system fixes (PR #381), SSE/streaming/WebSocket benchmarks (PR #379) |
| **v2.7.2** | 2026-09-07 | 34 code-review defect fixes: query-string routing, MAX_PARAMS boundary, WS short-write frame truncation, If-Modified-Since timezone/3 date formats, accept underflow; /large zero-copy writev (5.1K→8.8K RPS) |
| **v2.7.1** | 2026-08-26 | CI fuzz fixes (C11 alignment, PR #364), embedding CMake dependency visibility (PR #365), performance regression gate (10% RPS threshold, PR #366) |
| **v2.7.0** | 2026-08-21 | TLS session cache re-enabled, CI benchmark workflow (ci-benchmark.yml), code quality fixes (L3-L5), brain documentation, Platinum tier baseline (83K RPS on CI) |
| **v2.6.2** | 2026-08-17 | Connection-limit memory safety fix (uv_close on accept failure), WebSocket RFC 6455/memory-safety fixes (PR #336), uv_strerror_r consistency |
| **v2.6.0** | 2026-07-31 | Health check endpoint, SSE example, mock testing infrastructure, Makefile build entry |
| **v2.5.1** | 2026-07-27 | Coverage 86% lines / 99% functions, 135/135 tests |
| **v2.5.0** | 2026-03-15 | 32-bit embedded support, compression features |
| **v2.4.4** | 2026-01-28 | Performance optimizations, code cleanup |
| **v2.3.0** | 2026-02-10 | Performance fix for connection cleanup |
| **v2.2.0** | 2026-01-27 | Major refactor, zero-overhead abstractions |

See [CHANGELOG.md](docs/guide/CHANGELOG.md) for detailed release notes.

---

<div align="center">

**Built with ❤️ for high-performance applications**

[⬆ Back to Top](#uvhttp)

</div>