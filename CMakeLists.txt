cmake_minimum_required(VERSION 3.13)

# Read version configuration
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" VERSION_FILE)
    string(REGEX MATCH "VERSION=([0-9]+\\.[0-9]+\\.[0-9]+)" _ ${VERSION_FILE})
    set(PROJECT_VERSION ${CMAKE_MATCH_1})
else()
    message(FATAL_ERROR "VERSION file not found — cannot determine project version")
endif()

project(uvhttp VERSION ${PROJECT_VERSION} LANGUAGES C CXX)

# ========== Feature Options ==========
# These options control which features are compiled into the library
option(BUILD_WITH_WEBSOCKET "Build with WebSocket support" ON)
option(BUILD_WITH_HTTPS "Build with HTTPS support" ON)
option(BUILD_WITH_STATIC_FILES "Build with static file service support" OFF)
option(BUILD_WITH_ROUTER_CACHE "Build with router cache support" OFF)
option(BUILD_WITH_COMPRESSION "Build with HTTP response compression support" ON)

# Memory allocator type (must be set before BUILD_WITH_MIMALLOC option)
if(NOT DEFINED UVHTTP_ALLOCATOR_TYPE)
    set(UVHTTP_ALLOCATOR_TYPE 0)
endif()

# Validate UVHTTP_ALLOCATOR_TYPE value
if(NOT UVHTTP_ALLOCATOR_TYPE EQUAL 0 AND NOT UVHTTP_ALLOCATOR_TYPE EQUAL 1 AND NOT UVHTTP_ALLOCATOR_TYPE EQUAL 2)
    message(FATAL_ERROR "UVHTTP_ALLOCATOR_TYPE must be 0 (system), 1 (mimalloc), or 2 (mimalloc auto), got: ${UVHTTP_ALLOCATOR_TYPE}")
endif()

# Set default BUILD_WITH_MIMALLOC based on UVHTTP_ALLOCATOR_TYPE
if(NOT DEFINED BUILD_WITH_MIMALLOC)
    if(UVHTTP_ALLOCATOR_TYPE EQUAL 1)
        set(BUILD_WITH_MIMALLOC ON)
    else()
        # UVHTTP_ALLOCATOR_TYPE=0 (system) or 2 (custom) - don't enable mimalloc by default
        set(BUILD_WITH_MIMALLOC OFF)
    endif()
endif()

option(BUILD_WITH_MIMALLOC "Build with mimalloc allocator" ${BUILD_WITH_MIMALLOC})

# Validate configuration consistency
if(UVHTTP_ALLOCATOR_TYPE EQUAL 1 AND NOT BUILD_WITH_MIMALLOC)
    message(FATAL_ERROR "UVHTTP_ALLOCATOR_TYPE=1 (mimalloc) requires BUILD_WITH_MIMALLOC=ON. "
                       "Set BUILD_WITH_MIMALLOC=ON or use UVHTTP_ALLOCATOR_TYPE=0 (system) or 2 (custom).")
endif()

if(UVHTTP_ALLOCATOR_TYPE EQUAL 2 AND BUILD_WITH_MIMALLOC)
    message(WARNING "UVHTTP_ALLOCATOR_TYPE=2 (custom allocator) but BUILD_WITH_MIMALLOC=ON. "
                   "Custom allocator will be used instead of mimalloc.")
endif()

option(BUILD_EXAMPLES "Build example programs" OFF)
option(BUILD_BENCHMARKS "Build performance benchmark programs" ON)
option(BUILD_TESTS "Build unit tests" ON)

# ========== Build Mode Options ==========
# These options control the build mode (debug, release, coverage)
option(ENABLE_DEBUG "Enable debug build with -O0" OFF)
option(ENABLE_COVERAGE "Enable code coverage" OFF)
option(ENABLE_DEV_MODE "Enable development mode with logging" OFF)

# ========== Optimization Options ==========
# These options control performance optimizations
option(ENABLE_LTO "Enable Link Time Optimization (LTO)" OFF)
option(ENABLE_FASTER_MATH "Enable faster math optimizations" OFF)

# ========== Debugging Tools ==========
# These options enable runtime error detection tools (sanitizers)
option(ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(ENABLE_ASYNC_STOP "Enable cross-thread stop wakeup (adds uv_async_t per server)" OFF)

# Logging is a compile-time switch owned by ENABLE_DEV_MODE/ENABLE_DEBUG:
# uvhttp_logging.h compiles log macros to no-ops unless UVHTTP_FEATURE_LOGGING
# is 1. There is no runtime sink (see PHILOSOPHY §7 "No global variables").

# ========== Security Options ==========
# These options enable security hardening features
option(ENABLE_HARDENING "Enable security hardening" ON)
option(ENABLE_STACK_PROTECTION "Enable stack protection" ON)
option(ENABLE_FORTIFY_SOURCE "Enable _FORTIFY_SOURCE" ON)

# Detect 32-bit system
include(CheckTypeSize)
check_type_size("void*" SIZEOF_VOID_PTR)
if(SIZEOF_VOID_PTR EQUAL 4)
    message(STATUS "Building for 32-bit system")
    add_definitions(-DUVHTTP_32BIT)
elseif(SIZEOF_VOID_PTR EQUAL 8)
    message(STATUS "Building for 64-bit system")
    add_definitions(-DUVHTTP_64BIT)
else()
    message(FATAL_ERROR "Unsupported pointer size: ${SIZEOF_VOID_PTR}")
endif()

# Set output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dist/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dist/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dist/lib)

set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
# Strict -std=c99 hides POSIX decls (strdup, strcasecmp, gettimeofday...)
add_definitions(-D_GNU_SOURCE)

# Compiler options
if(ENABLE_DEBUG)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g -O0")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -O0")
elseif(ENABLE_ASAN OR ENABLE_UBSAN OR ENABLE_TSAN)
    # Sanitizer builds need debug symbols and frame pointers to produce
    # actionable stack traces. Strip (-s) must NOT be applied, otherwise ASan
    # findings are undebuggable (addr2line/symbolizer return ??). Keep -O1 for
    # usable but fast sanitizer instrumentation. Apply to both C and CXX since
    # the test suite is C++ linking the C library statically.
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g -O1 -fno-omit-frame-pointer")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -g -O1 -fno-omit-frame-pointer")
else()
    # CMAKE_BUILD_TYPE=Debug must actually produce a debug build (-O0, no
    # NDEBUG), otherwise `make build` compiles with -O2 and asserts vanish.
    string(TOUPPER "${CMAKE_BUILD_TYPE}" _uvhttp_build_type_upper)
    if("${_uvhttp_build_type_upper}" STREQUAL "DEBUG")
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O0 -g -ffunction-sections -fdata-sections")
        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O0 -g -ffunction-sections -fdata-sections")
    else()
        set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O2 -DNDEBUG -ffunction-sections -fdata-sections")
    endif()
    # Only strip (-s) release-style builds. A Debug build type (or any build
    # passing -fsanitize via CMAKE_C_FLAGS, as the CI memory job does) must keep
    # symbols so sanitizer stack traces are resolvable. Check the upper-cased
    # build type and scan C_FLAGS for an active sanitizer.
    string(FIND "${CMAKE_C_FLAGS} ${CMAKE_CXX_FLAGS}" "-fsanitize=" _uvhttp_has_sanitize)
    if(APPLE)
        # Apple ld has no --gc-sections; -dead_strip is the equivalent.
        set(_uvhttp_gc_sections "-Wl,-dead_strip")
        set(_uvhttp_strip "")
    else()
        set(_uvhttp_gc_sections "-Wl,--gc-sections")
        set(_uvhttp_strip "-s")
    endif()
    if(NOT "${_uvhttp_build_type_upper}" STREQUAL "DEBUG" AND _uvhttp_has_sanitize EQUAL -1)
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${_uvhttp_gc_sections} ${_uvhttp_strip}")
    else()
        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} ${_uvhttp_gc_sections}")
    endif()
endif()

# Explicitly set Release mode compiler options (override CMake default -O3)
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG" CACHE STRING "" FORCE)

if(ENABLE_COVERAGE)
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} --coverage -fprofile-arcs -ftest-coverage")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} --coverage")
endif()

# Security compiler options
# Hardening flags are gated by ENABLE_STACK_PROTECTION / ENABLE_HARDENING below
# so those switches can actually turn them off.
# Headers repeat a few forward typedefs (uvhttp_response_t etc.) for
# standalone include use. C11 made that legal; in C99 clang warns.
# The definitions are identical, so silence the warning rather than
# forcing every header to include a shared forward-declaration header.
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} \
    -Wall \
    -Wextra \
    -Wformat=2 \
    -Wformat-security \
    -fno-common \
    -Werror \
    -Werror=implicit-function-declaration \
    -Werror=format-security \
    -Werror=return-type \
    -Wno-typedef-redefinition \
