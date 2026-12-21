/*
 * Conditional request helpers (RFC 9110 §13).
 * Shared by static file serving and any handler with validators.
 */

#if defined(__APPLE__)
#    define _DARWIN_C_SOURCE 1 /* strptime, timegm (hidden by _XOPEN_SOURCE) */
#else
#    define _XOPEN_SOURCE 600 /* strptime, timegm */
#endif

#include "uvhttp_conditional.h"

#include "uvhttp_request.h"
#include "uvhttp_response_internal.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

int uvhttp_request_is_not_modified(uvhttp_request_t* request,
                                   const char* etag, time_t last_modified) {
    if (!request) {
        return 0;
    }

    /* If-None-Match takes precedence (RFC 9110 §13.1.2). The header is a
     * comma-separated list of entity-tags; comparison is weak, so the W/
     * prefix is stripped from both sides. "*" matches any representation. */
    const char* if_none_match =
        uvhttp_request_get_header(request, "If-None-Match");
    if (if_none_match) {
        /* RFC 9110 §13.1.2: a recipient MUST ignore If-Modified-Since when
         * If-None-Match is present, even if the ETag did not match. */
        /* "*" is the whole field value, not a list member: it matches any
         * current representation and therefore needs no ETag on our side.
         * Optional whitespace around it is allowed. */
        const char* star = if_none_match;
        while (*star == ' ' || *star == '\t') {
            star++;
        }
        size_t star_len = strlen(star);
        while (star_len > 0 &&
               (star[star_len - 1] == ' ' || star[star_len - 1] == '\t')) {
            star_len--;
        }
        if (star_len == 1 && star[0] == '*') {
            return 1;
        }
        const char* p = if_none_match;
        while (*p) {
            while (*p == ' ' || *p == ',' || *p == '\t') {
                p++;
            }
            if (*p == '\0') {
                break;
            }
            const char* entry = p;
            int in_quotes = 0;
            const char* end = p;
            while (*end) {
                if (*end == '"') {
                    in_quotes = !in_quotes;
                } else if (*end == ',' && !in_quotes) {
                    break;
                }
                end++;
            }
            const char* cmp = entry;
            size_t cmp_len = (size_t)(end - entry);
            while (cmp_len > 0 &&
                   (cmp[cmp_len - 1] == ' ' || cmp[cmp_len - 1] == '\t')) {
                cmp_len--;
            }
            if (etag && *etag) {
                if (cmp_len >= 2 && (cmp[0] == 'W' || cmp[0] == 'w') &&
                    cmp[1] == '/') {
                    cmp += 2;
                    cmp_len -= 2;
                }
                const char* ref = etag;
                size_t ref_len = strlen(etag);
                if (ref_len >= 2 && (ref[0] == 'W' || ref[0] == 'w') &&
                    ref[1] == '/') {
                    ref += 2;
                    ref_len -= 2;
                }
                if (cmp_len == ref_len && strncmp(cmp, ref, cmp_len) == 0) {
                    return 1;
                }
            }
            p = end;
        }
        return 0; /* INM present: If-Modified-Since is ignored */
    }

    /* If-Modified-Since fallback. */
    const char* if_modified_since =
        uvhttp_request_get_header(request, "If-Modified-Since");
    if (if_modified_since && last_modified > 0) {
        time_t if_time;
        if (uvhttp_parse_http_date(if_modified_since, &if_time) &&
            if_time >= last_modified) {
            return 1;
        }
    }

    return 0;
}

int uvhttp_parse_http_date(const char* value, time_t* out) {
    if (!value || !out) {
        return 0;
    }
    /* RFC 9110 §5.6.7: recipients MUST accept all three HTTP-date forms.
     * Parse as GMT (timegm, not mktime, which would apply the local
     * timezone). */
    static const char* const http_date_formats[] = {
        "%a, %d %b %Y %H:%M:%S GMT", /* IMF-fixdate */
        "%A, %d-%b-%y %H:%M:%S GMT", /* obsolete RFC 850 */
        "%a %b %e %H:%M:%S %Y"       /* asctime */
    };
    for (size_t i = 0;
         i < sizeof(http_date_formats) / sizeof(http_date_formats[0]); ++i) {
        struct tm tm = {0};
        if (strptime(value, http_date_formats[i], &tm)) {
            /* strptime only fills fields, it does not validate them: a day of
             * 00 or a second of 61 parses fine and timegm() then normalises
             * it into some other instant. Reject out-of-range fields so a
             * malformed date cannot become a valid one (and flip a 200 to a
             * 304). Same ranges and approach as the Date header parser. */
            if (tm.tm_mon < 0 || tm.tm_mon > 11 || tm.tm_mday < 1 ||
                tm.tm_mday > 31 || tm.tm_hour < 0 || tm.tm_hour > 23 ||
                tm.tm_min < 0 || tm.tm_min > 59 || tm.tm_sec < 0 ||
                tm.tm_sec > 60) {
                continue;
            }
            /* Range checks alone let 31 Feb through: strptime() already
             * normalises it to 3 Mar, so the parsed month/day pair has to be
             * checked against the month it names. */
            static const int month_days[12] = {31, 28, 31, 30, 31, 30,
                                              31, 31, 30, 31, 30, 31};
            int year = tm.tm_year + 1900;
            int leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
            int limit = month_days[tm.tm_mon] + (tm.tm_mon == 1 && leap);
            if (tm.tm_mday > limit) {
                continue;
            }
            *out = timegm(&tm);
            return 1;
        }
    }
    return 0;
}

uvhttp_error_t uvhttp_respond_not_modified(uvhttp_response_t* response,
                                           const char* etag,
                                           time_t last_modified) {
    if (!response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    uvhttp_error_t err = uvhttp_response_set_status(response, 304);
    if (err != UVHTTP_OK) {
        return err;
    }
    if (etag && *etag) {
        err = uvhttp_response_set_header(response, "ETag", etag);
        if (err != UVHTTP_OK) {
            return err;
        }
    }
    if (last_modified > 0) {
        char time_str[64];
        struct tm tm_buf;
        if (gmtime_r(&last_modified, &tm_buf) &&
            strftime(time_str, sizeof(time_str),
                     "%a, %d %b %Y %H:%M:%S GMT", &tm_buf) > 0) {
            err = uvhttp_response_set_header(response, "Last-Modified",
                                             time_str);
            if (err != UVHTTP_OK) {
                return err;
            }
        }
    }
    return uvhttp_response_send(response);
}
