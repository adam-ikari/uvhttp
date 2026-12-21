/**
 * @file uvhttp_middleware.h
 * @brief Compile-time zero-overhead middleware system
 *
 * Design:
 * - The chain expands at compile time into a static array: no runtime
 *   registration or lookup cost.
 * - Shared context: middleware in a chain share one context, cleaned up once
 *   at the end of the chain.
 * - Short-circuit semantics come in two layers; callers must pick the right
 *   one for the job:
 *     - UVHTTP_EXECUTE_MIDDLEWARE / _CHAIN: run the chain only and return
 *       CONTINUE/STOP. STOP only stops the remaining middleware in the chain
 *       and does **not** leave the handler body. Use it for middleware such as
 *       logging or timing where stopping is harmless.
 *     - UVHTTP_MIDDLEWARE_GUARD / _CHAIN_GUARD: on top of the above, send the
 *       current response on STOP and `return UVHTTP_OK`, so the handler body's
 *       side effects really do not happen. Use it for policy points that must
 *       block: authentication, rate limiting, billing.
 *   "STOP does not short-circuit the handler body" was a known defect of this
 *   module; the guard macros are the fix.
 *
 * Core macros:
 * - UVHTTP_EXECUTE_MIDDLEWARE(req, resp, mw1, mw2, ...)
 *     Run a middleware chain inline; the expression value is CONTINUE(0) /
 *     STOP(1).
 * - UVHTTP_MIDDLEWARE_GUARD(req, resp, mw1, mw2, ...)
 *     Guard-style run: send the response and return immediately on STOP. Must
 *     be used inside a handler that returns int.
 * - UVHTTP_DEFINE_MIDDLEWARE_CHAIN(name, mw1, mw2, ...)
 *     Define a reusable middleware chain (a static array).
 * - UVHTTP_EXECUTE_MIDDLEWARE_CHAIN / UVHTTP_MIDDLEWARE_CHAIN_GUARD
 *     Run / guard versions for a predefined chain.
 * - UVHTTP_DEFINE_MIDDLEWARE_HANDLER(handler)
 *     Wrap a route handler as middleware (returns 0 = CONTINUE, non-zero =
 *     STOP).
 *
 * Usage example:
 * @code
 *   int my_handler(uvhttp_request_t* req, uvhttp_response_t* resp) {
 *       UVHTTP_MIDDLEWARE_GUARD(req, resp, auth_middleware);
 *       // If auth returns STOP, the line above returns and the rest is skipped
 *       UVHTTP_EXECUTE_MIDDLEWARE(req, resp, logging_middleware);
 *       uvhttp_response_prepare(resp, 200, NULL, 0, NULL, 0);
 *       ...
 *   }
 * @endcode
 */

#ifndef UVHTTP_MIDDLEWARE_H
#define UVHTTP_MIDDLEWARE_H

#include <stddef.h>

#include "uvhttp_common.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Middleware return values */
#define UVHTTP_MIDDLEWARE_CONTINUE 0
#define UVHTTP_MIDDLEWARE_STOP 1

/* Middleware context */
typedef struct uvhttp_middleware_context {
    void* data;
    void (*cleanup)(void* data);
} uvhttp_middleware_context_t;

/* Middleware handler function type */
typedef int (*uvhttp_middleware_handler_t)(uvhttp_request_t* request,
                                           uvhttp_response_t* response,
                                           uvhttp_middleware_context_t* ctx);

/*
 * Chain runner: one context shared across the chain, cleaned up exactly once
 * whether the chain runs to completion or is interrupted by STOP.
 * Returns UVHTTP_MIDDLEWARE_CONTINUE(0) or UVHTTP_MIDDLEWARE_STOP(1).
 */
static inline int uvhttp_middleware_run(
    const uvhttp_middleware_handler_t* handlers, size_t count,
    uvhttp_request_t* request, uvhttp_response_t* response) {
    uvhttp_middleware_context_t ctx = {0, NULL};
    for (size_t i = 0; i < count; ++i) {
        if (handlers[i] != NULL &&
            handlers[i](request, response, &ctx) != UVHTTP_MIDDLEWARE_CONTINUE) {
            if (ctx.cleanup) {
                ctx.cleanup(ctx.data);
            }
            return UVHTTP_MIDDLEWARE_STOP;
        }
    }
    if (ctx.cleanup) {
        ctx.cleanup(ctx.data);
    }
    return UVHTTP_MIDDLEWARE_CONTINUE;
}

/*
 * Inline chains keep their handler array in a call-site-unique static const
 * object instead of a compound literal. A compound literal is valid C99 but
 * a GNU extension in C++, which broke -pedantic C++ consumers of this public
 * header. The array lives in .rodata; no runtime allocation or copy.
 */