")

# ========== Feature Definitions Based on Options ==========
# Static files support
if(BUILD_WITH_STATIC_FILES)
    add_definitions(-DUVHTTP_FEATURE_STATIC_FILES=1)
    message(STATUS "Static files support: ENABLED")
else()
    add_definitions(-DUVHTTP_FEATURE_STATIC_FILES=0)
    message(STATUS "Static files support: DISABLED")
endif()

# LRU cache support
# The static file implementation is its only consumer, so the feature follows
# BUILD_WITH_STATIC_FILES. A separate switch could only turn off code that the
# static handler needs.
if(BUILD_WITH_STATIC_FILES)
    add_definitions(-DUVHTTP_FEATURE_LRU_CACHE=1)
    message(STATUS "LRU cache support: ENABLED (with static files)")
else()
    add_definitions(-DUVHTTP_FEATURE_LRU_CACHE=0)
    message(STATUS "LRU cache support: DISABLED (no static files)")
endif()

# Router cache support
if(BUILD_WITH_ROUTER_CACHE)
    add_definitions(-DUVHTTP_FEATURE_ROUTER_CACHE=1)
    message(STATUS "Router cache support: ENABLED")
else()
    add_definitions(-DUVHTTP_FEATURE_ROUTER_CACHE=0)
    message(STATUS "Router cache support: DISABLED")
endif()

# Compression support
if(BUILD_WITH_COMPRESSION)
    add_definitions(-DUVHTTP_FEATURE_COMPRESSION=1)
    message(STATUS "Compression support: ENABLED")
else()
    add_definitions(-DUVHTTP_FEATURE_COMPRESSION=0)
    message(STATUS "Compression support: DISABLED (zero overhead)")
endif()

# HTTPS support (using mbedtls)
if(BUILD_WITH_HTTPS)
    add_definitions(-DUVHTTP_FEATURE_TLS=1)
    message(STATUS "HTTPS support: ENABLED")
else()
    message(STATUS "HTTPS support: DISABLED")
endif()

# WebSocket support
# Note: WebSocket automatically enables TLS support (UVHTTP_FEATURE_TLS=1)
# because WebSocket needs mbedtls for SHA1/Base64 encoding
if(BUILD_WITH_WEBSOCKET)
    add_definitions(-DUVHTTP_FEATURE_WEBSOCKET=1)
    add_definitions(-DUVHTTP_FEATURE_TLS=1)
    message(STATUS "WebSocket support: ENABLED (TLS automatically enabled)")
else()
    add_definitions(-DUVHTTP_FEATURE_WEBSOCKET=0)
    message(STATUS "WebSocket support: DISABLED")
endif()

# Compile mbedtls if either HTTPS or WebSocket is enabled
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    message(STATUS "TLS library (mbedtls): ENABLED")
else()
    add_definitions(-DUVHTTP_FEATURE_TLS=0)
    message(STATUS "TLS library (mbedtls): DISABLED")
endif()

add_definitions(-DUVHTTP_ALLOCATOR_TYPE=${UVHTTP_ALLOCATOR_TYPE})

# Version numbers: single source of truth is the VERSION file, parsed into
# PROJECT_VERSION at the top of this file. These override the `#ifndef`
# defaults in src/uvhttp_version.c — without them the library reports a
# stale version (it said 2.8.1 while the VERSION file said 2.9.1).
#
# Directory-scoped (add_definitions, not target_compile_definitions) because
# uvhttp_get_version_string() is a header inline function: every translation
# unit needs the macro, including test targets, which link ${LIBS} (the
# archive) rather than the uvhttp target and therefore do not inherit its
# PUBLIC definitions.
add_definitions(-DUVHTTP_VERSION_STRING="${PROJECT_VERSION}")
add_definitions(-DUVHTTP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR})
add_definitions(-DUVHTTP_VERSION_MINOR=${PROJECT_VERSION_MINOR})
add_definitions(-DUVHTTP_VERSION_PATCH=${PROJECT_VERSION_PATCH})

# ========== Apply Performance Optimization Options ==========
if(ENABLE_LTO)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
    message(STATUS "Link Time Optimization (LTO) enabled")
endif()

if(ENABLE_FASTER_MATH)
    add_compile_options(-ffast-math)
    message(STATUS "Fast math optimizations enabled")
endif()

# ========== Apply Debug Options ==========
# Sanitizer conflict validation
set(ENABLED_SANITIZERS 0)
if(ENABLE_ASAN)
    math(EXPR ENABLED_SANITIZERS "${ENABLED_SANITIZERS}+1")
endif()
if(ENABLE_UBSAN)
    math(EXPR ENABLED_SANITIZERS "${ENABLED_SANITIZERS}+1")
endif()
if(ENABLE_TSAN)
    math(EXPR ENABLED_SANITIZERS "${ENABLED_SANITIZERS}+1")
endif()

if(ENABLED_SANITIZERS GREATER 1)
    message(FATAL_ERROR "Cannot enable multiple sanitizers simultaneously. "
                       "Please choose only one of: ENABLE_ASAN, ENABLE_UBSAN, or ENABLE_TSAN")
endif()

# LTO conflicts with sanitizers
if(ENABLE_LTO AND (ENABLE_ASAN OR ENABLE_UBSAN OR ENABLE_TSAN))
    message(WARNING "LTO with sanitizers may cause compilation or runtime issues. "
                   "Consider disabling ENABLE_LTO when using sanitizers.")
endif()

