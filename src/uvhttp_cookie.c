/*
 * Cookie helpers (RFC 6265): request lookup and Set-Cookie serialization.
 * Pure functions over the request/response structs; no cookie state is kept.
 */

#include "uvhttp_cookie.h"

#include "uvhttp_constants.h"
#include "uvhttp_request.h"
#include "uvhttp_response_internal.h"
#include "uvhttp_validation.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

/* RFC 6265 cookie-octet: %x21 / %x23-2B / %x2D-3A / %x3C-5B / %x5D-7E.
 * Notably excludes space, DQUOTE, comma, semicolon and backslash. */
static int is_cookie_octet(unsigned char c) {
    return c == 0x21 || (c >= 0x23 && c <= 0x2B) || (c >= 0x2D && c <= 0x3A) ||
           (c >= 0x3C && c <= 0x5B) || (c >= 0x5D && c <= 0x7E);
}

static int valid_cookie_value(const char* value) {
    for (const unsigned char* p = (const unsigned char*)value; *p; ++p) {
        if (!is_cookie_octet(*p)) {
            return 0;
        }
    }
    return 1;
}

/* Parse one "name=value" pair starting at *pp; advance past it. Returns 0 on
 * a pair, 1 at end, -1 on a malformed segment (skipped by the caller). */
static int next_pair(const char** pp, const char** name, size_t* name_len,
                     const char** value, size_t* value_len) {
    const char* p = *pp;
    while (*p == ' ' || *p == '\t' || *p == ';') {
        p++;
    }
    if (*p == '\0') {
        *pp = p;
        return 1;
    }

    const char* ns = p;
    while (*p && *p != '=' && *p != ';') {
        p++;
    }
    const char* ne = p;
    while (ne > ns && (ne[-1] == ' ' || ne[-1] == '\t')) {
        ne--;
    }

    if (*p != '=') {
        /* A bare token (no '='): malformed for our purposes; skip to ';'. */
        while (*p && *p != ';') {
            p++;
        }
        *pp = p;
        return -1;
    }
    p++; /* '=' */
    while (*p == ' ' || *p == '\t') {
        p++; /* tolerate optional whitespace around '=' */
    }

    const char* vs;
    const char* ve;
    if (*p == '"') {
        p++;
        vs = p;
        while (*p && *p != '"') {
            p++;
        }
        ve = p;
        if (*p == '"') {
            p++;
        }
    } else {
        vs = p;
        while (*p && *p != ';') {
            p++;
        }
        ve = p;
        while (ve > vs && (ve[-1] == ' ' || ve[-1] == '\t')) {
            ve--;
        }
    }
    /* Skip anything left in this segment (e.g. after a closing quote). */
    while (*p && *p != ';') {
        p++;
    }
    *pp = p;
    *name = ns;
    *name_len = (size_t)(ne - ns);
    *value = vs;
    *value_len = (size_t)(ve - vs);
    return 0;
}

uvhttp_error_t uvhttp_request_get_cookie(uvhttp_request_t* request,
                                        const char* name, char* out,
                                        size_t out_size) {
    if (!request || !name || !out || out_size == 0 || name[0] == '\0') {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    size_t wanted = strlen(name);

    for (size_t h = 0; h < request->header_count; ++h) {
        const uvhttp_header_t* header = uvhttp_request_get_header_at(request, h);
        if (!header || strcasecmp(header->name, "Cookie") != 0) {
            continue;
        }
        const char* p = header->value;
        const char* cname;
        const char* cvalue;
        size_t cname_len;
        size_t cvalue_len;
        int rc;
        while ((rc = next_pair(&p, &cname, &cname_len, &cvalue,
                               &cvalue_len)) == 0 ||
               rc == -1) {
            if (rc == 0 && cname_len == wanted &&
                strncmp(cname, name, wanted) == 0) {
                if (cvalue_len + 1 > out_size) {
                    return UVHTTP_ERROR_BUFFER_TOO_SMALL;
                }
                memcpy(out, cvalue, cvalue_len);
                out[cvalue_len] = '\0';
                return UVHTTP_OK;
            }
        }
    }
    return UVHTTP_ERROR_NOT_FOUND;
}

uvhttp_error_t uvhttp_response_add_cookie(uvhttp_response_t* response,
                                         const uvhttp_cookie_t* cookie) {
    if (!response || !cookie || !cookie->name) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (uvhttp_validate_header_name(cookie->name) == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    const char* value = cookie->value ? cookie->value : "";
    if (!valid_cookie_value(value)) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (cookie->path && uvhttp_validate_header_value_safe(cookie->path) == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (cookie->domain &&
        uvhttp_validate_header_value_safe(cookie->domain) == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (cookie->same_site && strcasecmp(cookie->same_site, "Strict") != 0 &&
        strcasecmp(cookie->same_site, "Lax") != 0 &&
        strcasecmp(cookie->same_site, "None") != 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    char buf[UVHTTP_MAX_HEADER_VALUE_SIZE];
    int n = snprintf(buf, sizeof(buf), "%s=%s", cookie->name, value);
    if (n < 0 || (size_t)n >= sizeof(buf)) {
        return UVHTTP_ERROR_BUFFER_TOO_SMALL;
    }
    size_t len = (size_t)n;

#define COOKIE_APPEND(...)                                                     \
    do {                                                                       \
        int w = snprintf(buf + len, sizeof(buf) - len, __VA_ARGS__);            \
        if (w < 0 || (size_t)w >= sizeof(buf) - len) {                          \
            return UVHTTP_ERROR_BUFFER_TOO_SMALL;                               \
        }                                                                      \
        len += (size_t)w;                                                      \
    } while (0)

    if (cookie->max_age >= 0) {
        COOKIE_APPEND("; Max-Age=%ld", cookie->max_age);
    }
    if (cookie->domain) {
        COOKIE_APPEND("; Domain=%s", cookie->domain);
    }
    if (cookie->path) {
        COOKIE_APPEND("; Path=%s", cookie->path);
    }
    if (cookie->same_site) {
        COOKIE_APPEND("; SameSite=%s", cookie->same_site);
    }
    if (cookie->secure) {
        COOKIE_APPEND("; Secure");
    }
    if (cookie->http_only) {
        COOKIE_APPEND("; HttpOnly");
    }
#undef COOKIE_APPEND

    /* Set-Cookie is a list header: set_header appends a new entry each call. */
    return uvhttp_response_set_header(response, "Set-Cookie", buf);
}