#define _UVHTTP_MW_RUN(counter, req, resp, ...)                              \
    do {                                                                     \
        static const uvhttp_middleware_handler_t _mw_handlers_##counter[] =  \
            {__VA_ARGS__};                                                   \
        (void)uvhttp_middleware_run(_mw_handlers_##counter,                  \
                                    sizeof(_mw_handlers_##counter) /         \
                                        sizeof(_mw_handlers_##counter[0]),   \
                                    (req), (resp));                          \
    } while (0)

#define UVHTTP_EXECUTE_MIDDLEWARE(req, resp, ...) \
    _UVHTTP_MW_RUN(__COUNTER__, req, resp, __VA_ARGS__)

/*
 * Guard version: on STOP, atomically send the status/headers/body the
 * middleware already set and return from the handler immediately. Sending goes
 * through the public uvhttp_respond, which reads back the fields already
 * prepared in the response, so middleware should write with
 * uvhttp_response_prepare rather than step-by-step setters.
 * The handler must return int (the library's standard handler signature);
 * otherwise do not use this macro.
 */
#define _UVHTTP_MW_GUARD(counter, req, resp, ...)                            \
    do {                                                                     \
        static const uvhttp_middleware_handler_t _mw_guard_##counter[] =     \
            {__VA_ARGS__};                                                   \
        if (uvhttp_middleware_run(_mw_guard_##counter,                       \
                                  sizeof(_mw_guard_##counter) /              \
                                      sizeof(_mw_guard_##counter[0]),        \
                                  (req), (resp)) !=                          \
            UVHTTP_MIDDLEWARE_CONTINUE) {                                    \
            if (resp) {                                                       \
                uvhttp_respond((resp), (resp)->status_code, NULL,             \
                               (resp)->body, (resp)->body_length);           \
            }                                                                 \
            return UVHTTP_OK;                                                \
        }                                                                    \
    } while (0)

#define UVHTTP_MIDDLEWARE_GUARD(req, resp, ...) \
    _UVHTTP_MW_GUARD(__COUNTER__, req, resp, __VA_ARGS__)

/* Define middleware chain (for reuse) */
#define UVHTTP_DEFINE_MIDDLEWARE_CHAIN(name, ...)                  \
    static const uvhttp_middleware_handler_t name##_handlers[] = { \
        __VA_ARGS__};                                              \
    static const size_t name##_count =                             \
        sizeof(name##_handlers) / sizeof(name##_handlers[0])

#define UVHTTP_EXECUTE_MIDDLEWARE_CHAIN(req, resp, name)     uvhttp_middleware_run((name##_handlers), (name##_count), (req), (resp))

#define UVHTTP_MIDDLEWARE_CHAIN_GUARD(req, resp, name)                        \
    do {                                                                     \
        if (UVHTTP_EXECUTE_MIDDLEWARE_CHAIN((req), (resp), name) !=           \
            UVHTTP_MIDDLEWARE_CONTINUE) {                                    \
            if (resp) {                                                       \
                uvhttp_respond((resp), (resp)->status_code, NULL,             \
                               (resp)->body, (resp)->body_length);           \
            }                                                                 \
            return UVHTTP_OK;                                                \
        }                                                                    \
    } while (0)

/**
 * UVHTTP_MIDDLEWARE_HANDLER(handler)
 * Refers to the wrapper function name created by
 * UVHTTP_DEFINE_MIDDLEWARE_HANDLER. Use it to pass a route handler as
 * middleware in UVHTTP_EXECUTE_MIDDLEWARE.
 *
 * UVHTTP_DEFINE_MIDDLEWARE_HANDLER(handler)
 * Adapts the uvhttp_request_handler_t signature to
 * uvhttp_middleware_handler_t. A route handler returning 0 is CONTINUE,
 * non-zero is STOP.
 *
 * Usage:
 *   UVHTTP_DEFINE_MIDDLEWARE_HANDLER(my_handler);
 *   UVHTTP_EXECUTE_MIDDLEWARE(req, resp,
 *       auth_middleware,
 *       UVHTTP_MIDDLEWARE_HANDLER(my_handler));
 */
#define UVHTTP_MIDDLEWARE_HANDLER(handler) _uvhttp_mw_handler_wrapper_##handler

#define UVHTTP_DEFINE_MIDDLEWARE_HANDLER(handler)         \
    static int _uvhttp_mw_handler_wrapper_##handler(      \
        uvhttp_request_t* _req, uvhttp_response_t* _resp, \
        uvhttp_middleware_context_t* _ctx) {              \
        (void)_ctx;                                       \
        int _ret = handler(_req, _resp);                  \
        return _ret == 0 ? UVHTTP_MIDDLEWARE_CONTINUE     \
                         : UVHTTP_MIDDLEWARE_STOP;        \
    }

#ifdef __cplusplus
}
#endif

#endif /* UVHTTP_MIDDLEWARE_H */