if(ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
    message(STATUS "AddressSanitizer enabled")
endif()

if(ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined)
    add_link_options(-fsanitize=undefined)
    message(STATUS "UndefinedBehaviorSanitizer enabled")
endif()

if(ENABLE_TSAN)
    add_compile_options(-fsanitize=thread)
    add_link_options(-fsanitize=thread)
    message(STATUS "ThreadSanitizer enabled")
endif()

# ========== Apply Security Options ==========
if(ENABLE_HARDENING)
    if(NOT APPLE)
        add_link_options(-Wl,-z,relro,-z,now)
        message(STATUS "Security hardening enabled (RELRO, BIND_NOW)")
    else()
        message(STATUS "Security hardening: RELRO/BIND_NOW not available on macOS")
    endif()
endif()

if(ENABLE_STACK_PROTECTION)
    add_compile_options(-fstack-protector-all)
    message(STATUS "Stack protection enabled")
endif()

if(ENABLE_FORTIFY_SOURCE)
    add_compile_options(-D_FORTIFY_SOURCE=2)
    message(STATUS "_FORTIFY_SOURCE enabled")
endif()

# ========== Configurable Constant Options ==========
set(UVHTTP_MAX_HEADER_NAME_SIZE 256 CACHE STRING "Max HTTP header name size")
set(UVHTTP_MAX_HEADER_VALUE_SIZE 4096 CACHE STRING "Max HTTP header value size")
set(UVHTTP_MAX_HEADERS 64 CACHE STRING "Max number of HTTP headers")
set(UVHTTP_INLINE_HEADERS_CAPACITY 32 CACHE STRING "Inline headers capacity")
set(UVHTTP_MAX_URL_SIZE 2048 CACHE STRING "Max URL size")
set(UVHTTP_MAX_PATH_SIZE 1024 CACHE STRING "Max path size")
set(UVHTTP_MAX_METHOD_SIZE 16 CACHE STRING "Max method size")
set(UVHTTP_MAX_CONNECTIONS_DEFAULT 2048 CACHE STRING "Default max connections")
set(UVHTTP_MAX_CONNECTIONS_MAX 10000 CACHE STRING "Max recommended connections")
set(UVHTTP_BACKLOG 8192 CACHE STRING "TCP backlog size")
set(UVHTTP_CONNECTION_TIMEOUT_DEFAULT 60 CACHE STRING "Connection timeout (seconds)")
set(UVHTTP_INITIAL_BUFFER_SIZE 8192 CACHE STRING "Initial buffer size")
set(UVHTTP_MAX_BODY_SIZE 1048576 CACHE STRING "Max request body size")
set(UVHTTP_READ_BUFFER_SIZE 16384 CACHE STRING "Read buffer size")
set(UVHTTP_ASYNC_FILE_BUFFER_SIZE 65536 CACHE STRING "Async file buffer size")
set(UVHTTP_ASYNC_FILE_MAX_CONCURRENT 64 CACHE STRING "Max concurrent file reads")
set(UVHTTP_ASYNC_FILE_MAX_SIZE 10485760 CACHE STRING "Max file size")
set(UVHTTP_STATIC_MAX_CACHE_SIZE 1048576 CACHE STRING "Static file cache size")
set(UVHTTP_STATIC_MAX_PATH_SIZE 1024 CACHE STRING "Static file max path size")
set(UVHTTP_STATIC_MAX_CONTENT_LENGTH 32 CACHE STRING "Static file max content length")
set(UVHTTP_STATIC_MAX_FILE_SIZE 1073741824 CACHE STRING "Static file max file size")
set(UVHTTP_STATIC_SMALL_FILE_THRESHOLD 4096 CACHE STRING "Static file small file threshold")
set(UVHTTP_ZEROCOPY_MIN_BODY 4096 CACHE STRING "Minimum response body size for zero-copy writev send")
set(UVHTTP_WEBSOCKET_DEFAULT_MAX_FRAME_SIZE 16777216 CACHE STRING "WebSocket default max frame size")
set(UVHTTP_WEBSOCKET_DEFAULT_MAX_MESSAGE_SIZE 67108864 CACHE STRING "WebSocket default max message size")
set(UVHTTP_WEBSOCKET_DEFAULT_RECV_BUFFER_SIZE 65536 CACHE STRING "WebSocket default receive buffer size")
set(UVHTTP_WEBSOCKET_DEFAULT_PING_INTERVAL 30 CACHE STRING "WebSocket default ping interval")
set(UVHTTP_WEBSOCKET_DEFAULT_PING_TIMEOUT 10 CACHE STRING "WebSocket default ping timeout")
set(UVHTTP_TCP_KEEPALIVE_TIMEOUT 60 CACHE STRING "TCP keepalive timeout")
set(UVHTTP_CLIENT_IP_BUFFER_SIZE 64 CACHE STRING "Client IP buffer size")
set(UVHTTP_SENDFILE_TIMEOUT_MS 30000 CACHE STRING "Sendfile timeout (ms)")
set(UVHTTP_SENDFILE_MAX_RETRY 2 CACHE STRING "Sendfile max retry count")
set(UVHTTP_SENDFILE_CHUNK_SIZE 262144 CACHE STRING "Sendfile chunk size")
set(UVHTTP_SENDFILE_MIN_FILE_SIZE 65536 CACHE STRING "Sendfile min file size")
set(UVHTTP_FILE_SIZE_SMALL 1048576 CACHE STRING "Small file size threshold (1MB)")
set(UVHTTP_FILE_SIZE_MEDIUM 10485760 CACHE STRING "Medium file size threshold (10MB)")
set(UVHTTP_FILE_SIZE_LARGE 104857600 CACHE STRING "Large file size threshold (100MB)")
set(UVHTTP_CHUNK_SIZE_SMALL 65536 CACHE STRING "Small chunk size (64KB)")
set(UVHTTP_CHUNK_SIZE_MEDIUM 262144 CACHE STRING "Medium chunk size (256KB)")
set(UVHTTP_CHUNK_SIZE_LARGE 1048576 CACHE STRING "Large chunk size (1MB)")
set(UVHTTP_CACHE_DEFAULT_MAX_ENTRIES 1000 CACHE STRING "Cache default max entries")
set(UVHTTP_CACHE_DEFAULT_TTL 3600 CACHE STRING "Cache default TTL (seconds)")
set(UVHTTP_SOCKET_SEND_BUF_SIZE 262144 CACHE STRING "Socket send buffer size (256KB)")
set(UVHTTP_SOCKET_RECV_BUF_SIZE 262144 CACHE STRING "Socket receive buffer size (256KB)")
set(UVHTTP_PAGE_SIZE 4096 CACHE STRING "Memory page size")
set(UVHTTP_LRU_CACHE_BATCH_EVICTION_SIZE 10 CACHE STRING "LRU cache batch eviction size")
set(UVHTTP_IP_OCTET_MAX_VALUE 255 CACHE STRING "IP octet max value")

# Define options as compile macros
add_definitions(-DUVHTTP_MAX_HEADER_NAME_SIZE=${UVHTTP_MAX_HEADER_NAME_SIZE})
add_definitions(-DUVHTTP_MAX_HEADER_VALUE_SIZE=${UVHTTP_MAX_HEADER_VALUE_SIZE})
add_definitions(-DUVHTTP_MAX_HEADERS=${UVHTTP_MAX_HEADERS})
add_definitions(-DUVHTTP_INLINE_HEADERS_CAPACITY=${UVHTTP_INLINE_HEADERS_CAPACITY})
add_definitions(-DUVHTTP_MAX_URL_SIZE=${UVHTTP_MAX_URL_SIZE})
add_definitions(-DUVHTTP_MAX_PATH_SIZE=${UVHTTP_MAX_PATH_SIZE})
add_definitions(-DUVHTTP_MAX_METHOD_SIZE=${UVHTTP_MAX_METHOD_SIZE})
add_definitions(-DUVHTTP_MAX_CONNECTIONS_DEFAULT=${UVHTTP_MAX_CONNECTIONS_DEFAULT})
add_definitions(-DUVHTTP_MAX_CONNECTIONS_MAX=${UVHTTP_MAX_CONNECTIONS_MAX})
add_definitions(-DUVHTTP_BACKLOG=${UVHTTP_BACKLOG})
add_definitions(-DUVHTTP_CONNECTION_TIMEOUT_DEFAULT=${UVHTTP_CONNECTION_TIMEOUT_DEFAULT})
add_definitions(-DUVHTTP_INITIAL_BUFFER_SIZE=${UVHTTP_INITIAL_BUFFER_SIZE})
add_definitions(-DUVHTTP_MAX_BODY_SIZE=${UVHTTP_MAX_BODY_SIZE})
add_definitions(-DUVHTTP_READ_BUFFER_SIZE=${UVHTTP_READ_BUFFER_SIZE})
add_definitions(-DUVHTTP_ASYNC_FILE_BUFFER_SIZE=${UVHTTP_ASYNC_FILE_BUFFER_SIZE})
add_definitions(-DUVHTTP_ASYNC_FILE_MAX_CONCURRENT=${UVHTTP_ASYNC_FILE_MAX_CONCURRENT})
add_definitions(-DUVHTTP_ASYNC_FILE_MAX_SIZE=${UVHTTP_ASYNC_FILE_MAX_SIZE})
add_definitions(-DUVHTTP_STATIC_MAX_CACHE_SIZE=${UVHTTP_STATIC_MAX_CACHE_SIZE})
add_definitions(-DUVHTTP_STATIC_MAX_PATH_SIZE=${UVHTTP_STATIC_MAX_PATH_SIZE})
add_definitions(-DUVHTTP_STATIC_MAX_CONTENT_LENGTH=${UVHTTP_STATIC_MAX_CONTENT_LENGTH})
add_definitions(-DUVHTTP_STATIC_MAX_FILE_SIZE=${UVHTTP_STATIC_MAX_FILE_SIZE})
add_definitions(-DUVHTTP_STATIC_SMALL_FILE_THRESHOLD=${UVHTTP_STATIC_SMALL_FILE_THRESHOLD})
add_definitions(-DUVHTTP_ZEROCOPY_MIN_BODY=${UVHTTP_ZEROCOPY_MIN_BODY})
add_definitions(-DUVHTTP_WEBSOCKET_DEFAULT_MAX_FRAME_SIZE=${UVHTTP_WEBSOCKET_DEFAULT_MAX_FRAME_SIZE})
add_definitions(-DUVHTTP_WEBSOCKET_DEFAULT_MAX_MESSAGE_SIZE=${UVHTTP_WEBSOCKET_DEFAULT_MAX_MESSAGE_SIZE})
add_definitions(-DUVHTTP_WEBSOCKET_DEFAULT_RECV_BUFFER_SIZE=${UVHTTP_WEBSOCKET_DEFAULT_RECV_BUFFER_SIZE})
add_definitions(-DUVHTTP_WEBSOCKET_DEFAULT_PING_INTERVAL=${UVHTTP_WEBSOCKET_DEFAULT_PING_INTERVAL})
add_definitions(-DUVHTTP_WEBSOCKET_DEFAULT_PING_TIMEOUT=${UVHTTP_WEBSOCKET_DEFAULT_PING_TIMEOUT})
add_definitions(-DUVHTTP_TCP_KEEPALIVE_TIMEOUT=${UVHTTP_TCP_KEEPALIVE_TIMEOUT})
add_definitions(-DUVHTTP_CLIENT_IP_BUFFER_SIZE=${UVHTTP_CLIENT_IP_BUFFER_SIZE})
add_definitions(-DUVHTTP_SENDFILE_TIMEOUT_MS=${UVHTTP_SENDFILE_TIMEOUT_MS})
add_definitions(-DUVHTTP_SENDFILE_MAX_RETRY=${UVHTTP_SENDFILE_MAX_RETRY})
add_definitions(-DUVHTTP_SENDFILE_CHUNK_SIZE=${UVHTTP_SENDFILE_CHUNK_SIZE})
add_definitions(-DUVHTTP_SENDFILE_MIN_FILE_SIZE=${UVHTTP_SENDFILE_MIN_FILE_SIZE})
add_definitions(-DUVHTTP_FILE_SIZE_SMALL=${UVHTTP_FILE_SIZE_SMALL})
add_definitions(-DUVHTTP_FILE_SIZE_MEDIUM=${UVHTTP_FILE_SIZE_MEDIUM})
add_definitions(-DUVHTTP_FILE_SIZE_LARGE=${UVHTTP_FILE_SIZE_LARGE})
add_definitions(-DUVHTTP_CHUNK_SIZE_SMALL=${UVHTTP_CHUNK_SIZE_SMALL})
add_definitions(-DUVHTTP_CHUNK_SIZE_MEDIUM=${UVHTTP_CHUNK_SIZE_MEDIUM})
add_definitions(-DUVHTTP_CHUNK_SIZE_LARGE=${UVHTTP_CHUNK_SIZE_LARGE})
add_definitions(-DUVHTTP_CACHE_DEFAULT_MAX_ENTRIES=${UVHTTP_CACHE_DEFAULT_MAX_ENTRIES})
add_definitions(-DUVHTTP_CACHE_DEFAULT_TTL=${UVHTTP_CACHE_DEFAULT_TTL})
add_definitions(-DUVHTTP_SOCKET_SEND_BUF_SIZE=${UVHTTP_SOCKET_SEND_BUF_SIZE})
add_definitions(-DUVHTTP_SOCKET_RECV_BUF_SIZE=${UVHTTP_SOCKET_RECV_BUF_SIZE})
add_definitions(-DUVHTTP_PAGE_SIZE=${UVHTTP_PAGE_SIZE})
add_definitions(-DUVHTTP_LRU_CACHE_BATCH_EVICTION_SIZE=${UVHTTP_LRU_CACHE_BATCH_EVICTION_SIZE})
add_definitions(-DUVHTTP_IP_OCTET_MAX_VALUE=${UVHTTP_IP_OCTET_MAX_VALUE})

# ========== Development Mode - Enable Logging ==========
if(ENABLE_DEV_MODE)
    add_definitions(-DUVHTTP_DEV_MODE)
    add_definitions(-DUVHTTP_FEATURE_LOGGING=1)
    message(STATUS "Development mode: ENABLED (logging enabled)")
else()
    # Production builds compile log sites to no-ops: zero runtime cost.
    if(ENABLE_DEBUG)
        add_definitions(-DUVHTTP_FEATURE_LOGGING=1)
        message(STATUS "Development mode: DISABLED (logging enabled for DEBUG build)")
    else()
        add_definitions(-DUVHTTP_FEATURE_LOGGING=0)
        message(STATUS "Development mode: DISABLED (no logging, zero overhead)")
    endif()
endif()

# ============================================================================
# Feature/ABI macro values (1/0) for consumer propagation
# ============================================================================
# add_definitions() above is directory-scoped: it configures this build but
# never reaches exported targets or add_subdirectory consumers. The public
# headers lay out structs (uvhttp_server_t, uvhttp_request_t, ...) and gate
# API declarations on these macros, so every consumer MUST compile with the
# exact same values or structs/declarations disagree with the compiled
# library (ABI mismatch / unresolved symbols). The *_VALUE variables below
# mirror the add_definitions() values one-to-one and feed
# target_compile_definitions(uvhttp PUBLIC ...) plus the generated
# uvhttp-config.cmake / uvhttp.pc templates.
if(BUILD_WITH_STATIC_FILES)
    set(UVHTTP_FEATURE_STATIC_FILES_VALUE 1)
else()
    set(UVHTTP_FEATURE_STATIC_FILES_VALUE 0)
endif()

set(UVHTTP_FEATURE_LRU_CACHE_VALUE ${UVHTTP_FEATURE_STATIC_FILES_VALUE})

if(BUILD_WITH_ROUTER_CACHE)
    set(UVHTTP_FEATURE_ROUTER_CACHE_VALUE 1)
else()
    set(UVHTTP_FEATURE_ROUTER_CACHE_VALUE 0)
endif()

if(BUILD_WITH_COMPRESSION)
    set(UVHTTP_FEATURE_COMPRESSION_VALUE 1)
else()
    set(UVHTTP_FEATURE_COMPRESSION_VALUE 0)
endif()

# TLS mirrors the rules above: WebSocket needs mbedtls, so UVHTTP_FEATURE_TLS
# is on when either BUILD_WITH_HTTPS or BUILD_WITH_WEBSOCKET is on.
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    set(UVHTTP_FEATURE_TLS_VALUE 1)
else()
    set(UVHTTP_FEATURE_TLS_VALUE 0)
endif()

if(BUILD_WITH_WEBSOCKET)
    set(UVHTTP_FEATURE_WEBSOCKET_VALUE 1)
else()
    set(UVHTTP_FEATURE_WEBSOCKET_VALUE 0)
endif()

# Logging value mirrors the ENABLE_DEV_MODE / ENABLE_DEBUG logic above.
if(ENABLE_DEV_MODE OR ENABLE_DEBUG)
    set(UVHTTP_FEATURE_LOGGING_VALUE 1)
else()
    set(UVHTTP_FEATURE_LOGGING_VALUE 0)
endif()
if(ENABLE_ASYNC_STOP)
    set(UVHTTP_FEATURE_ASYNC_STOP_VALUE 1)
else()
    set(UVHTTP_FEATURE_ASYNC_STOP_VALUE 0)
endif()
add_definitions(-DUVHTTP_FEATURE_ASYNC_STOP=${UVHTTP_FEATURE_ASYNC_STOP_VALUE})

# ============================================================================
# Include dependency build configuration
# ============================================================================
include(cmake/Dependencies.cmake)

# Add dependency include directories
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/include)
include_directories(${DEPS_INCLUDE_DIRS})

