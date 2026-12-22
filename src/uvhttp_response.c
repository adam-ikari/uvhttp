#include "uvhttp_response.h"
#include "uvhttp_response_internal.h"

#include "uvhttp_allocator.h"
#include "uvhttp_common.h"
#include "uvhttp_connection.h"
#include "uvhttp_constants.h"
#include "uvhttp_error_handler.h"
#include "uvhttp_features.h"
#include "uvhttp_gzip_cache.h"
#include "uvhttp_hash.h"
#include "uvhttp_logging.h"
#include "uvhttp_server.h"
#include "uvhttp_validation.h"

#include <limits.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#if UVHTTP_FEATURE_COMPRESSION
#    include <zlib.h>
#endif

/* ========== Compression Implementation ========== */

#if UVHTTP_FEATURE_COMPRESSION

/**
 * @brief Compress data using gzip
 *
 * @param input Input data
 * @param input_len Input data length
 * @param output Output buffer (caller must free)
 * @param output_len Output data length
 * @return uvhttp_error_t UVHTTP_OK on success, an error code on failure
 *
 * @note Uses zlib-style deflate (from qwrt's vendored miniz) at default level 6
 * @note Emits a real gzip stream (RFC 1952: gzip header + raw deflate + CRC32
 *   + ISIZE trailer), NOT zlib-wrapped deflate — the two formats are distinct
 *   and standard gzip decoders reject zlib streams (magic 0x78 vs 0x1f8b).
 * @note Caller is responsible for freeing output buffer
 */
static uvhttp_error_t uvhttp_compress_gzip(const char* input, size_t input_len,
                                           char** output, size_t* output_len) {
    if (!input || !output || !output_len) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (input_len == 0) {
        *output = NULL;
        *output_len = 0;
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* deflate raw (no zlib header) + gzip header (10) + CRC32 + ISIZE (8) */
    const size_t gzip_header_len = 10;
    const size_t trailer_len = 8;
    uLongf raw_size = compressBound(input_len);
    char* buf = uvhttp_alloc(gzip_header_len + raw_size + trailer_len);
    if (!buf) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    /* gzip header (RFC 1952): magic, method=deflate, flags=0, mtime=0,
     * xfl=0, OS=0xff (unknown; avoids OS-specific byte) */
    buf[0] = 0x1f;
    buf[1] = 0x8b;
    buf[2] = 0x08;
    buf[3] = 0x00;
    buf[4] = 0x00;
    buf[5] = 0x00;
    buf[6] = 0x00;
    buf[7] = 0x00;
    buf[8] = 0x00;
    buf[9] = 0xff;

    /* raw deflate stream */
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED,
                     -Z_DEFAULT_WINDOW_BITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        uvhttp_free(buf);
        return UVHTTP_ERROR_IO_ERROR;
    }
    zs.next_in = (Bytef*)input;
    zs.avail_in = (uInt)(input_len > 0xFFFFFFFFUL ? 0xFFFFFFFFUL : input_len);
    zs.next_out = (Bytef*)(buf + gzip_header_len);
    zs.avail_out = (uInt)raw_size;
    int result = deflate(&zs, Z_FINISH);
    if (result != Z_STREAM_END) {
        deflateEnd(&zs);
        uvhttp_free(buf);
        UVHTTP_LOG_ERROR("gzip deflate failed: %d\n", result);
        return UVHTTP_ERROR_IO_ERROR;
    }
    size_t deflate_len = zs.total_out;
    deflateEnd(&zs);

    /* CRC32 of the ORIGINAL input + ISIZE (input_len mod 2^32), little-endian
     */
    unsigned long crc = crc32(0L, (const Bytef*)input, input_len);
    char* tp = buf + gzip_header_len + deflate_len;
    tp[0] = (char)(crc & 0xff);
    tp[1] = (char)((crc >> 8) & 0xff);
    tp[2] = (char)((crc >> 16) & 0xff);
    tp[3] = (char)((crc >> 24) & 0xff);
    unsigned long isize = (unsigned long)(input_len & 0xffffffffUL);
    tp[4] = (char)(isize & 0xff);
    tp[5] = (char)((isize >> 8) & 0xff);
    tp[6] = (char)((isize >> 16) & 0xff);
    tp[7] = (char)((isize >> 24) & 0xff);

    size_t total = gzip_header_len + deflate_len + trailer_len;
    *output = buf;
    *output_len = total;
    return UVHTTP_OK;
}

#endif /* UVHTTP_FEATURE_COMPRESSION */

/* HTTP response header string constants */
#define HTTP_HEADER_CONNECTION_KEEPALIVE "Connection: keep-alive\r\n"
#define HTTP_HEADER_CONNECTION_CLOSE "Connection: close\r\n"

/* Function declaration */
static void uvhttp_free_write_data(uv_write_t* req, int status);

/* RFC 9110 §6.4.1: 1xx, 204, 205 and 304 responses never carry content. A
 * body on any of them desynchronises the next response on a keep-alive
 * connection (the peer skips the body by status, so the bytes are read as the
 * start of the next message). */
static int status_forbids_body(int status_code) {
    return (status_code >= 100 && status_code < 200) ||
           status_code == 204 || status_code == 205 || status_code == 304;
}

/* Content-Length is forbidden outright on 1xx and 204 (RFC 9110 §8.6); 304
 * may legally carry one describing the selected representation. */
static int status_forbids_content_length(int status_code) {
    return (status_code >= 100 && status_code < 200) || status_code == 204;
}

