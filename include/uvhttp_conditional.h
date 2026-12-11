/*
 * Conditional requests (RFC 9110 §13): decide whether a cached response is
 * still fresh, and emit a 304 with the validators a 200 would have carried.
 *
 * These helpers are independent of static file serving; any handler with an
 * ETag and/or Last-Modified value can use them.
 */

#ifndef UVHTTP_CONDITIONAL_H
#define UVHTTP_CONDITIONAL_H

#include "uvhttp_error.h"

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct uvhttp_request uvhttp_request_t;
typedef struct uvhttp_response uvhttp_response_t;

/**
 * @brief Parse an HTTP-date (IMF-fixdate, RFC 850 or asctime) as GMT.
 *
 * @param value Header value to parse
 * @param out   Receives the epoch seconds on success
 *
 * @return 1 on success, 0 when the value is not a valid HTTP-date
 */
int uvhttp_parse_http_date(const char* value, time_t* out);

/**
 * @brief Would a 304 be correct for this request?
 *
 * Evaluates If-None-Match first (RFC 9110 §13.1.2: it takes precedence over
 * If-Modified-Since), using weak comparison and accepting a comma-separated
 * list or "*". Falls back to If-Modified-Since (all three HTTP-date formats)
 * when If-None-Match is absent.
 *
 * @param request        request to inspect (NULL returns 0)
 * @param etag           current representation ETag, quoted (may be NULL)
 * @param last_modified  current representation mtime (0 = unknown)
 *
 * @return 1 when the client's copy is fresh and a 304 is appropriate, else 0
 */
int uvhttp_request_is_not_modified(uvhttp_request_t* request,
                                   const char* etag, time_t last_modified);

/**
 * @brief Send a 304 Not Modified with the given validators.
 *
 * Sets the status, adds ETag and Last-Modified when provided, and sends the
 * (body-less) response. Cache policy headers stay with the caller.
 *
 * @return UVHTTP_OK when queued, otherwise a uvhttp_error_t
 */
uvhttp_error_t uvhttp_respond_not_modified(uvhttp_response_t* response,
                                           const char* etag,
                                           time_t last_modified);

#ifdef __cplusplus
}
#endif

#endif /* UVHTTP_CONDITIONAL_H */