# Source files
set(SOURCES
    src/uvhttp_utils.c
    src/uvhttp_request.c
    src/uvhttp_response.c
    src/uvhttp_cookie.c
    src/uvhttp_conditional.c
    src/uvhttp_multipart.c
    src/uvhttp_router.c
    src/uvhttp_router_cache.c
    src/uvhttp_connection.c
    src/uvhttp_server.c
    src/uvhttp_config.c
    src/uvhttp_context.c
    src/uvhttp_error.c
    src/uvhttp_error_helpers.c
    src/uvhttp_lru_cache.c
    src/uvhttp_gzip_cache.c
    src/uvhttp_static.c
    src/uvhttp_protocol_upgrade.c
    src/uvhttp_version.c
)

# Weak defaults for the custom allocator hooks: only in custom mode, and an
# embedder's strong definitions override them at link time.
if(UVHTTP_ALLOCATOR_TYPE EQUAL 2)
    list(APPEND SOURCES src/uvhttp_allocator_default.c)
endif()

# Conditionally compile TLS source files
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    list(APPEND SOURCES src/uvhttp_tls.c)
endif()

# Conditionally compile WebSocket source files
if(BUILD_WITH_WEBSOCKET)
    list(APPEND SOURCES src/uvhttp_websocket.c)
endif()

# Header files
set(HEADERS
    include/uvhttp.h
    include/uvhttp_common.h
    include/uvhttp_config.h
    include/uvhttp_constants.h
    include/uvhttp_connection.h
    include/uvhttp_context.h
    include/uvhttp_error.h
    include/uvhttp_error_handler.h
    include/uvhttp_error_helpers.h
    include/uvhttp_features.h
    include/uvhttp_hash.h
    include/uvhttp_lru_cache.h
    include/uvhttp_gzip_cache.h
    include/uvhttp_middleware.h
    include/uvhttp_protocol_upgrade.h
    include/uvhttp_request.h
    include/uvhttp_response.h
    include/uvhttp_router.h
    include/uvhttp_server.h
    include/uvhttp_static.h
    include/uvhttp_tls.h
    include/uvhttp_utils.h
    include/uvhttp_validation.h
    include/uvhttp_allocator.h
)

if(BUILD_WITH_WEBSOCKET)
    list(APPEND HEADERS include/uvhttp_websocket.h)
endif()

# ============================================================================
# Setup dependency libraries
# ============================================================================
set(LIBS
    ${LIBUV_LIB}
    ${XXHASH_LIB}
    llhttp
    ${CJSON_LIB}
    pthread
    m
    dl
)