static const char* get_status_text(int status_code) {
    switch (status_code) {
    case UVHTTP_STATUS_CONTINUE:
        return "Continue";
    case 102: /* Processing - WebDAV */
        return "Processing";
    case 103: /* Early Hints */
        return "Early Hints";
    case UVHTTP_STATUS_SWITCHING_PROTOCOLS:
        return "Switching Protocols";
    case UVHTTP_STATUS_OK:
        return "OK";
    case UVHTTP_STATUS_CREATED:
        return "Created";
    case UVHTTP_STATUS_ACCEPTED:
        return "Accepted";
    case 203: /* Non-Authoritative Information */
        return "Non-Authoritative Information";
    case UVHTTP_STATUS_NO_CONTENT:
        return "No Content";
    case 205: /* Reset Content - no UVHTTP constant */
        return "Reset Content";
    case 206: /* Partial Content - static byte ranges */
        return "Partial Content";
    case 207: /* Multi-Status - WebDAV */
        return "Multi-Status";
    case 208: /* Already Reported - WebDAV */
        return "Already Reported";
    case 226: /* IM Used */
        return "IM Used";
    case 300: /* Multiple Choices */
        return "Multiple Choices";
    case 301: /* Moved Permanently */
        return "Moved Permanently";
    case 302: /* Found - examples/redirect handlers */
        return "Found";
    case 303: /* See Other */
        return "See Other";
    case 304: /* No UVHTTP_STATUS_NOT_MODIFIED constant; static conditional
                  responses use the literal code. */
        return "Not Modified";
    case 305: /* Use Proxy */
        return "Use Proxy";
    case 307: /* Temporary Redirect */
        return "Temporary Redirect";
    case 308: /* Permanent Redirect */
        return "Permanent Redirect";
    case UVHTTP_STATUS_BAD_REQUEST:
        return "Bad Request";
    case UVHTTP_STATUS_UNAUTHORIZED:
        return "Unauthorized";
    case 402: /* Payment Required */
        return "Payment Required";
    case UVHTTP_STATUS_FORBIDDEN:
        return "Forbidden";
    case UVHTTP_STATUS_NOT_FOUND:
        return "Not Found";
    case UVHTTP_STATUS_METHOD_NOT_ALLOWED:
        return "Method Not Allowed";
    case 406: /* Not Acceptable */
        return "Not Acceptable";
    case 407: /* Proxy Authentication Required */
        return "Proxy Authentication Required";
    case 408: /* Request Timeout */
        return "Request Timeout";
    case 409: /* Conflict */
        return "Conflict";
    case 410: /* Gone */
        return "Gone";
    case 411: /* Length Required */
        return "Length Required";
    case 412: /* Precondition Failed */
        return "Precondition Failed";
    case UVHTTP_STATUS_REQUEST_ENTITY_TOO_LARGE:
        return "Payload Too Large";
    case 414: /* URI Too Long - static path length */
        return "URI Too Long";
    case 415: /* Unsupported Media Type */
        return "Unsupported Media Type";
    case 416: /* Range Not Satisfiable - static byte ranges */
        return "Range Not Satisfiable";
    case 417: /* Expectation Failed */
        return "Expectation Failed";
    case 421: /* Misdirected Request */
        return "Misdirected Request";
    case 422: /* Unprocessable Content */
        return "Unprocessable Content";
    case 423: /* Locked - WebDAV */
        return "Locked";
    case 424: /* Failed Dependency - WebDAV */
        return "Failed Dependency";
    case 425: /* Too Early */
        return "Too Early";
    case 426: /* Upgrade Required */
        return "Upgrade Required";
    case 428: /* Precondition Required */
        return "Precondition Required";
    case 429: /* Too Many Requests - application filters */
        return "Too Many Requests";
    case 431: /* Request Header Fields Too Large - parser limits */
        return "Request Header Fields Too Large";
    case 451: /* Unavailable For Legal Reasons */
        return "Unavailable For Legal Reasons";
    case UVHTTP_STATUS_INTERNAL_ERROR:
        return "Internal Server Error";
    case UVHTTP_STATUS_NOT_IMPLEMENTED:
        return "Not Implemented";
    case UVHTTP_STATUS_BAD_GATEWAY:
        return "Bad Gateway";
    case UVHTTP_STATUS_SERVICE_UNAVAILABLE:
        return "Service Unavailable";
    case 504: /* Gateway Timeout */
        return "Gateway Timeout";
    case 505: /* HTTP Version Not Supported */
        return "HTTP Version Not Supported";
    case 506: /* Variant Also Negotiates */
        return "Variant Also Negotiates";
    case 507: /* Insufficient Storage - WebDAV */
        return "Insufficient Storage";
    case 508: /* Loop Detected - WebDAV */
        return "Loop Detected";
    case 510: /* Not Extended */
        return "Not Extended";
    case 511: /* Network Authentication Required */
        return "Network Authentication Required";
    default:
        return "Unknown";
    }
}

// auxiliary function: check if string contains control characters (including
// newline)
static int contains_control_chars(const char* str) {
    if (!str)
        return 0;

    for (const char* p = str; *p; p++) {
        unsigned char c = (unsigned char)*p;
        // check if contains control characters (0-31) but exclude tab (9) and
        // space (32)
        if (c < UVHTTP_SPACE_CHARACTER && c != UVHTTP_TAB_CHARACTER) {
            return 1;  // containcontrolcharacter
        }
        // clear check carriage return and newline, prevent HTTP response
        // splitting attack
        if (c == UVHTTP_CARRIAGE_RETURN || c == UVHTTP_LINE_FEED) {
            return 1;  // HTTP response splitting attempt
        }
        // checkdeletecharacter
        if (c == UVHTTP_DELETE_CHARACTER) {
            return 1;  // containdeletecharacter
        }
    }
    return 0;
}

/* Append helpers for header building.
 *
 * Same contract as the snprintf version they replace: *pos always advances by
 * the full length, but bytes are copied only while they fit. The caller sees
 * pos > capacity and reallocates. snprintf was ~36% of the instructions on the
 * hot path (callgrind), all of it spent parsing constant formats. */
static void append_bytes(char* buffer, size_t* pos, size_t capacity,
                         const char* data, size_t n) {
    if (*pos < capacity) {
        size_t room = capacity - *pos;
        memcpy(buffer + *pos, data, n < room ? n : room);
    }
    *pos += n;
}

static void append_str(char* buffer, size_t* pos, size_t capacity,
                       const char* s) {
    append_bytes(buffer, pos, capacity, s, strlen(s));
}

static void append_uint(char* buffer, size_t* pos, size_t capacity,
                        size_t value) {
    /* Digits are written straight into the destination, least significant
     * first from the end, so there is no temporary array for an analyzer (or
     * a reader) to prove initialized. */
    size_t n = 1;
    for (size_t v = value; v >= 10; v /= 10) {
        n++;
    }
    if (*pos < capacity) {
        size_t room = capacity - *pos;
        size_t v = value;
        for (size_t i = 0; i < n; ++i) {
            size_t idx = n - 1 - i;
            if (idx < room) {
                buffer[*pos + idx] = (char)('0' + v % 10);
            }
            v /= 10;
        }
    }
    *pos += n;
}

/* Case-insensitive substring check for a Vary field value (a comma-separated
 * list of field names). */
static int value_mentions(const char* value, const char* token) {
    size_t n = strlen(token);
    const char* p = value;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') {
            p++;
        }
        const char* start = p;
        while (*p && *p != ',') {
            p++;
        }
        const char* end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
            end--;
        }
        if ((size_t)(end - start) == n && strncasecmp(start, token, n) == 0) {
            return 1;
        }
    }
    return 0;
}

