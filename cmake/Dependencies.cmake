# ============================================================================
# Dependency configuration
# ============================================================================

# ============================================================================
# Dependency management
# ============================================================================
# Design principles:
# 1. Centralized: every dependency is configured in this file
# 2. IMPORTED targets: every dependency is declared as an IMPORTED target
# 3. Categorized: core, optional, and test dependencies
# 4. Transitive: handled automatically by CMake's target_link_libraries
# ============================================================================

# Set dependency include directories
set(DEPS_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv/include
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/mbedtls/include
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/xxhash
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/uthash/src
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/googletest/include
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/googlemock/include
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/cjson
)

# ============================================================================
# libuv
# ============================================================================
message(STATUS "Configuring libuv...")

# Check whether libuv is already built
set(LIBUV_BUILD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv/build)
set(LIBUV_LIB ${LIBUV_BUILD_DIR}/libuv.a)

if(NOT EXISTS ${LIBUV_LIB})
    message(STATUS "Building libuv...")
    # Pass C flags to dependencies for 32-bit builds
    set(LIBUV_CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        -DBUILD_TESTING=OFF
        -DLIBUV_BUILD_SHARED=OFF
        -DLIBUV_BUILD_BENCH=OFF
        -DLIBUV_BUILD_EXAMPLES=OFF
    )
    # Vendored libuv predates AppleClang's stricter const-qualifier check in
    # uv__free (uv-common.c:960). Our -Werror propagates here, so demote just
    # that upstream warning when building the dependency on macOS.
    set(LIBUV_EXTRA_FLAGS "-Wno-format-truncation")
    if(APPLE)
        string(APPEND LIBUV_EXTRA_FLAGS " -Wno-error=incompatible-pointer-types-discards-qualifiers")
    endif()
    if(DEFINED CMAKE_C_FLAGS)
        list(APPEND LIBUV_CMAKE_ARGS "-DCMAKE_C_FLAGS=${CMAKE_C_FLAGS} ${LIBUV_EXTRA_FLAGS}")
    else()
        list(APPEND LIBUV_CMAKE_ARGS "-DCMAKE_C_FLAGS=${LIBUV_EXTRA_FLAGS}")
    endif()
    if(DEFINED CMAKE_CXX_FLAGS)
        list(APPEND LIBUV_CMAKE_ARGS "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS} ${LIBUV_EXTRA_FLAGS}")
    else()
        list(APPEND LIBUV_CMAKE_ARGS "-DCMAKE_CXX_FLAGS=${LIBUV_EXTRA_FLAGS}")
    endif()
    if(DEFINED EXE_LINKER_FLAGS)
        list(APPEND LIBUV_CMAKE_ARGS "-DCMAKE_EXE_LINKER_FLAGS=${EXE_LINKER_FLAGS}")
    endif()
    
    execute_process(
        COMMAND ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv -B ${LIBUV_BUILD_DIR}
            ${LIBUV_CMAKE_ARGS}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv
        RESULT_VARIABLE LIBUV_CONFIG_RESULT
    )

    if(LIBUV_CONFIG_RESULT)
        message(FATAL_ERROR "Failed to configure libuv")
    endif()

    execute_process(
        COMMAND ${CMAKE_COMMAND} --build ${LIBUV_BUILD_DIR} -j
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv
        RESULT_VARIABLE LIBUV_BUILD_RESULT
    )

    if(LIBUV_BUILD_RESULT)
        message(FATAL_ERROR "Failed to build libuv")
    endif()

    message(STATUS "libuv built successfully")
else()
    message(STATUS "libuv already built: ${LIBUV_LIB}")
endif()

# Declare libuv as an IMPORTED static library
add_library(libuv STATIC IMPORTED)
set_target_properties(libuv PROPERTIES
    IMPORTED_LOCATION ${LIBUV_LIB}
    INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/deps/libuv/include
)

