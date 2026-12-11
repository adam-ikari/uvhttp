/*
 * Cookie helpers (RFC 6265).
 *
 * Request side: read one cookie by name from the Cookie header(s).
 * Response side: append a Set-Cookie header with the common attributes.
 *
 * The library keeps no cookie state: these are pure parse/serialize helpers.
 */

#ifndef UVHTTP_COOKIE_H
#define UVHTTP_COOKIE_H

#include "uvhttp_error.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Forward declarations (the structs are defined in their own headers). */
typedef struct uvhttp_request uvhttp_request_t;
typedef struct uvhttp_response uvhttp_response_t;

/**
 * @brief Copy the value of cookie @p name into @p out (NUL-terminated).
 *
 * Cookie names are case-sensitive; surrounding spaces and one pair of
 * double quotes around the value are stripped. All Cookie headers of the
 * request are scanned.
 *
 * @param request  request to read
 * @param name     cookie name (non-empty)
 * @param out      destination buffer
 * @param out_size destination size in bytes (needs value length + 1)
 *
 * @return UVHTTP_OK when written,
 *         UVHTTP_ERROR_NOT_FOUND when no such cookie exists,
 *         UVHTTP_ERROR_BUFFER_TOO_SMALL when @p out_size is too small,
 *         UVHTTP_ERROR_INVALID_PARAM on NULL input or empty name
 */
uvhttp_error_t uvhttp_request_get_cookie(uvhttp_request_t* request,
                                        const char* name, char* out,
                                        size_t out_size);

/**
 * @brief One Set-Cookie header to append.
 *
 * NULL string fields are omitted. @c max_age is omitted when negative.
 * @c same_site, when set, must be "Strict", "Lax" or "None"
 * (case-insensitive).
 */
typedef struct {
    const char* name;      /* required */
    const char* value;     /* NULL = empty value */
    const char* path;      /* optional */
    const char* domain;    /* optional */
    long max_age;         /* < 0 = omit */
    int secure;           /* non-zero = add Secure */
    int http_only;        /* non-zero = add HttpOnly */
    const char* same_site; /* optional */
} uvhttp_cookie_t;

/**
 * @brief Append a Set-Cookie header to @p response.
 *
 * Call it once per cookie: Set-Cookie is a list header and every call adds
 * one entry. The response is not modified on error.
 *
 * @return UVHTTP_OK, UVHTTP_ERROR_INVALID_PARAM (NULL argument, invalid
 *         name/value/attribute), or UVHTTP_ERROR_BUFFER_TOO_SMALL when the
 *         serialized cookie exceeds one header value.
 */
uvhttp_error_t uvhttp_response_add_cookie(uvhttp_response_t* response,
                                         const uvhttp_cookie_t* cookie);

#ifdef __cplusplus
}
#endif

#endif /* UVHTTP_COOKIE_H */