static void build_response_headers(uvhttp_response_t* response, char* buffer,
                                   size_t* length) {
    size_t pos = 0;
    size_t cap = *length;

#define UVHTTP_APPEND_STR(s) append_str(buffer, &pos, cap, (s))
#define UVHTTP_APPEND_UINT(v) append_uint(buffer, &pos, cap, (v))

    // status line
    UVHTTP_APPEND_STR(UVHTTP_VERSION_1_1 " ");
    UVHTTP_APPEND_UINT((size_t)response->status_code);
    UVHTTP_APPEND_STR(" ");
    UVHTTP_APPEND_STR(get_status_text(response->status_code));
    UVHTTP_APPEND_STR("\r\n");

    // defaultheaderscheck
    int has_content_type = 0;
    int has_content_length = 0;
    int has_connection = 0;
    int has_date = 0;
    int has_vary_ae = 0;
    int body_forbidden = status_forbids_body(response->status_code);
    int content_length_forbidden =
        status_forbids_content_length(response->status_code);

    // traverseexistingheaders
    for (size_t i = 0; i < response->header_count; i++) {
        uvhttp_header_t* header = uvhttp_response_get_header_at(response, i);
        if (!header) {
            continue;
        }

        // safe check: verify header name and value do not contain control
        // characters, prevent response splitting. set_header already rejects
        // such names, but headers[] is also written directly elsewhere, and
        // this filter is the last line before the bytes reach the wire — it
        // must cover both halves of the "%s: %s\r\n" it formats.
        if (contains_control_chars(header->name) ||
            contains_control_chars(header->value)) {
            // skip the header entirely rather than emitting a partial one
            UVHTTP_LOG_ERROR("Invalid header detected: name '%s' or its value "
                             "contains control characters\n",
                             header->name);
            continue;
        }

        /* 1xx/204 must not carry Content-Length even if the caller set one. */
        if (content_length_forbidden &&
            strcasecmp(header->name, "Content-Length") == 0) {
            continue;
        }

        /* Only the first Content-Length is emitted: two framing headers let
         * a downstream cache and a client disagree (response smuggling).
         * prepare() has already synced the first one to the body. */
        if (has_content_length &&
            strcasecmp(header->name, "Content-Length") == 0) {
            continue;
        }

        UVHTTP_APPEND_STR(header->name);
        UVHTTP_APPEND_STR(": ");
        UVHTTP_APPEND_STR(header->value);
        UVHTTP_APPEND_STR("\r\n");
        /* Length-first dispatch: the three names have distinct lengths, so
         * at most one case-insensitive compare runs per header. */
        switch (strlen(header->name)) {
        case 12:
            has_content_type |= strcasecmp(header->name, "Content-Type") == 0;
            break;
        case 14:
            has_content_length |= strcasecmp(header->name, "Content-Length") == 0;
            break;
        case 10:
            has_connection |= strcasecmp(header->name, "Connection") == 0;
            break;
        case 4:
            if (strcasecmp(header->name, "Date") == 0) {
                has_date = 1;
            } else if (strcasecmp(header->name, "Vary") == 0) {
                has_vary_ae |= value_mentions(header->value, "Accept-Encoding");
            }
            break;
        default:
            break;
        }
    }

    // adddefaultContent-Type
    if (!has_content_type) {
        UVHTTP_APPEND_STR("Content-Type: text/plain\r\n");
    }

    // HTTP/1.1 requirement: must have Content-Length or use chunked encoding
    // here we always add Content-Length to ensure protocol compliance.
    // 1xx/204/304 never carry one (RFC 9110 §8.6); 205 must advertise an
    // empty body since it suppresses content as well.
    if (!has_content_length) {
        if (response->status_code == 205) {
            UVHTTP_APPEND_STR("Content-Length: 0\r\n");
        } else if (!body_forbidden) {
            UVHTTP_APPEND_STR("Content-Length: ");
            if (response->body && response->body_length > 0) {
                UVHTTP_APPEND_UINT(response->body_length);
            } else {
                UVHTTP_APPEND_STR("0");
            }
            UVHTTP_APPEND_STR("\r\n");
        }
    }

    /* RFC 9110 §6.6.1: an origin server must date every response except
     * 1xx. IMF-fixdate is the preferred format (§5.6.7). */
    if (!has_date && !(response->status_code >= 100 &&
                       response->status_code < 200)) {
        time_t now = time(NULL);
        struct tm tm_buf;
        char date[64];
        if (now != (time_t)-1 && gmtime_r(&now, &tm_buf) &&
            strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S GMT",
                     &tm_buf) > 0) {
            UVHTTP_APPEND_STR("Date: ");
            UVHTTP_APPEND_STR(date);
            UVHTTP_APPEND_STR("\r\n");
        }
    }

    /* Compression is negotiated with Accept-Encoding (RFC 9110 §12.5.3), so
     * a response that could be compressed must tell caches to key on it. */
#if UVHTTP_FEATURE_COMPRESSION
    if (response->compress && !has_vary_ae) {
        UVHTTP_APPEND_STR("Vary: Accept-Encoding\r\n");
    }
#endif

    // HTTP/1.1 optimization: set Connection header based on keep-alive
    if (!has_connection) {
        if (response->keepalive) {
            UVHTTP_APPEND_STR(HTTP_HEADER_CONNECTION_KEEPALIVE);
            UVHTTP_APPEND_STR("Keep-Alive: timeout=");
            UVHTTP_APPEND_UINT((size_t)UVHTTP_DEFAULT_KEEP_ALIVE_TIMEOUT);
            UVHTTP_APPEND_STR(", max=");
            UVHTTP_APPEND_UINT((size_t)UVHTTP_DEFAULT_KEEP_ALIVE_MAX);
            UVHTTP_APPEND_STR("\r\n");
        } else {
            UVHTTP_APPEND_STR(HTTP_HEADER_CONNECTION_CLOSE);
        }
    }

    // endheaders
    UVHTTP_APPEND_STR("\r\n");

    *length = pos;

#undef UVHTTP_APPEND_STR
#undef UVHTTP_APPEND_UINT
}