# ============================================================================
# mbedtls
# ============================================================================
# Build mbedtls if either HTTPS or WebSocket is enabled
# WebSocket needs mbedtls for TLS support and SHA1/Base64 encoding
if(BUILD_WITH_HTTPS OR BUILD_WITH_WEBSOCKET)
    message(STATUS "Configuring mbedtls...")

    # Check whether mbedtls is already built
    set(MBEDTLS_BUILD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/deps/mbedtls/build)
    set(MBEDTLS_LIBS
        ${MBEDTLS_BUILD_DIR}/library/libmbedtls.a
        ${MBEDTLS_BUILD_DIR}/library/libmbedx509.a
        ${MBEDTLS_BUILD_DIR}/library/libmbedcrypto.a
    )

    if(NOT EXISTS ${MBEDTLS_BUILD_DIR}/library/libmbedtls.a)
        message(STATUS "Building mbedtls...")
        # Pass C flags to dependencies for 32-bit builds
        set(MBEDTLS_CMAKE_ARGS
            -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
            -DENABLE_TESTING=OFF
            -DENABLE_PROGRAMS=OFF
            -DENABLE_DOCS=OFF
        )
        # Add C flags if they're set (for 32-bit builds)
        if(DEFINED CMAKE_C_FLAGS)
            list(APPEND MBEDTLS_CMAKE_ARGS "-DCMAKE_C_FLAGS=${CMAKE_C_FLAGS}")
        endif()
        if(DEFINED CMAKE_CXX_FLAGS)
            list(APPEND MBEDTLS_CMAKE_ARGS "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}")
        endif()
        if(DEFINED EXE_LINKER_FLAGS)
            list(APPEND MBEDTLS_CMAKE_ARGS "-DCMAKE_EXE_LINKER_FLAGS=${EXE_LINKER_FLAGS}")
        endif()
        
        execute_process(
            COMMAND ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_SOURCE_DIR}/deps/mbedtls -B ${MBEDTLS_BUILD_DIR}
                ${MBEDTLS_CMAKE_ARGS}
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/mbedtls
            RESULT_VARIABLE MBEDTLS_CONFIG_RESULT
        )

        if(MBEDTLS_CONFIG_RESULT)
            message(FATAL_ERROR "Failed to configure mbedtls")
        endif()

        execute_process(
                COMMAND ${CMAKE_COMMAND} --build ${MBEDTLS_BUILD_DIR} -j
                WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/mbedtls
                RESULT_VARIABLE MBEDTLS_BUILD_RESULT
            )
        if(MBEDTLS_BUILD_RESULT)
            message(FATAL_ERROR "Failed to build mbedtls")
        endif()

        message(STATUS "mbedtls built successfully")
    else()
        message(STATUS "mbedtls already built")
    endif()

    # Declare mbedtls as an IMPORTED static library (interface library over several sub-libraries)
    add_library(mbedtls INTERFACE IMPORTED)
    set_target_properties(mbedtls PROPERTIES
        INTERFACE_LINK_LIBRARIES "${MBEDTLS_LIBS}"
        INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/deps/mbedtls/include
    )
else()
    message(STATUS "TLS support disabled, skipping mbedtls configuration")
    set(MBEDTLS_LIBS "")
endif()

# ============================================================================
# xxhash
# ============================================================================
message(STATUS "Configuring xxhash...")

set(XXHASH_BUILD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/deps/xxhash)
set(XXHASH_LIB ${XXHASH_BUILD_DIR}/libxxhash.a)

# xxhash's Makefile appends MOREFLAGS to CFLAGS. Propagate -m32 (and other
# C flags) so a 32-bit build produces an i386 archive instead of reusing a
# stale 64-bit libxxhash.a from an earlier build.
set(XXHASH_MOREFLAGS "")
if(DEFINED CMAKE_C_FLAGS AND CMAKE_C_FLAGS MATCHES "-m32")
    set(XXHASH_MOREFLAGS "-m32")
endif()

if(NOT EXISTS ${XXHASH_LIB})
    message(STATUS "Building xxhash...")
    execute_process(
        COMMAND make MOREFLAGS=${XXHASH_MOREFLAGS} libxxhash.a
        WORKING_DIRECTORY ${XXHASH_BUILD_DIR}
        RESULT_VARIABLE XXHASH_BUILD_RESULT
    )

    if(XXHASH_BUILD_RESULT)
        message(WARNING "Failed to build xxhash library, will use source instead")
        set(XXHASH_LIB "")
    else()
        message(STATUS "xxhash built successfully")
    endif()
else()
    message(STATUS "xxhash already built: ${XXHASH_LIB}")
endif()

# Declare xxhash as an IMPORTED static library
add_library(xxhash STATIC IMPORTED)
set_target_properties(xxhash PROPERTIES
    IMPORTED_LOCATION ${XXHASH_LIB}
    INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/deps/xxhash
)

