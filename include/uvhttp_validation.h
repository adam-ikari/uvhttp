/**
 * @file uvhttp_validation.h
 * @brief Input validation module
 *
 * This module provides validation functions for HTTP input data including
 * URL paths, headers, and query strings. All functions are inline-optimized
 * for zero runtime overhead.
 *
 * @note These functions validate input against security best practices
 *       to prevent injection attacks and buffer overflows.
 */

#ifndef UVHTTP_VALIDATION_H
#define UVHTTP_VALIDATION_H

#include "uvhttp_constants.h"

#include <ctype.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Dangerous character constants */
static const char dangerous_path_chars[] = {'<', '>', ':',  '"',
                                            '|', '*', '\n', '\r'};
static const char dangerous_query_chars[] = {'<', '>', '"', '\'', '\n', '\r'};
static const char dangerous_header_chars[] = {'\n', '\r'};

/* ========== Inline Validation Functions ========== */

/**
 * @brief Validate string length is within specified range
 *
 * @param str String to validate (NULL returns FALSE)
 * @param min_len Minimum allowed length
 * @param max_len Maximum allowed length
 * @return int TRUE if length is valid, FALSE otherwise
 *
 * @note This function is inline-optimized for performance
 * @note NULL string returns FALSE
 */
static inline int uvhttp_validate_string_length(const char* str, size_t min_len,
                                                size_t max_len) {
    if (!str)
        return FALSE;
    size_t len = strlen(str);
    return (len >= min_len && len <= max_len) ? TRUE : FALSE;
}

/**
 * @brief Validate URL path is safe
 *
 * @param path URL path to validate
 * @return int TRUE if path is safe, FALSE otherwise
 *
 * @note Checks for dangerous characters: < > : " | * \n \r
 * @note Path length must be between 1 and UVHTTP_MAX_PATH_SIZE
 * @note Path must start with /
 * @note Checks for path traversal attacks (../, ..\\, %2e%2e, etc.)
 * @note Validates URL encoding sequences (must be properly encoded %XX)
 * @note NULL path returns FALSE
 * @note Does NOT check for '?' as it's valid in query strings
 */
static inline int uvhttp_validate_url_path(const char* path) {
    if (!path)
        return FALSE;
    if (!uvhttp_validate_string_length(path, 1, UVHTTP_MAX_PATH_SIZE))
        return FALSE;
    // Path must start with /
    if (path[0] != '/')
        return FALSE;

    // Check for path traversal attacks (../)
    if (strstr(path, "../"))
        return FALSE;

    // Check for Windows-style path traversal (..\\)
    if (strstr(path, "..\\"))
        return FALSE;

    // Check for path traversal after percent-decoding: "../" can be spelled
    // "..%2f", "..%2e/", ".%2e/", "%2e%2e%5c", ... Only dots and separators
    // matter, so decode %XX on the fly and reject a segment made of two or
    // more dots with nothing else in it (".." or "..."). A decoded NUL is
    // data here, not the end of the string.
    {
        int dots = 0;
        int other = 0;
        for (const char* p = path;; p++) {
            int c = (unsigned char)*p;
            if (c == '\0') {
                if (dots >= 2 && other == 0)
                    return FALSE;
                break;
            }
            if (c == '%' && *(p + 1) && *(p + 2) &&
                isxdigit((unsigned char)*(p + 1)) &&
                isxdigit((unsigned char)*(p + 2))) {
                int hi = isdigit((unsigned char)*(p + 1))
                             ? *(p + 1) - '0'
                             : (tolower((unsigned char)*(p + 1)) - 'a' + 10);
                int lo = isdigit((unsigned char)*(p + 2))
                             ? *(p + 2) - '0'
                             : (tolower((unsigned char)*(p + 2)) - 'a' + 10);
                c = hi * 16 + lo;
                p += 2;
            }
            if (c == '/' || c == '\\') {
                if (dots >= 2 && other == 0)
                    return FALSE;
                dots = 0;
                other = 0;
            } else if (c == '.') {
                dots++;
            } else {
                other++;
            }
        }
    }

    // Validate URL encoding sequences (must be %XX format)
    for (const char* p = path; *p; p++) {
        if (*p == '%') {
            // Check if there are at least 2 more characters
            if (!*(p + 1) || !*(p + 2))
                return FALSE;
            // isxdigit takes the value of an unsigned char (or EOF); a plain
            // char may be negative here.
            unsigned char hi = (unsigned char)*(p + 1);
            unsigned char lo = (unsigned char)*(p + 2);
            // Check if next 2 characters are valid hex digits
            if (!isxdigit(hi) || !isxdigit(lo))
                return FALSE;
            /* %00 decodes to NUL: any C-string consumer would see a
             * truncated path, and no file name can contain NUL. */
            if (hi == '0' && lo == '0')
                return FALSE;
            p += 2;  // Skip the hex digits
        }
    }

    // Check for dangerous characters
    for (size_t i = 0; i < sizeof(dangerous_path_chars); i++) {
        if (strchr(path, dangerous_path_chars[i]))
            return FALSE;
    }

    return TRUE;
}