if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    list(APPEND LIBS ${MBEDTLS_LIBS})
endif()

if(BUILD_WITH_MIMALLOC)
    list(APPEND LIBS ${MIMALLOC_LIB})
endif()

if(BUILD_WITH_COMPRESSION)
    list(APPEND LIBS miniz)
endif()

# ============================================================================
# Create the static library
# ============================================================================
add_library(uvhttp STATIC ${SOURCES})

# Set static-library properties to keep it small
set_target_properties(uvhttp PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/dist/lib
    POSITION_INDEPENDENT_CODE ON
)

# Propagate feature/ABI macros to every consumer of the uvhttp target
# (add_subdirectory and find_package(uvhttp) alike). Values come from the
# *_VALUE block above and match the directory-scoped add_definitions() used
# for this build, so headers and struct layouts stay in sync on both sides.
target_compile_definitions(uvhttp PUBLIC
    UVHTTP_FEATURE_WEBSOCKET=${UVHTTP_FEATURE_WEBSOCKET_VALUE}
    UVHTTP_FEATURE_TLS=${UVHTTP_FEATURE_TLS_VALUE}
    UVHTTP_FEATURE_STATIC_FILES=${UVHTTP_FEATURE_STATIC_FILES_VALUE}
    UVHTTP_FEATURE_LRU_CACHE=${UVHTTP_FEATURE_LRU_CACHE_VALUE}
    UVHTTP_FEATURE_ROUTER_CACHE=${UVHTTP_FEATURE_ROUTER_CACHE_VALUE}
    UVHTTP_FEATURE_COMPRESSION=${UVHTTP_FEATURE_COMPRESSION_VALUE}
    UVHTTP_FEATURE_LOGGING=${UVHTTP_FEATURE_LOGGING_VALUE}
    UVHTTP_FEATURE_ASYNC_STOP=${UVHTTP_FEATURE_ASYNC_STOP_VALUE}
    UVHTTP_ALLOCATOR_TYPE=${UVHTTP_ALLOCATOR_TYPE}
    UVHTTP_MAX_HEADER_NAME_SIZE=${UVHTTP_MAX_HEADER_NAME_SIZE}
    UVHTTP_MAX_HEADER_VALUE_SIZE=${UVHTTP_MAX_HEADER_VALUE_SIZE}
    UVHTTP_MAX_HEADERS=${UVHTTP_MAX_HEADERS}
    UVHTTP_INLINE_HEADERS_CAPACITY=${UVHTTP_INLINE_HEADERS_CAPACITY}
    UVHTTP_MAX_URL_SIZE=${UVHTTP_MAX_URL_SIZE}
    UVHTTP_MAX_PATH_SIZE=${UVHTTP_MAX_PATH_SIZE}
)

# Use modern CMake target_link_libraries specification
# Use IMPORTED targets approach for linking
# PUBLIC: Only used internally in uvhttp library, not passed to targets that depend on uvhttp
target_link_libraries(uvhttp
    PUBLIC
        libuv
        xxhash
        llhttp
)

# TLS library support (mbedtls)
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    target_link_libraries(uvhttp PUBLIC mbedtls)
    target_compile_definitions(uvhttp PRIVATE UVHTTP_ENABLE_TLS)
endif()

# mimalloc (PUBLIC - needed by tests)
if(BUILD_WITH_MIMALLOC)
    target_link_libraries(uvhttp PUBLIC mimalloc)
    target_compile_definitions(uvhttp PRIVATE UVHTTP_ENABLE_MIMALLOC)
endif()

# zlib (for compression support)
if(BUILD_WITH_COMPRESSION)
    target_link_libraries(uvhttp PUBLIC zlib)
endif()

# Linux platform-specific libraries (PRIVATE)
target_link_libraries(uvhttp PRIVATE pthread m dl)

# Set include directories (PUBLIC, passed to targets that depend on uvhttp)
target_include_directories(uvhttp
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/deps>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/deps/uthash/src>
)

if(BUILD_TESTS)

# ============================================================================
# Add libuv mock library for testing
# ============================================================================
add_library(libuv_mock STATIC
    test/mock/libuv_mock.c
)
target_include_directories(libuv_mock PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/test/mock
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv/include
)

# ============================================================================
# Add gtest tests (C++ test files only)
# ============================================================================
file(GLOB_RECURSE GTEST_TEST_FILES test/unit/test_*.cpp)
list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*disabled.*")
list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_loop_helper.cpp")
list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_time_mock.cpp")
list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_.*_mock_coverage.cpp")
# Exclude mock test files (handled in a separate loop)
list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_.*_mock\\.cpp")
list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_.*_libuv_fail\\.cpp")

# Add test helper files
set(TEST_HELPER_FILES test/unit/test_time_mock.cpp test/unit/test_loop_helper.cpp)
set(UVHTTP_ENABLED_TEST_TARGETS "")

foreach(test_file ${GTEST_TEST_FILES})
    get_filename_component(test_name ${test_file} NAME_WE)

    # sendfile wire tests have no cases when static files are off; registering
    # the empty binary would silently inflate the CTest pass count.
    if(${test_name} MATCHES ".*static_sendfile.*")
        if(NOT BUILD_WITH_STATIC_FILES)
            continue()
        endif()
    endif()

    # WebSocket-related tests require WebSocket support
    if(${test_name} STREQUAL "test_connection_api_coverage" OR ${test_name} STREQUAL "test_connection_enhanced_coverage" OR ${test_name} STREQUAL "test_connection_full_api_coverage" OR ${test_name} STREQUAL "test_connection_missing_coverage" OR ${test_name} STREQUAL "test_server_missing_coverage")
        if(NOT BUILD_WITH_WEBSOCKET)
            message(WARNING "Test ${test_name} requires WebSocket support, skipping...")
            continue()
        endif()
    endif()