# ============================================================================
# llhttp
# ============================================================================
message(STATUS "Configuring llhttp...")

set(LLHTTP_BUILD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/build)
set(LLHTTP_LIB ${LLHTTP_BUILD_DIR}/libllhttp.a)

# Check whether the llhttp sources exist
if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/build/c/llhttp.c)
    message(WARNING "llhttp C source files not found at ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/build/c/llhttp.c")
    message(WARNING "Please run 'cd deps/llhttp && npm install && npm run build' to generate C source files first.")
    message(WARNING "Or use Makefile: 'cd deps/llhttp && make build/libllhttp.a' to build the static library.")
endif()

if(NOT EXISTS ${LLHTTP_LIB})
    message(STATUS "Building llhttp...")
    
    # Patch llhttp CMakeLists.txt to lower CMake version requirement
    # This is needed for CI environments with older CMake versions
    # Note: Using 3.12.0 minimum for IN_LIST operator support
    
    # 1. Pre-read validation: check if file exists
    if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/CMakeLists.txt)
        message(FATAL_ERROR "llhttp CMakeLists.txt not found at ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/")
    endif()
    
    # 2. Read file content
    file(READ ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/CMakeLists.txt LLHTTP_CMAKE_CONTENT)
    if(NOT LLHTTP_CMAKE_CONTENT)
        message(FATAL_ERROR "Failed to read llhttp CMakeLists.txt (file may be empty or unreadable)")
    endif()
    
    # 3. Check if already patched
    if(LLHTTP_CMAKE_CONTENT MATCHES "cmake_minimum_required\\(VERSION 3\\.12\\.0\\)")
        message(STATUS "llhttp CMakeLists.txt already patched to version 3.12.0")
        set(LLHTTP_CMAKE_CONTENT_PATCHED "${LLHTTP_CMAKE_CONTENT}")
    else()
        # 4. Perform replacement
        string(REPLACE "cmake_minimum_required(VERSION 3.25.0)" "cmake_minimum_required(VERSION 3.12.0)" LLHTTP_CMAKE_CONTENT_PATCHED "${LLHTTP_CMAKE_CONTENT}")
        
        # 5. Verify replacement occurred
        if(LLHTTP_CMAKE_CONTENT STREQUAL LLHTTP_CMAKE_CONTENT_PATCHED)
            message(FATAL_ERROR "Failed to patch llhttp CMake version - target version not found. Original version may have changed.")
        endif()
    endif()
    
    # 5. Write patched file
    file(WRITE ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/CMakeLists.txt "${LLHTTP_CMAKE_CONTENT_PATCHED}")
    
    # 6. Verify write succeeded by reading back
    file(READ ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/CMakeLists.txt LLHTTP_VERIFY_CONTENT)
    if(NOT LLHTTP_VERIFY_CONTENT STREQUAL LLHTTP_CMAKE_CONTENT_PATCHED)
        message(FATAL_ERROR "Failed to write patched llhttp CMakeLists.txt - verification failed")
    endif()
    
    # Pass C flags to dependencies for 32-bit builds
    set(LLHTTP_CMAKE_ARGS
        -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        -DLLHTTP_BUILD_STATIC_LIBS=ON
        -DLLHTTP_BUILD_SHARED_LIBS=OFF
    )
    # Pass C flags if they're set (for 32-bit builds)
    if(DEFINED CMAKE_C_FLAGS)
        list(APPEND LLHTTP_CMAKE_ARGS "-DCMAKE_C_FLAGS=${CMAKE_C_FLAGS} -Wno-error=unused-parameter")
    else()
        list(APPEND LLHTTP_CMAKE_ARGS "-DCMAKE_C_FLAGS=-Wno-error=unused-parameter")
    endif()
    if(DEFINED CMAKE_CXX_FLAGS)
        list(APPEND LLHTTP_CMAKE_ARGS "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS} -Wno-error=unused-parameter")
    else()
        list(APPEND LLHTTP_CMAKE_ARGS "-DCMAKE_CXX_FLAGS=-Wno-error=unused-parameter")
    endif()
    # Pass linker flags if they're set (for 32-bit builds)
    if(DEFINED EXE_LINKER_FLAGS)
        list(APPEND LLHTTP_CMAKE_ARGS "-DCMAKE_EXE_LINKER_FLAGS=${EXE_LINKER_FLAGS}")
    endif()
    
    execute_process(
        COMMAND ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp -B ${LLHTTP_BUILD_DIR}
            ${LLHTTP_CMAKE_ARGS}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp
        RESULT_VARIABLE LLHTTP_CONFIG_RESULT
    )

    if(LLHTTP_CONFIG_RESULT)
        message(FATAL_ERROR "Failed to configure llhttp")
    endif()

    execute_process(
        COMMAND ${CMAKE_COMMAND} --build ${LLHTTP_BUILD_DIR} -j
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp
        RESULT_VARIABLE LLHTTP_BUILD_RESULT
    )

    if(LLHTTP_BUILD_RESULT)
        message(FATAL_ERROR "Failed to build llhttp")
    endif()

    # Verify the generated library file
    if(NOT EXISTS ${LLHTTP_LIB})
        message(FATAL_ERROR "llhttp static library not found at ${LLHTTP_LIB}")
    endif()

    message(STATUS "llhttp built successfully")