/**
 * @brief Whether an Accept-Encoding field value accepts a content coding
 *
 * @param header Accept-Encoding field value (NULL: any coding acceptable)
 * @param coding Content coding token, e.g. "gzip"
 * @return int TRUE if the coding is acceptable, FALSE otherwise
 *
 * @note RFC 9110 §12.5.3: q=0 refuses the coding, the most specific entry
 *       wins (coding beats "*"), tokens are case-insensitive
 * @note A field value that does not list the coding (and has no "*")
 *       refuses it
 */
static inline int uvhttp_accepts_content_coding(const char* header,
                                                const char* coding) {
    if (!header)
        return TRUE;
    size_t coding_len = strlen(coding);
    int coding_q = -1;
    int star_q = -1;
    const char* p = header;
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == '\t') {
            p++;
        }
        const char* tok = p;
        while (*p && *p != ',' && *p != ';') {
            p++;
        }
        const char* tok_end = p;
        while (tok_end > tok && (tok_end[-1] == ' ' || tok_end[-1] == '\t')) {
            tok_end--;
        }
        int q = 1000; /* q=1 unless an explicit q-value follows */
        if (*p == ';') {
            p++;
            while (*p && *p != ',') {
                if (*p == 'q' || *p == 'Q') {
                    p++;
                    while (*p == ' ' || *p == '\t') {
                        p++;
                    }
                    if (*p == '=') {
                        p++;
                        while (*p == ' ' || *p == '\t') {
                            p++;
                        }
                        q = (int)(strtod(p, NULL) * 1000.0);
                    }
                    break;
                }
                p++;
            }
            while (*p && *p != ',') {
                p++;
            }
        }
        size_t len = (size_t)(tok_end - tok);
        if (len == coding_len && strncasecmp(tok, coding, coding_len) == 0) {
            coding_q = q;
        } else if (len == 1 && tok[0] == '*') {
            star_q = q;
        }
    }
    if (coding_q >= 0)
        return coding_q > 0 ? TRUE : FALSE;
    if (star_q >= 0)
        return star_q > 0 ? TRUE : FALSE;
    return FALSE;
}

/**
 * @brief Validate HTTP header name is valid
 *
 * @param name HTTP header name to validate
 * @return int TRUE if name is valid, FALSE otherwise
 *
 * @note Valid characters: alphanumeric and hyphen (-)
 * @note Name length must be between 1 and UVHTTP_MAX_HEADER_NAME_SIZE
 * @note NULL name returns FALSE
 */
static inline int uvhttp_validate_header_name(const char* name) {
    if (!name)
        return FALSE;
    if (!uvhttp_validate_string_length(name, 1, UVHTTP_MAX_HEADER_NAME_SIZE))
        return FALSE;
    for (size_t i = 0; i < strlen(name); i++) {
        char c = name[i];
        if (!isalnum(c) && c != '-')
            return FALSE;
    }
    return TRUE;
}

/**
 * @brief Validate HTTP header value is safe
 *
 * @param value HTTP header value to validate
 * @return int TRUE if value is safe, FALSE otherwise
 *
 * @note Checks for dangerous characters: \n \r (header injection)
 * @note Value length must be between 0 and UVHTTP_MAX_HEADER_VALUE_SIZE
 * @note NULL value returns FALSE
 * @note Empty string ("") is considered safe
 */
static inline int uvhttp_validate_header_value_safe(const char* value) {
    if (!value)
        return FALSE;
    size_t len = strlen(value);
    if (len > UVHTTP_MAX_HEADER_VALUE_SIZE)
        return FALSE;
    // Check for control characters (0x00-0x1F and 0x7F)
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)value[i];
        if (c < 0x20 || c == 0x7F)
            return FALSE;
    }
    return TRUE;
}

/**
 * @brief Validate query string is safe
 *
 * @param query Query string to validate
 * @return int TRUE if query is safe, FALSE otherwise
 *
 * @note Checks for dangerous characters: < > " ' \n \r
 * @note Query length must be between 0 and UVHTTP_MAX_URL_SIZE
 * @note NULL query returns TRUE (empty query is valid)
 */
static inline int uvhttp_validate_query_string(const char* query) {
    if (!query)
        return TRUE;
    if (!uvhttp_validate_string_length(query, 0, UVHTTP_MAX_URL_SIZE))
        return FALSE;
    for (size_t i = 0; i < sizeof(dangerous_query_chars); i++) {
        if (strchr(query, dangerous_query_chars[i]))
            return FALSE;
    }
    return TRUE;
}

#ifdef __cplusplus
}
#endif

#endif /* UVHTTP_VALIDATION_H */