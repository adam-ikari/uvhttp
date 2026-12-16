#ifndef UVHTTP_COMMON_H
#define UVHTTP_COMMON_H

#include <assert.h>
#include <stddef.h>

/* Include constant definitions */
#include "uvhttp_constants.h"

/* ========== HTTP Method Enumeration ==========
 * Lives here rather than in uvhttp_request.h because both uvhttp_request.h
 * and uvhttp_server.h need it and the two are mutually reachable; common.h
 * is the shared dependency that breaks the cycle.
 * Moved in v3.0.0 for that reason - the type itself is unchanged. */
typedef enum uvhttp_method {
    UVHTTP_ANY = 0,
    UVHTTP_GET,
    UVHTTP_POST,
    UVHTTP_PUT,
    UVHTTP_DELETE,
    UVHTTP_HEAD,
    UVHTTP_OPTIONS,
    UVHTTP_PATCH
} uvhttp_method_t;

/* ========== Static Assertion Macro Definitions ========== */
#if defined(__cplusplus) && __cplusplus >= 201103L
#    define UVHTTP_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#    define UVHTTP_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
/* C99 has no static assertion: fail at compile time with a negative array
 * size. __COUNTER__ keeps each expansion's typedef name unique. */
#    define UVHTTP_STATIC_ASSERT_CAT_(a, b) a##b
#    define UVHTTP_STATIC_ASSERT_CAT(a, b) UVHTTP_STATIC_ASSERT_CAT_(a, b)
#    define UVHTTP_STATIC_ASSERT(cond, msg)                              \
        typedef char UVHTTP_STATIC_ASSERT_CAT(uvhttp_static_assert_,     \
                                              __COUNTER__)[(cond) ? 1    \
                                                                  : -1]
#endif

/* ========== HTTP Header Constants ========== */
/* Buffer size for header names and values (including null terminator) */
/* Note: Optimized for better performance with mimalloc allocator */
#ifndef UVHTTP_HEADER_NAME_BUFFER_SIZE
#    define UVHTTP_HEADER_NAME_BUFFER_SIZE 256
#endif

#ifndef UVHTTP_HEADER_VALUE_BUFFER_SIZE
#    define UVHTTP_HEADER_VALUE_BUFFER_SIZE 2048
#endif

/* Maximum number of headers limit */
#ifndef UVHTTP_MAX_HEADERS
#    define UVHTTP_MAX_HEADERS 64
#endif
#ifndef MAX_HEADERS
#    define MAX_HEADERS UVHTTP_MAX_HEADERS
#endif

#define MAX_HEADER_NAME_LEN (UVHTTP_HEADER_NAME_BUFFER_SIZE - 1)
#define MAX_HEADER_VALUE_LEN (UVHTTP_HEADER_VALUE_BUFFER_SIZE - 1)

#ifdef __cplusplus
extern "C" {
#endif

/* Increase buffer size to prevent overflow, complying with HTTP specification
 */
typedef struct {
    char name[UVHTTP_HEADER_NAME_BUFFER_SIZE];
    char value[UVHTTP_HEADER_VALUE_BUFFER_SIZE];
} uvhttp_header_t;

/* Safe string copy function */
int uvhttp_safe_strcpy(char* dest, size_t dest_size, const char* src);

/* Note: Validation functions have been moved to uvhttp_validation.h */
/* Please use #include "uvhttp_validation.h" to access validation functions */

/* Forward declarations */
typedef struct uvhttp_request uvhttp_request_t;
typedef struct uvhttp_response uvhttp_response_t;

/* Request handler type.
 *
 * The handler owns the response: it should send exactly one response. Return 0
 * on success, or a negative value on error. Contract for the error case: if a
 * handler returns negative without having sent anything, the framework
 * answers 500 Internal Server Error, so the client never sees an empty
 * response on a closed connection. A negative return after a response was
 * sent is only logged. */
typedef int (*uvhttp_request_handler_t)(uvhttp_request_t* request,
                                        uvhttp_response_t* response);

#ifdef __cplusplus
}
#endif

#endif /* UVHTTP_COMMON_H */