else()
    message(STATUS "llhttp already built: ${LLHTTP_LIB}")
    # Verify the library file still exists
    if(NOT EXISTS ${LLHTTP_LIB})
        message(FATAL_ERROR "llhttp static library not found at ${LLHTTP_LIB}. Please rebuild llhttp.")
    endif()
endif()

# Declare llhttp as an IMPORTED static library
add_library(llhttp STATIC IMPORTED)
set_target_properties(llhttp PROPERTIES
    IMPORTED_LOCATION ${LLHTTP_LIB}
    INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/deps/llhttp/include
)

# ============================================================================
# mimalloc
# ============================================================================
if(BUILD_WITH_MIMALLOC)
    message(STATUS "Configuring mimalloc...")

    set(MIMALLOC_BUILD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc/build)
    # Pick the right library file name for the build type
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(MIMALLOC_LIB ${MIMALLOC_BUILD_DIR}/libmimalloc-debug.a)
    else()
        set(MIMALLOC_LIB ${MIMALLOC_BUILD_DIR}/libmimalloc.a)
    endif()

    if(NOT EXISTS ${MIMALLOC_LIB})

        message(STATUS "Building mimalloc...")

        execute_process(

            COMMAND ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc -B ${MIMALLOC_BUILD_DIR}

                -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}

                -DMI_BUILD_STATIC=ON

                -DMI_BUILD_SHARED=OFF

                -DMI_BUILD_TESTS=OFF

                -DMI_BUILD_OBJECT=OFF

                -DMI_INSTALL=OFF

                -DMI_BUILD_OVERRIDE=OFF

            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc

            RESULT_VARIABLE MIMALLOC_CONFIG_RESULT

        )

    

        if(MIMALLOC_CONFIG_RESULT)
                    message(FATAL_ERROR "Failed to configure mimalloc")
                endif()
        
                execute_process(
                    COMMAND ${CMAKE_COMMAND} --build ${MIMALLOC_BUILD_DIR} --target mimalloc-static -j
                    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc
                    RESULT_VARIABLE MIMALLOC_BUILD_RESULT
                )
    

        if(MIMALLOC_BUILD_RESULT)

            message(FATAL_ERROR "Failed to build mimalloc")

        endif()

    

        message(STATUS "mimalloc built successfully")

    else()

        message(STATUS "mimalloc already built: ${MIMALLOC_LIB}")

    endif()

    # Declare mimalloc as an IMPORTED static library
    add_library(mimalloc STATIC IMPORTED)
    set_target_properties(mimalloc PROPERTIES
        IMPORTED_LOCATION ${MIMALLOC_LIB}
        INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/deps/mimalloc/include
    )
endif()

# ============================================================================
# Note: libraries are declared as IMPORTED targets, so custom targets are no longer needed
# ============================================================================