uvhttp_error_t uvhttp_response_init(uvhttp_response_t* response, void* client) {
    if (!response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Zero before validating: a failed init must still leave an object that
     * uvhttp_response_cleanup can safely see (it frees body/headers_extra).
     * Returning early left the caller's stack garbage in place and cleanup
     * double-freed it under LTO. */
    memset(response, 0, sizeof(uvhttp_response_t));

    if (!client) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // HTTP/1.1optimize: setdefaultvalue
    response->keepalive = 1;  // HTTP/1.1defaultkeepconnection
    response->status_code = UVHTTP_STATUS_OK;
    response->sent = 0;      // not sent
    response->finished = 0;  // not complete
    /* No Accept-Encoding seen yet: keep the historical behaviour of
     * compressing when the application opts in. on_message_complete narrows
     * this to 0 when the peer explicitly refuses gzip. */
    response->accept_gzip = 1;
    response->headers_capacity =
        UVHTTP_INLINE_HEADERS_CAPACITY; /* initial capacity: 32 inline headers
                                         */

    response->client = client;

    return UVHTTP_OK;
}

void uvhttp_response_cleanup(uvhttp_response_t* response) {
    if (!response) {
        return;
    }

    if (response->body) {
        uvhttp_free(response->body);
        response->body = NULL;
    }

    if (response->headers_extra) {
        uvhttp_free(response->headers_extra);
        response->headers_extra = NULL;
    }

    response->body_length = 0;
}

uvhttp_error_t uvhttp_response_set_status(uvhttp_response_t* response,
                                          int status_code) {
    if (!response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // verify status code range
    if (status_code < UVHTTP_STATUS_MIN_CONTINUE ||
        status_code > UVHTTP_STATUS_MAX) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    response->status_code = status_code;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_response_set_header(uvhttp_response_t* response,
                                          const char* name, const char* value) {
    if (!response || !name || !value) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // verify header name and value
    if (uvhttp_validate_header_name(name) == 0 ||
        uvhttp_validate_header_value_safe(value) == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // additional verification: check if header value contains control
    // characters, prevent response splitting
    if (contains_control_chars(value)) {
        UVHTTP_LOG_ERROR(
            "Invalid header value '%s': contains control characters\n", value);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* check if need to expand capacity */
    if (response->header_count >= response->headers_capacity) {
        /* calculate new capacity (maximum UVHTTP_MAX_HEADERS) */
        size_t new_capacity = response->headers_capacity * 2;
        if (new_capacity == 0) {
            new_capacity =
                UVHTTP_INLINE_HEADERS_CAPACITY; /* initial capacity */
        }
        if (new_capacity > UVHTTP_MAX_HEADERS) {
            new_capacity = UVHTTP_MAX_HEADERS;
        }

        /* if new capacity equals current capacity, it means maximum value
         * reached */
        if (new_capacity == response->headers_capacity) {
            return UVHTTP_ERROR_OUT_OF_MEMORY; /* full */
        }

        /* allocate or reallocate dynamic array */
        size_t old_extra_count =
            (response->headers_capacity > UVHTTP_INLINE_HEADERS_CAPACITY)
                ? response->headers_capacity - UVHTTP_INLINE_HEADERS_CAPACITY
                : 0;
        size_t new_extra_count = new_capacity - UVHTTP_INLINE_HEADERS_CAPACITY;

        uvhttp_header_t* new_extra;
        if (old_extra_count == 0) {
            /* first allocation, use malloc */
            new_extra = uvhttp_alloc(new_extra_count * sizeof(uvhttp_header_t));
            /* Free any leftover old headers_extra: when headers_capacity is
             * exactly UVHTTP_INLINE_HEADERS_CAPACITY (e.g. an earlier first
             * expansion from capacity 0 allocated a zero-sized placeholder),
             * old_extra_count is 0 and this branch runs; overwriting the old
             * pointer without freeing it would leak. */
            if (response->headers_extra) {
                uvhttp_free(response->headers_extra);
            }
        } else {
            /* reallocate, use realloc */
            new_extra =
                uvhttp_realloc(response->headers_extra,
                               new_extra_count * sizeof(uvhttp_header_t));
        }

        if (!new_extra) {
            return UVHTTP_ERROR_OUT_OF_MEMORY; /* memoryallocatefailure */
        }

        /* if first allocation, zero out newly allocated memory */
        if (old_extra_count == 0) {
            memset(new_extra, 0, new_extra_count * sizeof(uvhttp_header_t));
        }

        response->headers_extra = new_extra;
        response->headers_capacity = new_capacity;
    }

    /* get header pointer */
    uvhttp_header_t* header;
    if (response->header_count < UVHTTP_INLINE_HEADERS_CAPACITY) {
        header = &response->headers[response->header_count];
    } else {
        if (!response->headers_extra) {
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }
        header = &response->headers_extra[response->header_count -
                                          UVHTTP_INLINE_HEADERS_CAPACITY];
    }

    /* Reject values that do not fit instead of truncating them (a truncated
     * Content-Security-Policy or Set-Cookie is worse than an error), and copy
     * with the real destination sizes. UVHTTP_MAX_HEADER_VALUE_SIZE (4096)
     * exceeds the field size (UVHTTP_HEADER_VALUE_BUFFER_SIZE, 2048); using
     * it as the copy bound overflowed the last inline header by up to 2KB. */
    if (strlen(name) >= sizeof(header->name) ||
        strlen(value) >= sizeof(header->value)) {
        UVHTTP_LOG_ERROR("Header name or value too long\n");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (uvhttp_safe_strcpy(header->name, sizeof(header->name), name) != 0 ||
        uvhttp_safe_strcpy(header->value, sizeof(header->value), value) != 0) {
        UVHTTP_LOG_ERROR("Failed to copy header\n");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    response->header_count++;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_response_set_body(uvhttp_response_t* response,
                                        const char* body, size_t length) {
    if (!response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (!body) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (length == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    // check length limit - simplified version uses 1MB limit
    if (length > UVHTTP_MAX_BODY_SIZE) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Atomic replace: allocate the new body FIRST, then drop the old one.
     *
     * The previous order (free old -> alloc new) lost the old body whenever
     * the allocation failed: the caller got UVHTTP_ERROR_OUT_OF_MEMORY and
     * a response with body=NULL, so a retry had nothing to fall back on.
     * set_header already had this property for free because uvhttp_realloc
     * keeps the old block when it fails; set_body allocates a fresh block,
     * so it has to buy the atomicity explicitly. */
    char* new_body = uvhttp_alloc(length);
    if (!new_body) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    memcpy(new_body, body, length);

    /* Only now is the old body expendable. */
    uvhttp_free(response->body);
    response->body = new_body;
    response->body_length = length;

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_send_response_data(uvhttp_response_t* response,
                                         const char* data, size_t length) {
    if (!response || !data || length == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* check integer overflow */

    if (length > SIZE_MAX - sizeof(uvhttp_write_data_t)) {

        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    /* optimization: merge write_data and data buffer into one allocation,
     * reduce memory fragmentation */

    size_t total_size = sizeof(uvhttp_write_data_t) + length;

    uvhttp_write_data_t* write_data = uvhttp_alloc(total_size);

    if (!write_data) {

        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    /* use flexible array member, automatically handle memory alignment */

    memcpy(write_data->data, data, length);

    write_data->length = length;

    write_data->response = response;

    uv_buf_t buf = uv_buf_init(write_data->data, write_data->length);

    write_data->write_req.data = write_data;

    int result = uv_write(&write_data->write_req,
                          (uv_stream_t*)response->client, &buf, 1,

                          (uv_write_cb)uvhttp_free_write_data);

    if (result < 0) {

        /* fix memory leak: only need to release entire struct, no need to
         * separately release data */

        uvhttp_free(write_data);

        return UVHTTP_ERROR_RESPONSE_SEND;
    }

    return UVHTTP_OK;
}

/* single-thread safe write complete callback
 * executed in libuv event loop thread, safely release write related resources
 * single-thread advantage: no locks needed, resource release order is
 * predictable
 */
/* Shared post-write handling: close the connection when the response asked
 * for it, otherwise restart the HTTP read for the next keep-alive request.
 * Called from every write-completion callback after the write resources have
 * been released. The connection (and with it response->body, when the write
 * referenced it) outlives the write callback: restart_read/free_resources only
 * run after the write has fully completed, so referencing response-owned
 * memory from a uv_buf_t for the duration of uv_write is safe. */
static void uvhttp_response_after_write(uvhttp_response_t* response) {
    if (!response) {
        return;
    }
    uv_stream_t* client = (uv_stream_t*)response->client;
    if (!client) {
        return;
    }
    uvhttp_connection_t* conn = (uvhttp_connection_t*)client->data;
    if (!conn) {
        return;
    }
    if (!response->keepalive) {
        /* closeconnection */
        uvhttp_connection_close(conn);
    }
#if UVHTTP_FEATURE_WEBSOCKET
    else if (!conn->is_websocket) {
#else
    else {
#endif
        /* keep-alive connection, restart read to receive next
         * request (skip for websocket: its read callback was
         * already set up by switch_to_websocket; restarting
         * HTTP read here would override it) */
        if (conn->read_paused) {
            /* A paused read must be resumed without resetting parser state;
             * apply_backpressure decides from the now-drained queue. */
            uvhttp_connection_apply_backpressure(
                conn,
                uv_stream_get_write_queue_size(conn->stream));
        } else {
            uvhttp_connection_schedule_restart_read(conn);
        }
    }
}

/* A failed uv_write has no synchronous caller left to report to: report it
 * through the server's observer seam so an embedder can count/log it. This
 * only observes — it never changes the release/close decisions below. */
static void uvhttp_report_write_error(uvhttp_response_t* response,
                                      int status) {
    if (status >= 0 || !response || !response->client ||
        !response->client->data) {
        return;
    }
    uvhttp_connection_t* conn =
        (uvhttp_connection_t*)response->client->data;
    if (!conn->server || !conn->server->error_callback) {
        return;
    }
    conn->server->error_callback(conn->server, UVHTTP_ERROR_RESPONSE_SEND, conn,
                                 conn->server->error_callback_user_data);
}

/* single-thread safe write complete callback
 * executed in libuv event loop thread, safely release write related resources
 * single-thread advantage: no locks needed, resource release order is
 * predictable
 */
static void uvhttp_free_write_data(uv_write_t* req, int status) {
    uvhttp_write_data_t* write_data = (uvhttp_write_data_t*)req->data;
    if (write_data) {
        uvhttp_report_write_error(write_data->response, status);
        uvhttp_response_after_write(write_data->response);
        /* release write_data (data buffer is part of struct, no need to
         * separately release) */
        uvhttp_free(write_data);
    }
}

/* ============ pure function: build response data ============ */
/* pure function: build HTTP response data, no side effects, easy to test
 * response: response object
 * out_data: output parameter, return built response data
 * out_length: outputparameter, returnresponsedatalength
 * return: UVHTTP_OK success, other values indicate error
 *
 * note: caller is responsible for releasing returned *out_data memory
 */

/* Prepare a response for transmission: apply optional compression and build
 * the header block.
 *
 * On success:
 *   *out_headers / *out_headers_len  heap buffer holding the header block
 *                                    (caller frees with uvhttp_free)
 *   *out_body / *out_body_len        body bytes to send; points into
 *                                    response->body, the gzip cache, or into
 *                                    *out_owned
 *   *out_owned                       non-NULL only when a freshly compressed
 *                                    buffer was produced; the caller must
 *                                    free it once the buffer is no longer
 *                                    referenced (after uv_write completes)
 *
 * response->body_length is restored to its original value on every path.
 */
/* A caller-set Content-Length that disagrees with the bytes actually queued
 * desynchronises keep-alive framing: the peer reads the declared count and
 * mistakes the rest for the next response. The framework owns framing, so
 * rewrite the header to the real length whenever a body is present (a
 * body-less response such as sendfile keeps the caller's value). Compression
 * rewrites it again to the compressed size. */
static void uvhttp_response_sync_content_length(uvhttp_response_t* response,
                                                size_t new_len) {
    for (size_t i = 0; i < response->header_count; i++) {
        uvhttp_header_t* h = uvhttp_response_get_header_at(response, i);
        if (h && strcasecmp(h->name, "Content-Length") == 0) {
            snprintf(h->value, sizeof(h->value), "%zu", new_len);
            return;
        }
    }
}

static uvhttp_error_t uvhttp_response_prepare_wire(
    uvhttp_response_t* response, char** out_headers, size_t* out_headers_len,
    const char** out_body, size_t* out_body_len, char** out_owned) {
    *out_headers = NULL;
    *out_headers_len = 0;
    *out_body = NULL;
    *out_body_len = 0;
    *out_owned = NULL;

    /* Framing comes before compression: fix a caller-set Content-Length that
     * does not match the queued body, then let compression update it again. */
    if (response->body) {
        uvhttp_response_sync_content_length(response, response->body_length);
    }

    /* ========== Step 1: Compress body first (before building headers)
     * ========== */
    const char* body_to_send = response->body;
    size_t body_length = response->body_length;
    size_t original_body_length =
        response->body_length;    /* save for restoration */
    char* compressed_body = NULL; /* track for cleanup */

#if UVHTTP_FEATURE_COMPRESSION
    /* Zero-overhead check: the compiler removes this branch entirely */
    if (response->compress && response->accept_gzip && response->body &&
        !status_forbids_body(response->status_code) &&
        response->body_length >= (size_t)response->compress_threshold) {

        /* Check the gzip LRU cache first: identical body content is compressed
         * once */
        size_t cached_len = 0;
        const char* cached = NULL;
        if (response->gzip_cache) {
            cached = uvhttp_gzip_cache_find(
                (uvhttp_gzip_cache_t*)response->gzip_cache,
                uvhttp_hash_default(response->body, response->body_length),
                response->body_length, &cached_len);
        }

        if (cached) {
            /* Cache hit: use the cached compressed result only when the
             * Content-Encoding header can be recorded. With a full header
             * array it would send gzip bytes the peer cannot identify.
             * (send cleanup only frees compressed_body, so cached is safe) */
            response->body_length = cached_len;
            if (uvhttp_response_set_header(response, "Content-Encoding",
                                           "gzip") == UVHTTP_OK) {
                body_to_send = cached;
                body_length = cached_len;
                uvhttp_response_sync_content_length(response, cached_len);
                UVHTTP_LOG_DEBUG(
                    "Response compressed (cache hit): %zu -> %zu bytes\n",
                    original_body_length, cached_len);
            } else {
                response->body_length = original_body_length;
            }
        } else {
            /* Try compressing the body */
            size_t compressed_len = 0;

            uvhttp_error_t compress_result =
                uvhttp_compress_gzip(response->body, response->body_length,
                                     &compressed_body, &compressed_len);

            /* If compression succeeded and helped (smaller output), use it */
            if (compress_result == UVHTTP_OK && compressed_body &&
                compressed_len < response->body_length &&
                /* The header must be recordable: without it the peer reads
                 * gzip bytes as identity (corrupt response). A full header
                 * array falls back to sending the original body. */
                uvhttp_response_set_header(response, "Content-Encoding",
                                           "gzip") == UVHTTP_OK) {

                body_to_send = compressed_body;
                body_length = compressed_len;

                /* Temporarily update response->body_length so
                 * build_response_headers uses the compressed size */
                response->body_length = compressed_len;

                uvhttp_response_sync_content_length(response, compressed_len);
                /* Cache the compressed result (copied internally, so it is
                 * unaffected by response free) */
                if (response->gzip_cache) {
                    uvhttp_gzip_cache_put(
                        (uvhttp_gzip_cache_t*)response->gzip_cache,
                        uvhttp_hash_default(response->body,
                                            original_body_length),
                        original_body_length, compressed_body, compressed_len);
                }

                UVHTTP_LOG_DEBUG(
                    "Response compressed: %zu -> %zu bytes (%.1f%% "
                    "reduction)\n",
                    original_body_length, compressed_len,
                    (1.0 - (double)compressed_len / original_body_length) *
                        100);
            } else {
                /* Compression failed or did not help; use the original data */
                if (compressed_body) {
                    uvhttp_free(compressed_body);
                    compressed_body = NULL;
                }
            }
        }
    }
#endif /* UVHTTP_FEATURE_COMPRESSION */

    /* ========== Step 2: Build headers (after compression, so Content-Length is
     * correct) ========== */
    /* optimization: increase initial buffer size, reduce reallocation */
    size_t headers_size =
        UVHTTP_INITIAL_BUFFER_SIZE * 2; /* increase from 512 to 1024 */
    char* headers_buffer = uvhttp_alloc(headers_size);
    if (!headers_buffer) {
        if (compressed_body) {
            uvhttp_free(compressed_body);
        }
        /* Restore the original body_length */
        response->body_length = original_body_length;
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    size_t headers_length = headers_size;
    build_response_headers(response, headers_buffer, &headers_length);

    /* Restore the original body_length */
    response->body_length = original_body_length;

    /* check if buffer is too small, if so reallocate larger buffer */
    if (headers_length >= headers_size) {
        uvhttp_free(headers_buffer);
        headers_size =
            headers_length +
            UVHTTP_RESPONSE_HEADER_SAFETY_MARGIN; /* add safety margin */
        headers_buffer = uvhttp_alloc(headers_size);
        if (!headers_buffer) {
            if (compressed_body) {
                uvhttp_free(compressed_body);
            }
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }
        headers_length = headers_size;
        build_response_headers(response, headers_buffer, &headers_length);
    }

    *out_headers = headers_buffer;
    *out_headers_len = headers_length;
    /* RFC 7231 §4.3.2: a HEAD response carries the same headers (including
     * Content-Length) as the GET would, but no body bytes. Suppress here so
     * both the copy and the zero-copy send paths share the rule. The same
     * applies to 1xx/204/205/304, which never carry content. */
    if (response->head_request ||
        status_forbids_body(response->status_code)) {
        body_to_send = NULL;
        body_length = 0;
    }
    *out_body = body_to_send;
    *out_body_len = body_length;
    *out_owned = compressed_body;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_response_build_data(uvhttp_response_t* response,
                                          char** out_data, size_t* out_length) {
    if (!response || !out_data || !out_length) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* duplicate send check */
    if (response->sent) {
        *out_data = NULL;
        *out_length = 0;
        return UVHTTP_OK;
    }

    /* build headers and resolve the body to send (compression applied inside)
     */
    char* headers_buffer = NULL;
    size_t headers_length = 0;
    const char* body_to_send = NULL;
    size_t body_length = 0;
    char* compressed_body = NULL;
    uvhttp_error_t err =
        uvhttp_response_prepare_wire(response, &headers_buffer, &headers_length,
                                &body_to_send, &body_length, &compressed_body);
    if (err != UVHTTP_OK) {
        return err;
    }

    /* ========== Step 3: Calculate total size and allocate response data
     * ========== */
    size_t total_size = headers_length + body_length;

    /* allocate complete response data */
    char* response_data =
        uvhttp_alloc(total_size + 1); /* +1 for null terminator */
    if (!response_data) {
        uvhttp_free(headers_buffer);
        if (compressed_body) {
            uvhttp_free(compressed_body);
        }
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    /* copyheaders */
    memcpy(response_data, headers_buffer, headers_length);

    /* copybody */
    if (body_to_send && body_length > 0) {
        memcpy(response_data + headers_length, body_to_send, body_length);
    }

    /* Free the temporary compression buffer */
    if (compressed_body) {
        uvhttp_free(compressed_body);
    }

    /* ensure null-terminated (although HTTP does not need it, but for safety)
     */
    response_data[total_size] = '\0';

    /* immediately release headers_buffer, no longer needed */
    uvhttp_free(headers_buffer);

    *out_data = response_data;
    *out_length = total_size;

    return UVHTTP_OK;
}

/* ============ side-effect function: send raw data ============ */
/* side-effect function: send raw data, contains network I/O
 * data: data to send
 * length: data length
 * client: client connection
 * response: response object (used for callback processing)
 * return: UVHTTP_OK success, other values indicate error
 */
uvhttp_error_t uvhttp_response_send_raw(const char* data, size_t length,
                                        void* client,
                                        uvhttp_response_t* response) {
    if (!data || length == 0 || !client) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* check integer overflow */
    if (length > SIZE_MAX - sizeof(uvhttp_write_data_t)) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    /* create write data structure */
    size_t total_size = sizeof(uvhttp_write_data_t) + length -
                        1; /* -1 because data already has 1 byte */

    uvhttp_write_data_t* write_data = uvhttp_alloc(total_size);
    if (!write_data) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    /* copy data to data array */
    memcpy(write_data->data, data, length);
    write_data->length = length;
    write_data->response = response;

    /* initializewrite_req */
    memset(&write_data->write_req, 0, sizeof(uv_write_t));
    write_data->write_req.data = write_data;

    uv_buf_t buf = uv_buf_init(write_data->data, write_data->length);

    uv_stream_t* stream = (uv_stream_t*)client;

    /* check if stream is valid: HTTP can run over TCP or a Unix-domain pipe */
    if (stream->type != UV_TCP && stream->type != UV_NAMED_PIPE) {
        uvhttp_free(write_data);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* check stream's loop pointer */
    if (!stream->loop) {
        uvhttp_free(write_data);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* For TLS connections, encrypt data before sending. client is void* in
     * the public API: only treat stream->data as a connection when the stream
     * IS that connection's own handle. An embedder's uv_tcp_t with its own
     * data pointer must not be read as a uvhttp_connection_t (OOB read). */
    uvhttp_connection_t* conn = NULL;
    uvhttp_connection_t* candidate = (uvhttp_connection_t*)stream->data;
    if (candidate && (uv_stream_t*)&candidate->tcp_handle == stream) {
        conn = candidate;
    }
    if (conn && conn->tls_enabled && conn->ssl) {
        /* Encrypt data using TLS write */
        uvhttp_error_t tls_result =
            uvhttp_connection_tls_write(conn, data, length);
        if (tls_result != UVHTTP_OK) {
            UVHTTP_LOG_ERROR("TLS write failed: %d\n", tls_result);
            uvhttp_free(write_data);
            return tls_result;
        }
        /* TLS writes are synchronous (mbedtls_ssl_write + uv_try_write), so
         * the uv_write completion callback (uvhttp_free_write_data) that
         * normally schedules restart_read for keep-alive never fires.
         * Schedule it here or the llhttp parser stays at the completed state
         * and the next request on this connection is never parsed. */
        if (response) {
            if (!response->keepalive) {
                uvhttp_connection_close(conn);
            }
#if UVHTTP_FEATURE_WEBSOCKET
            else if (!conn->is_websocket && response->status_code != 101) {
#else
            else {
#endif
                /* 101 = WebSocket upgrade: the handshake path calls
                 * uvhttp_connection_switch_to_websocket which starts the WS
                 * read callback; scheduling restart_read here would let the
                 * idle callback restart plain HTTP reads and override it. */
                uvhttp_connection_schedule_restart_read(conn);
            }
        }
        /* TLS write succeeded, data was sent through mbedtls_bio_send callback
         */
        uvhttp_free(write_data);
        return UVHTTP_OK;
    }

    /* For non-TLS connections, send data directly */
    int result = uv_write((uv_write_t*)write_data, stream, &buf, 1,
                          (uv_write_cb)uvhttp_free_write_data);

    if (result < 0) {
        /* write failure, immediately clean resources */
        uvhttp_free(write_data);
        return UVHTTP_ERROR_RESPONSE_SEND;
    }

    return UVHTTP_OK;
}

/* ============ responsesendfunction ============ */
/* single-threaded event-driven HTTP response send
 * ensure HTTP response format is correct
 *
 * this function combines data building and actual sending
 */

/* Zero-copy write context: owns the (small) header block and, when
 * compression produced a fresh buffer, the compressed body. The body uv_buf
 * points directly at response->body when no compression was applied, so the
 * 100KB-scale body is never copied nor re-allocated on the send path.
 *
 * Lifetime: response->body is freed only by restart_read / free_resources,
 * both of which run strictly after this write completes (the write callback
 * schedules restart_read, and uv_close cancels pending writes before the
 * close callbacks run). The header block and owned compressed buffer are
 * freed here in the completion callback. */
typedef struct {
    uv_write_t req;
    uvhttp_response_t* response;
    char* headers;    /* heap buffer with the header block (freed here) */
    char* owned_body; /* compressed buffer produced by prepare (freed here) */
    uv_buf_t
        bufs[2]; /* [0] headers, [1] body (may point into response->body) */
} uvhttp_resp_write_t;

/* write completion callback for the zero-copy send path */
static void uvhttp_resp_write_done(uv_write_t* req, int status) {
    uvhttp_resp_write_t* w = (uvhttp_resp_write_t*)req->data;
    uvhttp_response_t* response = w->response;
    uvhttp_report_write_error(response, status);
    if (w->owned_body) {
        uvhttp_free(w->owned_body);
    }
    if (w->headers) {
        uvhttp_free(w->headers);
    }
    uvhttp_free(w);
    uvhttp_response_after_write(response);
}

/* Send the response with a single uv_write over [header, body] (writev), so
 * the body is referenced in place instead of being concatenated and copied.
 * Only the small header block and write context are heap-allocated. */
static uvhttp_error_t uvhttp_response_send_zerocopy(
    uvhttp_response_t* response) {
    char* headers = NULL;
    size_t headers_len = 0;
    const char* body = NULL;
    size_t body_len = 0;
    char* owned = NULL;
    uvhttp_error_t err = uvhttp_response_prepare_wire(
        response, &headers, &headers_len, &body, &body_len, &owned);
    if (err != UVHTTP_OK) {
        return err;
    }

    uvhttp_resp_write_t* w = uvhttp_alloc(sizeof(*w));
    if (!w) {
        uvhttp_free(headers);
        if (owned) {
            uvhttp_free(owned);
        }
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    w->response = response;
    w->headers = headers;
    w->owned_body = owned;
    w->bufs[0] = uv_buf_init(headers, headers_len);
    w->bufs[1] = uv_buf_init((char*)body, body_len);
    memset(&w->req, 0, sizeof(w->req));
    w->req.data = w;

    /* mark response as sent (write is queued or the connection is broken) */
    response->sent = 1;

    int result =
        uv_write(&w->req, (uv_stream_t*)response->client, w->bufs,
                 (body && body_len > 0) ? 2 : 1, uvhttp_resp_write_done);
    if (result < 0) {
        if (w->owned_body) {
            uvhttp_free(w->owned_body);
        }
        if (w->headers) {
            uvhttp_free(w->headers);
        }
        uvhttp_free(w);
        return UVHTTP_ERROR_RESPONSE_SEND;
    }
    return UVHTTP_OK;
}

/* Copy-based send: builds the full response (headers + body) into one
 * contiguous buffer and hands it to uvhttp_response_send_raw. Used for TLS
 * connections (mbedtls_ssl_write consumes a single plaintext span) and for
 * clients that are not a real uvhttp_connection TCP stream; send_raw performs
 * its own client/stream validation and returns the same error codes as before
 * the zero-copy optimization. */
static uvhttp_error_t uvhttp_response_send_copy(uvhttp_response_t* response) {
    /* call pure function build response data */
    char* response_data = NULL;
    size_t response_length = 0;
    uvhttp_error_t err =
        uvhttp_response_build_data(response, &response_data, &response_length);
    if (err != UVHTTP_OK) {
        return err;
    }

    /* mark response as sent */
    response->sent = 1;

    /* call side-effect function send data */
    err = uvhttp_response_send_raw(response_data, response_length,
                                   response->client, response);

    /* release memory allocated by pure function */
    uvhttp_free(response_data);

    if (err == UVHTTP_OK) {
        response->finished = 1;
    }
    return err;
}

uvhttp_error_t uvhttp_response_send(uvhttp_response_t* response) {
    if (!response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* single-thread safe duplicate send check */
    if (response->sent) {
        return UVHTTP_OK;
    }

    /* Only a real uvhttp_connection TCP stream with a body worth splitting
     * takes the zero-copy writev path. Anything else (NULL client, a handle
     * without a connection, a client that is not the connection's own
     * tcp_handle, TLS, or a body below UVHTTP_ZEROCOPY_MIN_BODY) falls back
     * to the original build_data+send_raw route, which validates the client
     * and returns the same errors as before the optimization — never pass a
     * NULL or bogus stream to uv_write. */
    uv_stream_t* stream = (uv_stream_t*)response->client;
    int use_zerocopy = 0;
    if (stream && stream->type == UV_TCP && stream->loop &&
        response->body_length >= UVHTTP_ZEROCOPY_MIN_BODY) {
        uvhttp_connection_t* conn = (uvhttp_connection_t*)stream->data;
        if (conn && stream == (uv_stream_t*)&conn->tcp_handle) {
            /* TLS needs a contiguous plaintext buffer (mbedtls_ssl_write
             * consumes a single span), so the copy path is kept for
             * encrypted connections. */
            use_zerocopy = !(conn->tls_enabled && conn->ssl);
        }
    }
    if (!use_zerocopy) {
        return uvhttp_response_send_copy(response);
    }

    /* non-TLS: zero-copy writev (header buf + body buf), no body memcpy */
    uvhttp_error_t err = uvhttp_response_send_zerocopy(response);
    if (err == UVHTTP_OK) {
        response->finished = 1;
    }
    return err;
}

uvhttp_error_t uvhttp_response_prepare(
    uvhttp_response_t* response, int status_code,
    const uvhttp_header_view_t* headers, size_t header_count, const char* body,
    size_t body_length) {
    if (!response || response->sent) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (status_code < UVHTTP_STATUS_MIN_CONTINUE ||
        status_code > UVHTTP_STATUS_MAX) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if ((body == NULL) != (body_length == 0) ||
        body_length > UVHTTP_MAX_BODY_SIZE) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (header_count > 0 && !headers) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    for (size_t i = 0; i < header_count; ++i) {
        const char* name = headers[i].name;
        const char* value = headers[i].value;
        if (!name || !value || uvhttp_validate_header_name(name) == 0 ||
            uvhttp_validate_header_value_safe(value) == 0 ||
            contains_control_chars(value) ||
            strlen(name) >= UVHTTP_HEADER_NAME_BUFFER_SIZE ||
            strlen(value) >= UVHTTP_HEADER_VALUE_BUFFER_SIZE) {
            return UVHTTP_ERROR_INVALID_PARAM;
        }
    }

    int saved_status = response->status_code;
    size_t saved_header_count = response->header_count;

    uvhttp_error_t err = uvhttp_response_set_status(response, status_code);
    if (err != UVHTTP_OK) {
        return err;
    }
    for (size_t i = 0; i < header_count; ++i) {
        err = uvhttp_response_set_header(response, headers[i].name,
                                         headers[i].value);
        if (err != UVHTTP_OK) {
            response->status_code = saved_status;
            response->header_count = saved_header_count;
            return err;
        }
    }
    if (body_length > 0) {
        err = uvhttp_response_set_body(response, body, body_length);
        if (err != UVHTTP_OK) {
            response->status_code = saved_status;
            response->header_count = saved_header_count;
            return err;
        }
    }
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_respond_with_headers(
    uvhttp_response_t* response, int status_code,
    const uvhttp_header_view_t* headers, size_t header_count, const char* body,
    size_t body_length) {
    uvhttp_error_t err = uvhttp_response_prepare(
        response, status_code, headers, header_count, body, body_length);
    if (err != UVHTTP_OK) {
        return err;
    }
    return uvhttp_response_send(response);
}

uvhttp_error_t uvhttp_respond(uvhttp_response_t* response, int status_code,
                              const char* content_type, const char* body,
                              size_t body_length) {
    if (content_type) {
        uvhttp_header_view_t header = {"Content-Type", content_type};
        return uvhttp_respond_with_headers(response, status_code, &header, 1,
                                           body, body_length);
    }
    return uvhttp_respond_with_headers(response, status_code, NULL, 0, body,
                                       body_length);
}

/* ========== Compression API Implementation ========== */

#if UVHTTP_FEATURE_COMPRESSION

uvhttp_error_t uvhttp_response_set_compress(uvhttp_response_t* response,
                                            int enable) {
    if (!response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    response->compress = enable ? 1 : 0;

    /* Reset compression state */
    if (!enable) {
        response->compress_algorithm = 0;
        response->compress_threshold = 0;
    } else {
        /* Set defaults */
        if (response->compress_threshold == 0) {
            response->compress_threshold = 1024; /* default 1 KiB */
        }
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_response_set_compress_algorithm(
    uvhttp_response_t* response, int algorithm) {
    if (!response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* The algorithm can only be set while compression is enabled */
    if (!response->compress) {
        return UVHTTP_ERROR_INVALID_PARAM; /* Compression not enabled */
    }

    /* Validate the algorithm */
    if (algorithm < 0 || algorithm > 1) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    response->compress_algorithm = algorithm;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_response_set_compress_threshold(
    uvhttp_response_t* response, size_t threshold) {
    if (!response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Validate the threshold */
    if (threshold > UVHTTP_MAX_BODY_SIZE) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    response->compress_threshold = threshold;
    return UVHTTP_OK;
}

/* ========== Compression Helper Functions ========== */

/**
 * @brief File extensions that are compressible
 */
static const char* const COMPRESSIBLE_EXTENSIONS[] = {
    /* Text */
    ".html", ".htm", ".css", ".js", ".json", ".xml", ".txt", ".md",
    /* Scripts */
    ".php", ".py", ".rb", ".pl", ".sh", ".bat", ".cmd",
    /* Config */
    ".ini", ".cfg", ".conf", ".yaml", ".yml", ".toml",
    /* Data */
    ".csv", ".sql", ".log",
    /* Web */
    ".svg", ".woff", ".woff2", ".ttf", ".eot", NULL};

/**
 * @brief File extensions that are not compressible
 */
static const char* const NON_COMPRESSIBLE_EXTENSIONS[] = {
    /* Images */
    ".jpg", ".jpeg", ".png", ".gif", ".bmp", ".webp", ".ico", ".tiff", ".tif",
    /* Video */
    ".mp4", ".avi", ".mkv", ".mov", ".wmv", ".flv", ".webm", ".m4v", ".3gp",
    /* Audio */
    ".mp3", ".wav", ".ogg", ".flac", ".aac", ".m4a", ".wma",
    /* Archives */
    ".zip", ".rar", ".7z", ".tar", ".gz", ".bz2", ".xz", ".lzma", ".z",
    /* Binaries */
    ".exe", ".dll", ".so", ".dylib", ".bin", ".elf", ".o", ".a", ".lib",
    /* Office documents (already compressed) */
    ".docx", ".xlsx", ".pptx", ".pdf", NULL};

int uvhttp_should_compress_by_extension(const char* filename) {
    if (!filename || !*filename) {
        return 0;
    }

    /* Find the last dot (file extension) */
    const char* last_dot = NULL;
    const char* p = filename;
    while (*p) {
        if (*p == '.') {
            last_dot = p;
        }
        p++;
    }

    /* No extension: do not compress */
    if (!last_dot) {
        return 0;
    }

    /* Check the non-compressible list */
    for (size_t i = 0; NON_COMPRESSIBLE_EXTENSIONS[i] != NULL; i++) {
        if (strcasecmp(last_dot, NON_COMPRESSIBLE_EXTENSIONS[i]) == 0) {
            return 0;
        }
    }

    /* Check the compressible list */
    for (size_t i = 0; COMPRESSIBLE_EXTENSIONS[i] != NULL; i++) {
        if (strcasecmp(last_dot, COMPRESSIBLE_EXTENSIONS[i]) == 0) {
            return 1;
        }
    }

    /* Unknown extension: do not compress (conservative) */
    return 0;
}

int uvhttp_should_compress_by_content_type(const char* content_type) {
    if (!content_type || !*content_type) {
        return 0;
    }

    /* Types that are not compressed */
    if (strncasecmp(content_type, "image/", 6) == 0)
        return 0;
    if (strncasecmp(content_type, "video/", 6) == 0)
        return 0;
    if (strncasecmp(content_type, "audio/", 6) == 0)
        return 0;
    if (strcasecmp(content_type, "application/zip") == 0)
        return 0;
    if (strcasecmp(content_type, "application/gzip") == 0)
        return 0;
    if (strcasecmp(content_type, "application/x-gzip") == 0)
        return 0;
    if (strcasecmp(content_type, "application/x-compressed") == 0)
        return 0;
    if (strcasecmp(content_type, "application/pdf") == 0)
        return 0;
    if (strncasecmp(content_type, "application/vnd.", 16) == 0)
        return 0;

    /* Types that are compressed */
    if (strncasecmp(content_type, "text/", 5) == 0)
        return 1;
    if (strcasecmp(content_type, "application/json") == 0)
        return 1;
    if (strcasecmp(content_type, "application/xml") == 0)
        return 1;
    if (strcasecmp(content_type, "application/javascript") == 0)
        return 1;
    if (strcasecmp(content_type, "application/xhtml+xml") == 0)
        return 1;
    if (strcasecmp(content_type, "application/rss+xml") == 0)
        return 1;
    if (strcasecmp(content_type, "application/atom+xml") == 0)
        return 1;

    /* Unknown type: do not compress (conservative) */
    return 0;
}

#endif /* UVHTTP_FEATURE_COMPRESSION */

void uvhttp_response_free(uvhttp_response_t* response) {
    if (!response) {
        return;
    }
    uvhttp_response_cleanup(response);
    uvhttp_free(response);
}

/* ========== Headers operation API implement ========== */

/* get header count */
size_t uvhttp_response_get_header_count(uvhttp_response_t* response) {
    if (!response) {
        return 0;
    }
    return response->header_count;
}

/* get header at specified index (internal use) */
uvhttp_header_t* uvhttp_response_get_header_at(uvhttp_response_t* response,
                                               size_t index) {
    if (!response || index >= response->header_count) {
        return NULL;
    }

    /* check if in inline array */
    if (index < UVHTTP_INLINE_HEADERS_CAPACITY) {
        return &response->headers[index];
    }

    /* in dynamically expanded array */
    if (response->headers_extra) {
        return &response->headers_extra[index - UVHTTP_INLINE_HEADERS_CAPACITY];
    }

    return NULL;
}

/* traverse all headers */
void uvhttp_response_foreach_header(uvhttp_response_t* response,
                                    uvhttp_header_callback_t callback,
                                    void* user_data) {
    if (!response || !callback) {
        return;
    }

    for (size_t i = 0; i < response->header_count; i++) {
        uvhttp_header_t* header = uvhttp_response_get_header_at(response, i);
        if (header) {
            callback(header->name, header->value, user_data);
        }
    }
}