# Server WebSocket API tests require WebSocket support
    if(${test_name} STREQUAL "test_server_simple_api_coverage")
        if(NOT BUILD_WITH_WEBSOCKET)
            message(WARNING "Test ${test_name} requires WebSocket support, skipping...")
            continue()
        endif()
    endif()

    # Protocol-upgrade tests assume the WebSocket upgrade registered by
    # uvhttp_server_new, which only happens when WebSocket support is compiled in.
    if(${test_name} STREQUAL "test_protocol_upgrade_boost_coverage")
        if(NOT BUILD_WITH_WEBSOCKET)
            message(WARNING "Test ${test_name} requires WebSocket support, skipping...")
            continue()
        endif()
    endif()

    # Compression-related tests require compression support. gzip_cache tests
    # are whole-file #if UVHTTP_FEATURE_COMPRESSION and their names do not
    # contain "compression"; with the feature off they are empty shells that
    # gtest exits 0 on.
    if(${test_name} MATCHES ".*compression.*" OR ${test_name} MATCHES ".*gzip_cache.*")
        if(NOT BUILD_WITH_COMPRESSION)
            message(WARNING "Test ${test_name} requires compression support, skipping...")
            continue()
        endif()
    endif()

    # TLS-related tests require HTTPS support
    # Server TLS API tests require HTTPS support
    if(${test_name} STREQUAL "test_server_api_coverage" OR ${test_name} STREQUAL "test_server_error_coverage")
        if(NOT BUILD_WITH_HTTPS)
            message(WARNING "Test ${test_name} requires HTTPS support, skipping...")
            continue()
        endif()
    endif()

    if(${test_name} MATCHES ".*tls.*")
        if(NOT BUILD_WITH_HTTPS)
            message(WARNING "Test ${test_name} requires HTTPS support, skipping...")
            continue()
        endif()
    endif()

    # sendfile wire tests have no cases when static files are off; registering
    # the empty binary would silently inflate the CTest pass count.
    if(${test_name} MATCHES ".*static_sendfile.*")
        if(NOT BUILD_WITH_STATIC_FILES)
            continue()
        endif()
    endif()

    # WebSocket-related tests require WebSocket support. upgrade_token and
    # ws_subprotocol are whole-file #if UVHTTP_FEATURE_WEBSOCKET but their
    # names do not contain "websocket"; with the feature off they are empty
    # shells that gtest exits 0 on.
    if(${test_name} MATCHES ".*websocket.*" OR ${test_name} MATCHES ".*upgrade_token.*" OR ${test_name} MATCHES ".*ws_subprotocol.*")
        if(NOT BUILD_WITH_WEBSOCKET)
            message(WARNING "Test ${test_name} requires WebSocket support, skipping...")
            continue()
        endif()
    endif()

    # test_router_child_limit is whole-file #if !UVHTTP_FEATURE_ROUTER_CACHE:
    # with the cache on it compiles to an empty binary that gtest exits 0 on.
    if(${test_name} STREQUAL "test_router_child_limit")
        if(BUILD_WITH_ROUTER_CACHE)
            continue()
        endif()
    endif()

    # Several static-module test files are wrapped whole in
    # #if UVHTTP_FEATURE_STATIC_FILES, and the LRU cache ships only with static
    # files (see the UVHTTP_FEATURE_LRU_CACHE block above). With the feature off
    # they compile to a binary with no cases that gtest still exits 0 on, so
    # CTest counts them as passed. Register them only when the code they test
    # can exist.
    if(NOT BUILD_WITH_STATIC_FILES)
        if(${test_name} MATCHES ".*static.*" OR ${test_name} MATCHES ".*lru_cache.*")
            continue()
        endif()
    endif()

    list(APPEND UVHTTP_ENABLED_TEST_TARGETS ${test_name})

    # All test files are C++ files
    add_executable(${test_name} ${test_file} ${SOURCES})
    set_target_properties(${test_name} PROPERTIES LINKER_LANGUAGE CXX)
    
    add_dependencies(${test_name} libuv xxhash gtest)
    # Link googletest first, then LIBS (gmock_main depends on gtest)
    target_link_libraries(${test_name} PRIVATE ${GTEST_LIBS} ${LIBS} llhttp)
    
    # Common dependencies and compile options
    if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
        add_dependencies(${test_name} mbedtls)
    endif()
    
    if(BUILD_WITH_MIMALLOC)
        add_dependencies(${test_name} mimalloc)
    endif()
    
    # Remove -Werror for test files, allow unused variable warnings
    target_compile_options(${test_name} PRIVATE -Wno-error=unused-variable -Wno-error=unused-but-set-variable -Wno-error=unused-function)
    # Enable statistics for tests
    target_compile_definitions(${test_name} PRIVATE UVHTTP_FEATURE_STATISTICS=1)
    
    # Common include directories
    target_include_directories(${test_name} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/googletest/include
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/googlemock/include
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv/include
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/include
    )
    
    # Add mimalloc include directory if using mimalloc
    if(BUILD_WITH_MIMALLOC)
        target_include_directories(${test_name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc/include
        )
    endif()
endforeach()

# test_custom_allocator force-selects the custom branch for its own translation
# unit, but its fault-injection case only controls the library when the whole
# tree was built with UVHTTP_ALLOCATOR_TYPE=2. Pass the configured value so the
# test can guard itself instead of failing in every other allocator build.
if(TARGET test_custom_allocator)
    target_compile_definitions(test_custom_allocator PRIVATE
        UVHTTP_TREE_ALLOCATOR_TYPE=${UVHTTP_ALLOCATOR_TYPE})
endif()

# ============================================================================
# Compile mock tests with libuv mock library
# ============================================================================
# The mock tests link with GNU ld's --wrap, which Apple ld does not support.
# They still run in the Linux CI; skip them on macOS so the cross-platform
# compile job can build the library itself.
if(NOT APPLE)
file(GLOB MOCK_TEST_FILES test/unit/test_*_mock*.cpp test/unit/test_*_libuv_fail*.cpp)
list(FILTER MOCK_TEST_FILES EXCLUDE REGEX ".*disabled.*")
# Exclude helper files (test_time_mock.cpp and test_loop_helper.cpp)
list(FILTER MOCK_TEST_FILES EXCLUDE REGEX ".*test_time_mock\\.cpp")
list(FILTER MOCK_TEST_FILES EXCLUDE REGEX ".*test_loop_helper\\.cpp")

foreach(test_file ${MOCK_TEST_FILES})
    get_filename_component(test_name ${test_file} NAME_WE)
    
    add_executable(${test_name} ${test_file} ${SOURCES})
    set_target_properties(${test_name} PROPERTIES LINKER_LANGUAGE CXX)
    
    # Link the mock library
    target_link_libraries(${test_name} PRIVATE
        ${GTEST_LIBS}
        ${LIBS}
        libuv_mock
    )
    
    # Add linker wrap options
    target_link_options(${test_name} PRIVATE
        -Wl,--wrap=uv_loop_init
        -Wl,--wrap=uv_loop_close
        -Wl,--wrap=uv_run
        -Wl,--wrap=uv_tcp_init
        -Wl,--wrap=uv_tcp_bind
        -Wl,--wrap=uv_listen
        -Wl,--wrap=uv_tcp_accept
        -Wl,--wrap=uv_read_start
        -Wl,--wrap=uv_read_stop
        -Wl,--wrap=uv_write
        -Wl,--wrap=uv_close
        -Wl,--wrap=uv_is_active
        -Wl,--wrap=uv_is_closing
        -Wl,--wrap=uv_idle_init
        -Wl,--wrap=uv_timer_init
        -Wl,--wrap=uv_timer_start
        -Wl,--wrap=uv_timer_stop
        -Wl,--wrap=uv_tcp_nodelay
        -Wl,--wrap=uv_tcp_keepalive
        -Wl,--wrap=uv_tcp_simultaneous_accepts
        -Wl,--wrap=uv_accept
        -Wl,--wrap=uv_fileno
        -Wl,--wrap=uv_ip4_addr
        -Wl,--wrap=uv_ip6_addr
        -Wl,--wrap=uv_strerror
        -Wl,--wrap=uv_hrtime
        -Wl,--wrap=uv_buf_init
        -Wl,--wrap=uv_try_write
        -Wl,--wrap=uv_tcp_getpeername
        -Wl,--wrap=uv_idle_stop
        -Wl,--wrap=uv_tcp_getsockname
        -Wl,--wrap=uv_async_init
        -Wl,--wrap=uv_async_send
    )
    
    add_dependencies(${test_name} libuv xxhash gtest libuv_mock llhttp)
    if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
        add_dependencies(${test_name} mbedtls)
    endif()
    
    if(BUILD_WITH_MIMALLOC)
        add_dependencies(${test_name} mimalloc)
    endif()
    
    target_compile_options(${test_name} PRIVATE -Wno-error=unused-variable -Wno-error=unused-but-set-variable -Wno-error=unused-function)
    target_compile_definitions(${test_name} PRIVATE UVHTTP_FEATURE_STATISTICS=1)
    
    target_include_directories(${test_name} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/googletest/include
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/googlemock/include
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv/include
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/include
        ${CMAKE_CURRENT_SOURCE_DIR}/test/mock
    )
    
    # Add mimalloc include directory if using mimalloc
    if(BUILD_WITH_MIMALLOC)
        target_include_directories(${test_name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc/include
        )
    endif()

    # Mock tests are tests too: without this they are compiled but never run,
    # so a broken mock (or a real error-path regression) goes unnoticed.
    add_test(NAME ${test_name}
             COMMAND ${CMAKE_BINARY_DIR}/dist/bin/${test_name})
endforeach()
endif() # NOT APPLE (mock tests need GNU ld --wrap)

# Add gtest sample test (compiled with C++)
add_executable(uvhttp_unit_tests test/unit/simple_test.cpp ${SOURCES})
set_target_properties(uvhttp_unit_tests PROPERTIES LINKER_LANGUAGE CXX)
add_dependencies(uvhttp_unit_tests libuv xxhash gtest llhttp)
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    add_dependencies(uvhttp_unit_tests mbedtls)
endif()
if(BUILD_WITH_MIMALLOC)
    add_dependencies(uvhttp_unit_tests mimalloc)
endif()
target_compile_options(uvhttp_unit_tests PRIVATE -Wno-error=unused-variable -Wno-error=unused-but-set-variable -Wno-error=unused-function)
# Link googletest first, then LIBS (gmock_main depends on gtest)
target_link_libraries(uvhttp_unit_tests ${GTEST_LIBS} ${LIBS})
target_include_directories(uvhttp_unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/googletest/include ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/googlemock/include ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/include)

# Add mimalloc include directory if using mimalloc
if(BUILD_WITH_MIMALLOC)
    target_include_directories(uvhttp_unit_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc/include
    )
endif()

# ============================================================================
# CTest Configuration
# ============================================================================
enable_testing()

# Add unit tests to CTest
# Register only the tests whose targets were actually created above; feature-
# cropped builds skip some targets, and registering a missing executable makes
# ctest report "Not Run" (a failure) for tests that cannot exist in that config.
foreach(test_name ${UVHTTP_ENABLED_TEST_TARGETS})
    add_test(NAME ${test_name}
             COMMAND ${CMAKE_BINARY_DIR}/dist/bin/${test_name})
endforeach()

# Add gtest sample test to CTest
add_test(NAME uvhttp_unit_tests COMMAND ${CMAKE_BINARY_DIR}/dist/bin/uvhttp_unit_tests)

# ============================================================================
# CMocka + GTest Integration Tests
# ============================================================================
# Note: CMocka has been removed because linker wrap mechanism is incompatible with existing code
# For mock functionality, consider other testing strategies

# Add stress tests
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/test/test_stress.c)
    add_executable(test_stress test/test_stress.c ${SOURCES})
    add_dependencies(test_stress libuv mbedtls xxhash llhttp)
    if(BUILD_WITH_MIMALLOC)
        add_dependencies(test_stress mimalloc)
    endif()
    target_compile_options(test_stress PRIVATE -Wno-error=unused-variable -Wno-error=unused-but-set-variable -Wno-error=unused-function)
    target_include_directories(test_stress PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(test_stress ${LIBS})
endif()

endif()


# ============================================================================
# Build example programs
# ============================================================================
if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

# ============================================================================
# Print configuration summary
# ============================================================================
message(STATUS "")
message(STATUS "========================================")
message(STATUS "UVHTTP Configuration Summary")
message(STATUS "========================================")
message(STATUS "Version: ${PROJECT_VERSION}")
message(STATUS "Build Type: ${CMAKE_BUILD_TYPE}")
message(STATUS "C Standard: ${CMAKE_C_STANDARD}")
message(STATUS "WebSocket Support: ${BUILD_WITH_WEBSOCKET}")
message(STATUS "mimalloc Support: ${BUILD_WITH_MIMALLOC}")
message(STATUS "HTTPS Support: ${BUILD_WITH_HTTPS}")
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    message(STATUS "TLS Library (mbedtls): ENABLED")
else()
    message(STATUS "TLS Library (mbedtls): DISABLED")
endif()
message(STATUS "Middleware Support: ${UVHTTP_FEATURE_MIDDLEWARE}")
message(STATUS "Debug Mode: ${ENABLE_DEBUG}")
message(STATUS "Coverage: ${ENABLE_COVERAGE}")
message(STATUS "Examples: ${BUILD_EXAMPLES}")
message(STATUS "========================================")
message(STATUS "")

if(BUILD_TESTS)

# ============================================================================
# Manual test tools
#
# Files in manual/ are long-lived servers meant to be started by hand and
# driven with curl/wrk — they are NOT automated tests. They run
# uv_run(loop, UV_RUN_DEFAULT) and never return, so they are compiled here
# for convenience but deliberately NOT registered with add_test (which would
# hit the ctest --timeout and fail). Do not use assert() in them: builds are
# Release, NDEBUG makes assert a no-op.
# ============================================================================
file(GLOB INTEGRATION_TEST_FILES manual/*.c)
foreach(test_file ${INTEGRATION_TEST_FILES})
    get_filename_component(test_name ${test_file} NAME_WE)

    # TLS-related tests require HTTPS support
    # Server TLS API tests require HTTPS support
    if(${test_name} STREQUAL "test_server_api_coverage" OR ${test_name} STREQUAL "test_server_error_coverage")
        if(NOT BUILD_WITH_HTTPS)
            message(WARNING "Test ${test_name} requires HTTPS support, skipping...")
            continue()
        endif()
    endif()

    # Server WebSocket API tests require WebSocket support
    if(${test_name} STREQUAL "test_server_simple_api_coverage")
        if(NOT BUILD_WITH_WEBSOCKET)
            message(WARNING "Test ${test_name} requires WebSocket support, skipping...")
            continue()
        endif()
    endif()

    if(${test_name} MATCHES ".*tls.*")
        if(NOT BUILD_WITH_HTTPS)
            message(WARNING "Test ${test_name} requires HTTPS support, skipping...")
            continue()
        endif()
    endif()

    # HTTPS-related tests require HTTPS support
    if(${test_name} MATCHES ".*https.*")
        if(NOT BUILD_WITH_HTTPS)
            message(WARNING "Test ${test_name} requires HTTPS support, skipping...")
            continue()
        endif()
    endif()

    # sendfile wire tests have no cases when static files are off; registering
    # the empty binary would silently inflate the CTest pass count.
    if(${test_name} MATCHES ".*static_sendfile.*")
        if(NOT BUILD_WITH_STATIC_FILES)
            continue()
        endif()
    endif()

    # WebSocket-related tests require WebSocket support
    if(${test_name} MATCHES ".*websocket.*")
        if(NOT BUILD_WITH_WEBSOCKET)
            message(WARNING "Test ${test_name} requires WebSocket support, skipping...")
            continue()
        endif()
    endif()

    add_executable(${test_name} ${test_file} ${SOURCES})
    add_dependencies(${test_name} libuv xxhash llhttp)
    if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
        add_dependencies(${test_name} mbedtls)
    endif()
    if(BUILD_WITH_MIMALLOC)
        add_dependencies(${test_name} mimalloc)
    endif()

    target_compile_options(${test_name} PRIVATE -Wno-error=unused-variable -Wno-error=unused-but-set-variable -Wno-error=unused-function)
    target_include_directories(${test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(${test_name} ${LIBS})
    
    # Add mimalloc include directory if using mimalloc
    if(BUILD_WITH_MIMALLOC)
        target_include_directories(${test_name} PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc/include
        )
    endif()
endforeach()

endif()


# ============================================================================
# Performance benchmarks
# ============================================================================
if(EXISTS ${CMAKE_SOURCE_DIR}/benchmark/benchmark.cmake AND BUILD_BENCHMARKS)
    include(${CMAKE_SOURCE_DIR}/benchmark/benchmark.cmake)
endif()

# ============================================================================
# Test and coverage targets
# ============================================================================
# Coverage targets run the test executables, so they require BUILD_TESTS=ON.
if(ENABLE_COVERAGE AND NOT BUILD_TESTS)
    message(WARNING "ENABLE_COVERAGE=ON requires BUILD_TESTS=ON; coverage targets disabled")
endif()
if(BUILD_TESTS AND ENABLE_COVERAGE)
    # Collect all test executables
    file(GLOB_RECURSE GTEST_TEST_FILES test/unit/test_*.cpp)
    list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*disabled.*")
    list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_loop_helper.cpp")
    list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_time_mock.cpp")
    list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_.*_mock_coverage.cpp")
    list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_.*_mock\\.cpp")
    list(FILTER GTEST_TEST_FILES EXCLUDE REGEX ".*test_.*_libuv_fail\\.cpp")

    set(ALL_TEST_EXECUTABLES)
    foreach(test_file ${GTEST_TEST_FILES})
        get_filename_component(test_name ${test_file} NAME_WE)
        list(APPEND ALL_TEST_EXECUTABLES ${test_name})
    endforeach()
    
    # Create script to run all tests
    file(WRITE ${CMAKE_BINARY_DIR}/run_all_tests.sh "#!/bin/bash\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "export LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/dist/lib:$LD_LIBRARY_PATH\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"Running all unit tests...\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"\"\n")
    
    # Initialize counters
    list(LENGTH ALL_TEST_EXECUTABLES TOTAL_TESTS_COUNT)
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "TEST_COUNT=0\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "TEST_PASSED=0\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "TEST_FAILED=0\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "TOTAL_TESTS=${TOTAL_TESTS_COUNT}\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"\"\n")
    
    foreach(test_name ${ALL_TEST_EXECUTABLES})
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "TEST_COUNT=$((TEST_COUNT + 1))\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"[$TEST_COUNT/$TOTAL_TESTS] Running ${test_name}...\"\n")
        
        # Set different timeout based on test type
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "case \"${test_name}\" in\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    *stress*|*performance*)\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "        TIMEOUT=60\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "        ;;\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    *)\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "        TIMEOUT=30\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "        ;;\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "esac\n")
        
        # Run test and record result
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "if ${CMAKE_BINARY_DIR}/dist/bin/${test_name}; then\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    TEST_PASSED=$((TEST_PASSED + 1))\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    echo \"PASSED\"\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "else\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    TEST_FAILED=$((TEST_FAILED + 1))\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    echo \"FAILED\"\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "fi\n")
        file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"\"\n")
    endforeach()
    
    # Add test result summary
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"=========================================\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"Test Summary\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"=========================================\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"Total tests: \$TEST_COUNT\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"Passed: \$TEST_PASSED\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"Failed: \$TEST_FAILED\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "echo \"=========================================\"\n")
    
    # Return error code if any test failed
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "if [ \$TEST_FAILED -gt 0 ]; then\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    echo \"Some tests failed\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    exit 1\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "else\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    echo \"All tests passed\"\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "    exit 0\n")
    file(APPEND ${CMAKE_BINARY_DIR}/run_all_tests.sh "fi\n")
    
    # Add test target
    add_custom_target(run_tests
        COMMAND chmod +x ${CMAKE_BINARY_DIR}/run_all_tests.sh
        COMMAND ${CMAKE_BINARY_DIR}/run_all_tests.sh
        DEPENDS ${ALL_TEST_EXECUTABLES}
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        COMMENT "Running all unit tests"
    )

    # Add coverage target
    add_custom_target(coverage
        COMMAND ${CMAKE_COMMAND} -E rm -rf coverage.info coverage_html
        COMMAND lcov --capture --directory . --output-file coverage.info
        COMMAND lcov --remove coverage.info '/usr/*' '*/deps/*' '*/test/*' '*/build/*' --output-file coverage.info
        COMMAND lcov --list coverage.info
        COMMAND genhtml coverage.info --output-directory coverage_html
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        COMMENT "Generating coverage report"
    )

    # Add target to run tests and generate coverage
    add_custom_target(test_and_coverage
        COMMAND chmod +x ${CMAKE_BINARY_DIR}/run_all_tests.sh
        COMMAND ${CMAKE_BINARY_DIR}/run_all_tests.sh
        COMMAND ${CMAKE_COMMAND} -E rm -rf coverage.info coverage_html
        COMMAND lcov --capture --directory . --output-file coverage.info
        COMMAND lcov --remove coverage.info '/usr/*' '*/deps/*' '*/test/*' '*/build/*' --output-file coverage.info
        COMMAND lcov --list coverage.info
        COMMAND genhtml coverage.info --output-directory coverage_html
        DEPENDS ${ALL_TEST_EXECUTABLES}
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR}
        COMMENT "Running tests and generating coverage report"
    )
endif()


# ============================================================================
# Template support variables (uvhttp-config.cmake / uvhttp.pc)
# ============================================================================
# pkg-config Cflags: mirror the feature/ABI macros so pkg-config consumers
# compile against the same ABI as the compiled library.
set(UVHTTP_PC_CFLAGS
    "-DUVHTTP_FEATURE_WEBSOCKET=${UVHTTP_FEATURE_WEBSOCKET_VALUE}"
    "-DUVHTTP_FEATURE_TLS=${UVHTTP_FEATURE_TLS_VALUE}"
    "-DUVHTTP_FEATURE_STATIC_FILES=${UVHTTP_FEATURE_STATIC_FILES_VALUE}"
    "-DUVHTTP_FEATURE_LRU_CACHE=${UVHTTP_FEATURE_LRU_CACHE_VALUE}"
    "-DUVHTTP_FEATURE_ROUTER_CACHE=${UVHTTP_FEATURE_ROUTER_CACHE_VALUE}"
    "-DUVHTTP_FEATURE_COMPRESSION=${UVHTTP_FEATURE_COMPRESSION_VALUE}"
    "-DUVHTTP_FEATURE_LOGGING=${UVHTTP_FEATURE_LOGGING_VALUE}"
    "-DUVHTTP_ALLOCATOR_TYPE=${UVHTTP_ALLOCATOR_TYPE}"
    "-DUVHTTP_MAX_HEADER_NAME_SIZE=${UVHTTP_MAX_HEADER_NAME_SIZE}"
    "-DUVHTTP_MAX_HEADER_VALUE_SIZE=${UVHTTP_MAX_HEADER_VALUE_SIZE}"
    "-DUVHTTP_MAX_HEADERS=${UVHTTP_MAX_HEADERS}"
    "-DUVHTTP_INLINE_HEADERS_CAPACITY=${UVHTTP_INLINE_HEADERS_CAPACITY}"
    "-DUVHTTP_MAX_URL_SIZE=${UVHTTP_MAX_URL_SIZE}"
    "-DUVHTTP_MAX_PATH_SIZE=${UVHTTP_MAX_PATH_SIZE}"
)
string(REPLACE ";" " " UVHTTP_PC_CFLAGS "${UVHTTP_PC_CFLAGS}")

# pkg-config Libs.private: uvhttp is a static archive, so consumers must
# link its transitive static dependencies as well.
set(UVHTTP_PC_LIBS_PRIVATE "-L\${libdir} -luv -lxxhash -lllhttp")
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    string(APPEND UVHTTP_PC_LIBS_PRIVATE " -lmbedtls -lmbedx509 -lmbedcrypto")
endif()
if(BUILD_WITH_MIMALLOC)
    string(APPEND UVHTTP_PC_LIBS_PRIVATE " -lmimalloc")
endif()
if(BUILD_WITH_COMPRESSION)
    string(APPEND UVHTTP_PC_LIBS_PRIVATE " -lminiz")
endif()
string(APPEND UVHTTP_PC_LIBS_PRIVATE " -lpthread -lm -ldl")

# Installed name of the mimalloc static archive (differs for Debug builds).
if(BUILD_WITH_MIMALLOC)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(UVHTTP_MIMALLOC_LIB_NAME "libmimalloc-debug.a")
    else()
        set(UVHTTP_MIMALLOC_LIB_NAME "libmimalloc.a")
    endif()
endif()

# ============================================================================
# CMake Package Export Configuration
# ============================================================================
# This section enables users to find and use uvhttp via find_package()
# ============================================================================
include(CMakePackageConfigHelpers)
include(GNUInstallDirs)

# Set version for package
set(UVHTTP_VERSION "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}")

# Configure package version file
configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/uvhttp-config.in.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/uvhttp-config.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/uvhttp
)

# Configure version file
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/uvhttp-config-version.cmake"
    VERSION ${UVHTTP_VERSION}
    COMPATIBILITY SameMajorVersion
)

# Installation rules
install(TARGETS uvhttp
    EXPORT uvhttp-targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

# Install headers
install(DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h"
)

# ============================================================================
# Install vendored dependency headers (A1)
# ============================================================================
# The public headers include third-party headers that live under deps/ and
# are NOT covered by the include/ rule above. Without them, installed
# consumers fail to compile: uvhttp_request.h/uvhttp_connection.h include
# "llhttp.h", uvhttp_server.h includes "uthash.h", uvhttp_hash.h includes
# "xxhash.h" and uvhttp_tls.h includes <mbedtls/*>.
install(FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/include/llhttp.h
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/uthash/src/uthash.h
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/uthash/src/utarray.h
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/uthash/src/utlist.h
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/uthash/src/utringbuffer.h
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/uthash/src/utstack.h
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/uthash/src/utstring.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# xxHash: xxhash.h pulls xxh3.h/xxh_x86dispatch.h in its implementation
# section, so install the whole header set.
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/xxhash/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h"
)

# mbedTLS: uvhttp_tls.h includes <mbedtls/*> and those headers include
# <psa/*>, so install the whole include tree.
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/mbedtls/include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h"
)

# libuv: the public headers include <uv.h>; ship the vendored headers so the
# installed package is self-contained.
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv/include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h"
)

# ============================================================================
# Install vendored dependency static libraries (B1)
# ============================================================================
# The exported uvhttp::uvhttp target links these by name; uvhttp-config.cmake
# defines matching IMPORTED targets that point into the install tree.
install(FILES
    ${LIBUV_LIB}
    ${LLHTTP_LIB}
    DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
if(XXHASH_LIB)
    install(FILES ${XXHASH_LIB} DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    install(FILES ${MBEDTLS_LIBS} DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
if(BUILD_WITH_MIMALLOC)
    install(FILES ${MIMALLOC_LIB} DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()

# Export and install the uvhttp target
install(EXPORT uvhttp-targets
    NAMESPACE uvhttp::
    FILE uvhttp-targets.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/uvhttp
)

# Install CMake configuration files
install(
    FILES
        "${CMAKE_CURRENT_BINARY_DIR}/uvhttp-config.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/uvhttp-config-version.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/uvhttp
)

# Install pkg-config file. The .pc must stay valid when the install tree is
# relocated (`cmake --install --prefix`, DESTDIR staging, multiarch libdir), so
# prefix is expressed relative to the file itself instead of baking in
# CMAKE_INSTALL_PREFIX: pcfiledir is <prefix>/<libdir>/pkgconfig.
string(REPLACE "/" ";" _pc_dir_parts "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
set(PC_PREFIX_REL "")
foreach(_part IN LISTS _pc_dir_parts)
    string(APPEND PC_PREFIX_REL "../")
endforeach()
string(REGEX REPLACE "/$" "" PC_PREFIX_REL "${PC_PREFIX_REL}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/uvhttp.pc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/uvhttp.pc"
    @ONLY
)
install(
    FILES "${CMAKE_CURRENT_BINARY_DIR}/uvhttp.pc"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
)