# ============================================================================
# zlib (miniz drop-in replacement for compression support)
# ============================================================================
if(BUILD_WITH_COMPRESSION)
    message(STATUS "Configuring miniz (zlib-compatible) for compression...")

    # miniz source files
    set(MINIZ_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/deps)
    set(MINIZ_INCLUDE_DIR ${MINIZ_ROOT})

    # Build miniz as a static library
    add_library(miniz STATIC
        ${MINIZ_ROOT}/miniz.c
        ${MINIZ_ROOT}/miniz_tdef.c
        ${MINIZ_ROOT}/miniz_tinfl.c
        ${MINIZ_ROOT}/miniz_zip.c
    )
    target_include_directories(miniz PUBLIC
        $<BUILD_INTERFACE:${MINIZ_ROOT}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    )
    target_compile_definitions(miniz PRIVATE MINIZ_NO_STDIO MINIZ_NO_TIME MINIZ_NO_ARCHIVE_APIS)

    # Third-party code is not held to our -Werror standard. On 32-bit,
    # mz_ulong is 32-bit, so miniz's "cast to 64-bit and compare against
    # 0xFFFFFFFF" guard is trivially false (a legitimate no-op) and GCC's
    # -Wtype-limits flags it. Do not patch vendored source for a warning
    # that has no runtime consequence.
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(miniz PRIVATE -Wno-type-limits)
    endif()

    # Install miniz library
    set_target_properties(miniz PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/dist/lib"
    )
    # Install miniz library (part of uvhttp export set)
    install(TARGETS miniz
        EXPORT uvhttp-targets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    )

    # Create zlib alias so existing target_link_libraries(uvhttp PUBLIC zlib) still works
    add_library(zlib ALIAS miniz)

    message(STATUS "Using miniz from: ${MINIZ_ROOT}/miniz.{c,h,tdef.c,tdef.h,tinfl.c,tinfl.h,common.h,export.h}")
    message(STATUS "Compression support: ENABLED (miniz drop-in)")
endif()

if(BUILD_TESTS)

# ============================================================================
# googletest
# ============================================================================
message(STATUS "Configuring googletest...")

set(GTEST_BUILD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest/build)
set(GTEST_LIBS
    ${GTEST_BUILD_DIR}/lib/libgtest_main.a
    ${GTEST_BUILD_DIR}/lib/libgmock_main.a
    ${GTEST_BUILD_DIR}/lib/libgtest.a
    ${GTEST_BUILD_DIR}/lib/libgmock.a
)

# Propagate toolchain flags for 32-bit builds, same as libuv/mbedtls above.
set(GTEST_CMAKE_ARGS
    -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
    -DBUILD_GTEST=ON
    -DBUILD_GMOCK=ON
    -DINSTALL_GTEST=OFF
    -DBUILD_SHARED_LIBS=OFF
    -Dgtest_force_shared_crt=OFF
    -Dgtest_build_samples=OFF
    -Dgtest_build_tests=OFF
)
if(DEFINED CMAKE_C_FLAGS)
    list(APPEND GTEST_CMAKE_ARGS "-DCMAKE_C_FLAGS=${CMAKE_C_FLAGS}")
endif()
if(DEFINED CMAKE_CXX_FLAGS)
    list(APPEND GTEST_CMAKE_ARGS "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}")
endif()
if(DEFINED CMAKE_EXE_LINKER_FLAGS)
    list(APPEND GTEST_CMAKE_ARGS "-DCMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}")
endif()

if(NOT EXISTS ${GTEST_BUILD_DIR}/lib/libgtest.a)
    message(STATUS "Building googletest...")
    execute_process(
        COMMAND ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest -B ${GTEST_BUILD_DIR}
            ${GTEST_CMAKE_ARGS}
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest
        RESULT_VARIABLE GTEST_CONFIG_RESULT
    )

    if(GTEST_CONFIG_RESULT)
        message(FATAL_ERROR "Failed to configure googletest")
    endif()

    execute_process(
        COMMAND ${CMAKE_COMMAND} --build ${GTEST_BUILD_DIR} -j
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest
        RESULT_VARIABLE GTEST_BUILD_RESULT
    )

    if(GTEST_BUILD_RESULT)
        message(FATAL_ERROR "Failed to build googletest")
    endif()

    message(STATUS "googletest built successfully")
else()
    message(STATUS "googletest already built")
endif()

add_custom_target(gtest
    COMMAND ${CMAKE_COMMAND} --build ${GTEST_BUILD_DIR} -j
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/googletest
)

endif()


# ============================================================================
# cJSON
# ============================================================================
message(STATUS "Configuring cJSON...")

set(CJSON_BUILD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/deps/cjson/build)
set(CJSON_LIB ${CJSON_BUILD_DIR}/libcjson.a)

if(NOT EXISTS ${CJSON_LIB})
    message(STATUS "Building cJSON...")
    execute_process(
        COMMAND ${CMAKE_COMMAND} -S ${CMAKE_CURRENT_SOURCE_DIR}/deps/cjson -B ${CJSON_BUILD_DIR}
            -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
            -DBUILD_SHARED_LIBS=OFF
            -DENABLE_CJSON_TEST=OFF
            -DENABLE_CJSON_UTILS=OFF
            -DENABLE_FUZZING=OFF
            # Vendored cJSON declares cmake_minimum_required(VERSION 3.0),
            # which CMake 4 rejects outright; 3.5 is the oldest policy level
            # it still accepts. Unknown to CMake < 4, where it is ignored.
            -DCMAKE_POLICY_VERSION_MINIMUM=3.5
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/cjson
        RESULT_VARIABLE CJSON_CONFIG_RESULT
    )

    if(CJSON_CONFIG_RESULT)
        message(FATAL_ERROR "Failed to configure cJSON")
    endif()

    execute_process(
        COMMAND ${CMAKE_COMMAND} --build ${CJSON_BUILD_DIR} -j
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/deps/cjson
        RESULT_VARIABLE CJSON_BUILD_RESULT
    )

    if(CJSON_BUILD_RESULT)
        message(FATAL_ERROR "Failed to build cJSON")
    endif()

    message(STATUS "cJSON built successfully")
else()
    message(STATUS "cJSON already built: ${CJSON_LIB}")
endif()

# Declare cJSON as an IMPORTED static library
add_library(cjson STATIC IMPORTED)
set_target_properties(cjson PROPERTIES
    IMPORTED_LOCATION ${CJSON_LIB}
    INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/deps/cjson
)

# ============================================================================
# Print dependency information
# ============================================================================
message(STATUS "")
message(STATUS "========================================")
message(STATUS "Dependencies Configuration")
message(STATUS "========================================")
message(STATUS "libuv: ${LIBUV_LIB}")
message(STATUS "mbedtls: ${MBEDTLS_LIBS}")
message(STATUS "xxhash: ${XXHASH_LIB}")
message(STATUS "llhttp: ${LLHTTP_LIB}")
message(STATUS "cjson: ${CJSON_LIB}")
if(BUILD_WITH_MIMALLOC)
    message(STATUS "mimalloc: ${MIMALLOC_LIB}")
endif()
if(BUILD_TESTS)
    message(STATUS "googletest: ${GTEST_LIBS}")
endif()
message(STATUS "========================================")
message(STATUS "")

# ============================================================================
# Dependency export configuration
# ============================================================================
# Convenience dependency variables for examples and tests
# ============================================================================

# Core dependencies (required by the uvhttp library)
set(UVHTTP_CORE_DEPS libuv xxhash llhttp)
if(BUILD_WITH_HTTPS)
    list(APPEND UVHTTP_CORE_DEPS mbedtls)
endif()

# Optional dependencies (examples may use them)
set(UVHTTP_OPTIONAL_DEPS cjson)

# Test dependencies
set(UVHTTP_TEST_DEPS gtest gmock)

# Platform-specific libraries
if(IS_WINDOWS)
    set(UVHTTP_PLATFORM_LIBS "")
elseif(IS_MACOS)
    set(UVHTTP_PLATFORM_LIBS pthread)
else()
    # Linux
    set(UVHTTP_PLATFORM_LIBS pthread m dl)
endif()

# mimalloc (when enabled)
if(BUILD_WITH_MIMALLOC)
    list(APPEND UVHTTP_OPTIONAL_DEPS mimalloc)
endif()

# Export as global variables (this file is included directly by the top-level CMakeLists.txt)
set(UVHTTP_CORE_DEPS ${UVHTTP_CORE_DEPS} CACHE INTERNAL "")
set(UVHTTP_OPTIONAL_DEPS ${UVHTTP_OPTIONAL_DEPS} CACHE INTERNAL "")
set(UVHTTP_TEST_DEPS ${UVHTTP_TEST_DEPS} CACHE INTERNAL "")
set(UVHTTP_PLATFORM_LIBS ${UVHTTP_PLATFORM_LIBS} CACHE INTERNAL "")

message(STATUS "Core dependencies: ${UVHTTP_CORE_DEPS}")
message(STATUS "Optional dependencies: ${UVHTTP_OPTIONAL_DEPS}")
message(STATUS "Platform libraries: ${UVHTTP_PLATFORM_LIBS}")
message(STATUS "")