#include "uvhttp_request.h"

#include "uvhttp_response_internal.h"

#include "uvhttp_allocator.h"
#include "uvhttp_connection.h"
#include "uvhttp_constants.h"
#include "uvhttp_context.h"
#include "uvhttp_error_handler.h"
#include "uvhttp_features.h"
#include "uvhttp_logging.h"
#include "uvhttp_protocol_upgrade.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"
#include "uvhttp_static.h"
#include "uvhttp_utils.h"
#include "uvhttp_validation.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#if UVHTTP_FEATURE_WEBSOCKET
#    include "uvhttp_websocket.h"
#endif

/* HTTP response related string constants */

// HTTP parser callback function declarations
static int on_message_begin(llhttp_t* parser);
static int on_url(llhttp_t* parser, const char* at, size_t length);
static int on_header_field(llhttp_t* parser, const char* at, size_t length);
static int on_header_value(llhttp_t* parser, const char* at, size_t length);
static int on_headers_complete(llhttp_t* parser);
static int on_body(llhttp_t* parser, const char* at, size_t length);
static int on_message_complete(llhttp_t* parser);

/* Map llhttp's method enum (HTTP_DELETE=0, HTTP_GET=1, HTTP_HEAD=2,
 * HTTP_POST=3, ...) onto qwrt/uvhttp's uvhttp_method_t (UVHTTP_ANY=0,
 * UVHTTP_GET=1, UVHTTP_POST=2, ...). The two enums are NOT aligned, so a
 * direct cast corrupts the method (POST parsed as PUT, PATCH as DELETE,
 * DELETE as ANY). */
static uvhttp_method_t llhttp_method_to_uvhttp(llhttp_method_t m) {
    switch (m) {
    case HTTP_GET:
        return UVHTTP_GET;
    case HTTP_POST:
        return UVHTTP_POST;
    case HTTP_PUT:
        return UVHTTP_PUT;
    case HTTP_DELETE:
        return UVHTTP_DELETE;
    case HTTP_HEAD:
        return UVHTTP_HEAD;
    case HTTP_OPTIONS:
        return UVHTTP_OPTIONS;
    case HTTP_PATCH:
        return UVHTTP_PATCH;
    default:
        /* TRACE/CONNECT/COPY/LOCK/... have no uvhttp_method_t slot */
        return UVHTTP_ANY;
    }
}

static void ensure_valid_url(uvhttp_request_t* request);

/* Run a request handler and honor the documented contract: a negative return
 * with nothing sent means the handler failed silently, so the framework
 * answers 500 instead of leaving the client with an empty response and a
 * closed connection. */
static void dispatch_handler(uvhttp_request_handler_t handler,
                             uvhttp_connection_t* conn) {
    int rc = handler(conn->request, conn->response);
    if (rc < 0 && !conn->response->sent) {
        UVHTTP_LOG_ERROR("Handler for %s returned %d without sending\n",
                         conn->request->url, rc);
        uvhttp_response_set_status(conn->response,
                                   UVHTTP_STATUS_INTERNAL_ERROR);
        uvhttp_response_set_header(conn->response, UVHTTP_HEADER_CONTENT_TYPE,
                                   UVHTTP_CONTENT_TYPE_TEXT);
        uvhttp_response_set_body(conn->response, UVHTTP_MESSAGE_INTERNAL_ERROR,
                                 strlen(UVHTTP_MESSAGE_INTERNAL_ERROR));
        uvhttp_response_send(conn->response);
    }
}

uvhttp_error_t uvhttp_request_init(uvhttp_request_t* request,
                                   uv_stream_t* client) {
    if (!request) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Zero before validating: uvhttp_request_cleanup must be safe on an
     * object whose init failed (same rule as uvhttp_response_init). */
    memset(request, 0, sizeof(uvhttp_request_t));

    if (!client) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    request->client = client;
    request->method = UVHTTP_GET;   // defaultmethod
    request->headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;

    // initialize HTTP parser
    request->parser_settings = uvhttp_alloc(sizeof(llhttp_settings_t));
    if (!request->parser_settings) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    llhttp_settings_init(request->parser_settings);

    request->parser = uvhttp_alloc(sizeof(llhttp_t));
    if (!request->parser) {
        uvhttp_free(request->parser_settings);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    // setcallbackfunction
    request->parser_settings->on_message_begin = on_message_begin;
    request->parser_settings->on_url = on_url;
    request->parser_settings->on_header_field = on_header_field;
    request->parser_settings->on_header_value = on_header_value;
    request->parser_settings->on_headers_complete = on_headers_complete;
    request->parser_settings->on_body = on_body;
    request->parser_settings->on_message_complete = on_message_complete;

    llhttp_init(request->parser, HTTP_REQUEST, request->parser_settings);

    // enable lenient keep-alive pattern to correctly process data after
    // Connection: close
    llhttp_set_lenient_keep_alive(request->parser, 1);

    /* Body buffer is allocated on the first body byte (on_body): a GET with
     * no body used to reserve UVHTTP_INITIAL_BUFFER_SIZE (8 KiB by default)
     * per in-flight request for nothing. */
    request->body = NULL;
    request->body_capacity = 0;
    request->body_length = 0;

    return UVHTTP_OK;
}

void uvhttp_request_cleanup(uvhttp_request_t* request) {
    if (!request) {
        return;
    }

    /* NULL the pointer after freeing so cleanup is idempotent and can be
     * called repeatedly (e.g. a test cleans up by hand and the destructor
     * cleans up again), avoiding a double free. */
    if (request->body) {
        uvhttp_free(request->body);
        request->body = NULL;
    }
    if (request->parser) {
        uvhttp_free(request->parser);
        request->parser = NULL;
    }
    if (request->parser_settings) {
        uvhttp_free(request->parser_settings);
        request->parser_settings = NULL;
    }
    if (request->headers_extra) {
        uvhttp_free(request->headers_extra);
        request->headers_extra = NULL;
    }
}

// HTTP parser callback function implementation
static int on_message_begin(llhttp_t* parser) {

    uvhttp_connection_t* conn = (uvhttp_connection_t*)parser->data;
    if (!conn || !conn->request) {
        UVHTTP_LOG_ERROR("on_message_begin: conn or request is NULL\n");
        return -1;
    }
    /* A message started while the previous one is still being answered:
     * the client pipelined two requests in one read window. This server
     * holds a single request/response pair per connection and has no
     * response queue, so continuing would overwrite the in-flight response
     * (and can free the body its uv_write still references). Pause parsing:
     * on_read preserves the unconsumed bytes, and the idle restart after the
     * current response resets the parser and feeds them back. */
    if (conn->parsing_complete) {
        return HPE_PAUSED;
    }
    // resetparsestate
    conn->parsing_complete = 0;
    conn->content_length = 0;
    conn->body_received = 0;
    conn->request->url[0] = '\0'; /* reset URL accumulator (Fix 3) */

    return 0;
}

static int on_url(llhttp_t* parser, const char* at, size_t length) {

    uvhttp_connection_t* conn = (uvhttp_connection_t*)parser->data;
    if (!conn || !conn->request) {
        UVHTTP_LOG_ERROR("on_url: conn or request is NULL\n");
        return -1;
    }

    /* llhttp may invoke on_url multiple times for one request-target when
     * it spans TCP read boundaries — append at the accumulated offset
     * instead of overwriting from 0 (Fix 3) */
    size_t used = strlen(conn->request->url);
    if (used + length >= sizeof(conn->request->url)) {
        UVHTTP_LOG_ERROR("on_url: URL too long: %zu\n", used + length);
        conn->parse_error_status = 414; /* URI Too Long */
        return -1;
    }

    memcpy(conn->request->url + used, at, length);
    conn->request->url[used + length] = '\0';

    return 0;
}

static int on_header_field(llhttp_t* parser, const char* at, size_t length) {

    uvhttp_connection_t* conn = (uvhttp_connection_t*)parser->data;
    if (!conn || !conn->request) {
        UVHTTP_LOG_ERROR("on_header_field: conn or request is NULL\n");
        return -1;
    }

    /* llhttp may invoke on_header_field multiple times for one field name
     * when it spans TCP read boundaries. parsing_header_field states:
     * 0 = idle, 1 = field name accumulating, 2 = value in progress
     * (committed). Entering state 2 means the previous name/value pair is
     * already stored, so the name buffer restarts for the next field.
     * (Fix 4) */
    size_t field_len =
        conn->parsing_header_field == 1 ? conn->current_header_field_len : 0;
    conn->parsing_header_field = 1;

    if (field_len + length >= UVHTTP_MAX_HEADER_NAME_SIZE) {
        UVHTTP_LOG_ERROR("on_header_field: header name too long: %zu\n",
                         field_len + length);
        conn->parse_error_status = 431; /* Request Header Fields Too Large */
        return -1;                      /* field name too long */
    }

    memcpy(conn->current_header_field + field_len, at, length);
    conn->current_header_field_len = field_len + length;

    return 0;
}

static int on_header_value(llhttp_t* parser, const char* at, size_t length) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)parser->data;
    if (!conn || !conn->request) {
        return -1;
    }

    uvhttp_request_t* request = conn->request;

    /* llhttp may invoke on_header_value multiple times for one value when
     * it spans TCP read boundaries. The first segment is committed via
     * add_header; continuation segments append into that stored header —
     * calling add_header per segment would store duplicate fragments of
     * which get_header only surfaces the first (Fix 5). */
    if (conn->parsing_header_field == 2) {
        /* continuation of a value split across reads */
        if (request->header_count == 0) {
            return -1;
        }
        uvhttp_header_t* header =
            uvhttp_request_get_header_at(request, request->header_count - 1);
        if (!header) {
            return -1;
        }
        size_t value_len = strlen(header->value);
        if (value_len + length >= sizeof(header->value)) {
            UVHTTP_LOG_ERROR("on_header_value: header value too long: %zu\n",
                             value_len + length);
            conn->parse_error_status = 431;
            return -1;
        }
        memcpy(header->value + value_len, at, length);
        header->value[value_len + length] = '\0';
        return 0;
    }

    /* first segment: a field name must be pending */
    if (conn->parsing_header_field != 1 ||
        conn->current_header_field_len == 0) {
        return -1;
    }

    /* Values are stored in uvhttp_header_t::value, which holds
     * UVHTTP_HEADER_VALUE_BUFFER_SIZE bytes including the terminator. Reject
     * oversized values instead of silently truncating them, so callers never
     * see a partial Cookie/Authorization value. */
    if (length >= UVHTTP_HEADER_VALUE_BUFFER_SIZE) {
        conn->parse_error_status = 431;
        return -1;
    }

    // construct header name and value
    char header_name[UVHTTP_MAX_HEADER_NAME_SIZE];
    size_t field_len = conn->current_header_field_len;
    if (field_len >= sizeof(header_name)) {
        field_len = sizeof(header_name) - 1;
    }
    memcpy(header_name, conn->current_header_field, field_len);
    header_name[field_len] = '\0';

    char header_value[UVHTTP_HEADER_VALUE_BUFFER_SIZE];
    size_t value_len = length;
    memcpy(header_value, at, value_len);
    header_value[value_len] = '\0';

    uvhttp_error_t add_rc =
        uvhttp_request_add_header(request, header_name, header_value);
    if (add_rc != UVHTTP_OK) {
        /* The header list is full (431) or the allocation failed (500);
         * anything else is a malformed pair (400). */
        if (add_rc == UVHTTP_ERROR_BUFFER_TOO_SMALL) {
            conn->parse_error_status = 431;
        } else if (add_rc == UVHTTP_ERROR_OUT_OF_MEMORY) {
            conn->parse_error_status = UVHTTP_STATUS_INTERNAL_ERROR;
        }
        return -1;
    }

    /* pair committed; mark value-in-progress so continuation segments
     * append instead of re-adding. current_header_field is stale from
     * here on and is reset when the next on_header_field starts. */
    conn->parsing_header_field = 2;

    return 0;
}

/* "Expect: 100-continue" (HTTP/1.1) means the client waits for an interim
 * response before uploading the body. Without it the client sits until its own
 * timeout, then sends anyway. The interim write is queued with response=NULL:
 * its completion callback only frees the buffer and never touches the final
 * response state. The final status still comes from the handler. */
static int on_headers_complete(llhttp_t* parser) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)parser->data;
    if (!conn || !conn->request) {
        return 0;
    }
    if (parser->http_major < 1 ||
        (parser->http_major == 1 && parser->http_minor < 1)) {
        return 0; /* 100-continue is defined for HTTP/1.1 only */
    }
    const char* expect =
        uvhttp_request_get_header(conn->request, "Expect");
    if (!expect || strcasecmp(expect, "100-continue") != 0) {
        return 0;
    }
    static const char interim[] = "HTTP/1.1 100 Continue\r\n\r\n";
    uvhttp_response_send_raw(interim, sizeof(interim) - 1,
                             (void*)conn->stream, NULL);
    return 0;
}

static int on_body(llhttp_t* parser, const char* at, size_t length) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)parser->data;
    if (!conn || !conn->request) {
        return -1;
    }

    /* Streaming consumer installed: hand the chunk over and skip buffering
     * entirely, so uploads are not capped by UVHTTP_MAX_BODY_SIZE. The
     * consumer owns size limits; a non-zero return aborts the request. */
    if (conn->server && conn->server->body_consumer) {
        int rc = conn->server->body_consumer(conn->request, at, length,
                                            conn->server->body_consumer_user_data);
        if (rc != 0) {
            conn->body_error_status = UVHTTP_STATUS_INTERNAL_ERROR;
            return HPE_PAUSED;
        }
        conn->request->body_length += length;
        return 0;
    }

    // check if need to expand body buffer
    if (conn->request->body_length + length > conn->request->body_capacity) {
        // calculate new capacity (at least double previous size or meet
        // required size)
        size_t new_capacity = conn->request->body_capacity
                                  ? conn->request->body_capacity * 2
                                  : UVHTTP_INITIAL_BUFFER_SIZE;
        if (new_capacity < conn->request->body_length + length) {
            new_capacity = conn->request->body_length + length;
        }

        // check if exceeds maximum limit. Returning -1 here made llhttp fail
        // and the connection was closed with no response at all; the client
        // had no way to learn why. Pause parsing and let on_read send 413.
        if (new_capacity > UVHTTP_MAX_BODY_SIZE) {
            conn->body_error_status = UVHTTP_STATUS_REQUEST_ENTITY_TOO_LARGE;
            return HPE_PAUSED;
        }

        // reallocate memory
        char* new_body = uvhttp_realloc(conn->request->body, new_capacity);
        if (!new_body) {
            conn->body_error_status = UVHTTP_STATUS_INTERNAL_ERROR;
            return HPE_PAUSED;
        }

        conn->request->body = new_body;
        conn->request->body_capacity = new_capacity;
    }

    // copybodydata
    memcpy(conn->request->body + conn->request->body_length, at, length);
    conn->request->body_length += length;

    return 0;
}

/* process WebSocket handshakerequest */

/* ensure URL is valid, if null then set to "/" */
static void ensure_valid_url(uvhttp_request_t* request) {
    if (!request->url[0]) {
        uvhttp_safe_strncpy(request->url, UVHTTP_VALUE_ROOT_PATH,
                            sizeof(request->url));
    }
}

/* RFC 9112 §3.2.2: a server MUST accept absolute-form request targets
 * ("GET http://host/path HTTP/1.1", proxy-style) and MUST use the target's
 * host, not the Host header. Rewrite in place to origin-form so the router
 * and get_path/get_query see the path they expect; the authority is dropped
 * because uvhttp does not proxy. */
static void normalize_absolute_form(uvhttp_request_t* request) {
    const char* url = request->url;
    const char* rest;
    if (strncasecmp(url, "http://", 7) == 0) {
        rest = url + 7;
    } else if (strncasecmp(url, "https://", 8) == 0) {
        rest = url + 8;
    } else {
        return;
    }

    const char* path = rest + strcspn(rest, "/?");
    char normalized[MAX_URL_LEN];
    if (*path == '\0') {
        normalized[0] = '/';
        normalized[1] = '\0';
    } else if (*path == '?') {
        normalized[0] = '/';
        uvhttp_safe_strncpy(normalized + 1, path, sizeof(normalized) - 1);
    } else {
        uvhttp_safe_strncpy(normalized, path, sizeof(normalized));
    }
    uvhttp_safe_strncpy(request->url, normalized, sizeof(request->url));
}

/* Host = uri-host [ ":" port ] (RFC 9110 §7.2). Reject values that are not a
 * host: empty, whitespace, path separators, userinfo, a non-numeric or empty
 * port. These are the raw material for vhost confusion and absolute-link
 * injection, and RFC 9112 §3.2 requires a 400 for an invalid Host value. */
static int host_header_valid(const char* host) {
    if (!host || !*host) {
        return 0;
    }
    const char* p = host;
    if (*p == '[') {
        /* IP-literal: [ IPv6address ] */
        const char* end = strchr(p + 1, ']');
        if (!end) {
            return 0;
        }
        char literal[64];
        size_t n = (size_t)(end - (p + 1));
        if (n == 0 || n >= sizeof(literal)) {
            return 0;
        }
        memcpy(literal, p + 1, n);
        literal[n] = '\0';
        struct in6_addr addr6;
        if (inet_pton(AF_INET6, literal, &addr6) != 1) {
            return 0;
        }
        p = end + 1;
    } else {
        const char* colon = strrchr(p, ':');
        size_t host_len = colon ? (size_t)(colon - p) : strlen(p);
        if (host_len == 0) {
            return 0;
        }
        for (size_t i = 0; i < host_len; ++i) {
            unsigned char c = (unsigned char)p[i];
            /* reg-name = *( unreserved / sub-delims / pct-encoded ) */
            if (isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' ||
                c == '!' || c == '$' || c == '&' || c == '\'' || c == '(' ||
                c == ')' || c == '*' || c == '+' || c == ',' || c == ';' ||
                c == '=' || c == '%') {
                continue;
            }
            return 0;
        }
        p += host_len;
    }
    if (*p == ':') {
        p++;
        if (!*p) {
            return 0; /* "host:" has an empty port */
        }
        while (*p) {
            if (!isdigit((unsigned char)*p)) {
                return 0;
            }
            p++;
        }
    }
    return *p == '\0';
}

/* single-threaded event-driven HTTP request complete processing
 * executed in libuv event loop thread, process complete HTTP request
 * single-thread advantage: no race condition, request processing order is
 * predictable
 */
static int on_message_complete(llhttp_t* parser) {

    if (!parser) {
        return -1;
    }

    uvhttp_connection_t* conn = (uvhttp_connection_t*)parser->data;
    if (!conn || !conn->request || !conn->response) {
        return -1;
    }

    /* prevent duplicate processing */
    if (conn->parsing_complete) {
        return 0;
    }

    /* setHTTPmethod — map llhttp's enum onto uvhttp_method_t (the two enums
     * are not aligned; a direct cast would corrupt POST/PUT/DELETE/HEAD) */
    conn->request->method = llhttp_method_to_uvhttp(llhttp_get_method(parser));
    normalize_absolute_form(conn->request);
    /* RFC 9110 §12.5.3: never compress for a peer that explicitly refuses
     * gzip. An absent field keeps the historical behaviour of compressing
     * when the application opts in. */
    conn->response->accept_gzip = uvhttp_accepts_content_coding(
        uvhttp_request_get_header(conn->request, "Accept-Encoding"), "gzip");
    conn->parsing_complete = 1;
    /* A parsed request is activity: re-arm the idle timer so a busy keep-alive
     * connection is not closed at a fixed age from accept. */
    uvhttp_connection_refresh_timeout(conn);
    /* Do not clear read_buffer_used here. With an Upgrade request the bytes
     * after the headers are the client's first WebSocket frame; on_read uses
     * that count to hand them to the WS parser after llhttp pauses. For
     * ordinary requests on_read still clears the buffer after execute. */

    /* HEAD: build headers as usual but never emit body bytes (RFC 7231 §4.3.2) */
    conn->response->head_request =
        (conn->request->method == UVHTTP_HEAD) ? 1 : 0;

    /* Keep-alive is a property of the request, not a library default:
     * HTTP/1.0 closes unless `Connection: keep-alive`; HTTP/1.1 stays open
     * unless `Connection: close` (RFC 7230 §6.6). */
    {
        int keepalive = 1;
        if (parser->http_major == 1 && parser->http_minor == 0) {
            keepalive = uvhttp_request_has_header_token(
                conn->request, UVHTTP_HEADER_CONNECTION, "keep-alive");
        } else if (uvhttp_request_has_header_token(
                       conn->request, UVHTTP_HEADER_CONNECTION, "close")) {
            keepalive = 0;
        }
        conn->response->keepalive = keepalive;
    }

    if (conn->server && conn->server->context) {
        conn->server->context->total_requests++;
    }

    /* Draining: reject new work before any user code (filter, router, static
     * files) runs. In-flight responses are untouched. */
    if (conn->server && conn->server->draining) {
        conn->response->keepalive = 0;
        uvhttp_response_set_status(conn->response,
                                   UVHTTP_STATUS_SERVICE_UNAVAILABLE);
        uvhttp_response_set_header(conn->response, UVHTTP_HEADER_CONTENT_TYPE,
                                   UVHTTP_CONTENT_TYPE_TEXT);
        uvhttp_response_set_body(conn->response, "Service Unavailable", 19);
        uvhttp_response_send(conn->response);
        return 0;
    }

    /* RFC 9112 §3.2: a repeated Host or an invalid Host value is always a
     * 400; a missing Host is an error only for HTTP/1.1. Missing, repeated
     * or malformed Host is ambiguous for virtual hosting and cache keys, so
     * reject it before any user code runs. */
    {
        size_t host_count = 0;
        for (size_t i = 0; i < conn->request->header_count; ++i) {
            uvhttp_header_t* h = uvhttp_request_get_header_at(conn->request, i);
            if (h && strcasecmp(h->name, "Host") == 0) {
                host_count++;
            }
        }
        const char* host =
            host_count == 1 ? uvhttp_request_get_header(conn->request, "Host")
                            : NULL;
        int host_required = parser->http_major == 1 && parser->http_minor >= 1;
        if (host_count > 1 || (host && !host_header_valid(host)) ||
            (host_required && host_count == 0)) {
            conn->response->keepalive = 0;
            uvhttp_response_set_status(conn->response,
                                       UVHTTP_STATUS_BAD_REQUEST);
            uvhttp_response_set_header(conn->response,
                                       UVHTTP_HEADER_CONTENT_TYPE,
                                       UVHTTP_CONTENT_TYPE_TEXT);
            uvhttp_response_set_body(conn->response, "Bad Request",
                                     strlen("Bad Request"));
            uvhttp_response_send(conn->response);
            return 0;
        }
    }

    /* RFC 9110 §9.3.6: a 2xx to CONNECT means "tunnel established". There is
     * no tunnel support here, and dispatching it through an ANY route would
     * let a normal handler answer 200, so refuse before user code runs. */
    if (llhttp_get_method(parser) == HTTP_CONNECT) {
        conn->response->keepalive = 0;
        uvhttp_response_set_status(conn->response,
                                   UVHTTP_STATUS_NOT_IMPLEMENTED);
        uvhttp_response_set_header(conn->response, UVHTTP_HEADER_CONTENT_TYPE,
                                   UVHTTP_CONTENT_TYPE_TEXT);
        uvhttp_response_set_body(conn->response, "CONNECT not supported",
                                 strlen("CONNECT not supported"));
        uvhttp_response_send(conn->response);
        return 0;
    }

    /* RFC 9112 §3.2.4: asterisk-form ("*") is only valid for OPTIONS. The
     * OPTIONS * response itself is handled below. */
    if (conn->request->url[0] == '*' && conn->request->url[1] == '\0' &&
        conn->request->method != UVHTTP_OPTIONS) {
        conn->response->keepalive = 0;
        uvhttp_response_set_status(conn->response, UVHTTP_STATUS_BAD_REQUEST);
        uvhttp_response_set_header(conn->response, UVHTTP_HEADER_CONTENT_TYPE,
                                   UVHTTP_CONTENT_TYPE_TEXT);
        uvhttp_response_set_body(conn->response, "Bad Request",
                                 strlen("Bad Request"));
        uvhttp_response_send(conn->response);
        return 0;
    }

    /* Pre-dispatch filter: the library runs the seam, the caller owns the
     * policy (rate limiting, admission control, allow/deny lists). */
    if (conn->server && conn->server->request_filter) {
        int status_before = conn->response->status_code;
        uvhttp_error_t filter_rc = conn->server->request_filter(
            conn->request, conn->response,
            conn->server->request_filter_user_data);
        if (filter_rc != UVHTTP_OK) {
            if (!conn->response->sent) {
                /* Only a status the filter actually wrote is kept. The
                 * untouched value is 200 on a fresh connection
                 * (uvhttp_response_new sets UVHTTP_STATUS_OK) and 0 on a
                 * recycled one (uvhttp_connection.c resets it), and
                 * uvhttp_response_build_data serializes whatever is set, so
                 * comparing against the pre-call value is what keeps a denial
                 * from going out as "HTTP/1.1 0 " or as an unmodified 200. */
                if (conn->response->status_code == status_before) {
                    uvhttp_response_set_status(conn->response,
                                               UVHTTP_STATUS_FORBIDDEN);
                }
                uvhttp_response_set_header(conn->response,
                                           UVHTTP_HEADER_CONTENT_TYPE,
                                           UVHTTP_CONTENT_TYPE_TEXT);
                uvhttp_response_set_body(conn->response,
                                         UVHTTP_MESSAGE_FORBIDDEN,
                                         strlen(UVHTTP_MESSAGE_FORBIDDEN));
                uvhttp_response_send(conn->response);
            }
            return 0;
        }
    }

    /* Fast path: check if Upgrade header is present */
    const char* upgrade_header =
        uvhttp_request_get_header(conn->request, UVHTTP_HEADER_UPGRADE);
    if (upgrade_header) {
        /* Protocol upgrade detection */
        if (conn->server && conn->server->protocol_registry) {
            char protocol_name[32];

            /* Pre-fetch Connection header for detector functions */
            const char* connection_header = uvhttp_request_get_header(
                conn->request, UVHTTP_HEADER_CONNECTION);

            uvhttp_protocol_registry_t* registry =
                (uvhttp_protocol_registry_t*)conn->server->protocol_registry;

            /* Single protocol optimization: direct call without loop overhead
             */
            if (registry->protocol_count == 1) {
                uvhttp_protocol_info_t* proto = registry->protocols;
                if (proto) {
                    /* Fast check: if upgrade_header doesn't match, skip
                     * detector call */
                    if (proto->upgrade_header[0] != '\0') {
                        if (strcasecmp(upgrade_header, proto->upgrade_header) !=
                            0) {
                            /* Upgrade header doesn't match, skip this protocol
                             */
                        } else if (proto->detector(conn->request, protocol_name,
                                                   sizeof(protocol_name),
                                                   upgrade_header,
                                                   connection_header)) {
                            uvhttp_error_t result = proto->handler(
                                conn, protocol_name, proto->user_data);

                            if (result == UVHTTP_OK) {
                                return 0;
                            } else {
                                UVHTTP_LOG_ERROR("Protocol upgrade failed: %s",
                                                 uvhttp_error_string(result));
                                uvhttp_response_set_status(conn->response, 400);
                                uvhttp_response_set_header(
                                    conn->response, UVHTTP_HEADER_CONTENT_TYPE,
                                    UVHTTP_CONTENT_TYPE_TEXT);
                                uvhttp_response_set_body(
                                    conn->response, "Protocol upgrade failed",
                                    strlen("Protocol upgrade failed"));
                                uvhttp_response_send(conn->response);
                                return 0;
                            }
                        }
                    } else if (proto->detector(conn->request, protocol_name,
                                               sizeof(protocol_name),
                                               upgrade_header,
                                               connection_header)) {
                        /* No upgrade_header specified, call detector directly
                         */
                        uvhttp_error_t result = proto->handler(
                            conn, protocol_name, proto->user_data);

                        if (result == UVHTTP_OK) {
                            return 0;
                        } else {
                            UVHTTP_LOG_ERROR("Protocol upgrade failed: %s",
                                             uvhttp_error_string(result));
                            uvhttp_response_set_status(conn->response, 400);
                            uvhttp_response_set_header(
                                conn->response, UVHTTP_HEADER_CONTENT_TYPE,
                                UVHTTP_CONTENT_TYPE_TEXT);
                            uvhttp_response_set_body(
                                conn->response, "Protocol upgrade failed",
                                strlen("Protocol upgrade failed"));
                            uvhttp_response_send(conn->response);
                            return 0;
                        }
                    }
                }
            } else {
                /* Multiple protocols: iterate with fast matching */
                for (uvhttp_protocol_info_t* proto = registry->protocols;
                     proto != NULL; proto = proto->next) {
                    if (proto->upgrade_header[0] != '\0') {
                        if (strcasecmp(upgrade_header, proto->upgrade_header) !=
                            0) {
                            continue;
                        }
                    }

                    if (proto->detector(conn->request, protocol_name,
                                        sizeof(protocol_name), upgrade_header,
                                        connection_header)) {
                        uvhttp_error_t result = proto->handler(
                            conn, protocol_name, proto->user_data);

                        if (result == UVHTTP_OK) {
                            return 0;
                        } else {
                            UVHTTP_LOG_ERROR("Protocol upgrade failed: %s",
                                             uvhttp_error_string(result));
                            uvhttp_response_set_status(conn->response, 400);
                            uvhttp_response_set_header(
                                conn->response, UVHTTP_HEADER_CONTENT_TYPE,
                                UVHTTP_CONTENT_TYPE_TEXT);
                            uvhttp_response_set_body(
                                conn->response, "Protocol upgrade failed",
                                strlen("Protocol upgrade failed"));
                            uvhttp_response_send(conn->response);
                            return 0;
                        }
                    }
                }
            }
        }
    }

    /* RFC 9110 §9.3.7: OPTIONS * applies to the server as a whole, so the
     * server must answer 200 itself instead of letting the router 404 a
     * path literally named "*". Allow only lists OPTIONS: the router does
     * not track which methods it serves, and a short true list beats an
     * invented one. */
    if (conn->request->method == UVHTTP_OPTIONS &&
        strcmp(conn->request->url, "*") == 0) {
        uvhttp_response_set_status(conn->response, UVHTTP_STATUS_OK);
        uvhttp_response_set_header(conn->response, "Allow", "OPTIONS");
        uvhttp_response_set_header(conn->response,
                                   UVHTTP_HEADER_CONTENT_TYPE,
                                   UVHTTP_CONTENT_TYPE_TEXT);
        uvhttp_response_set_body(conn->response, "", 0);
        uvhttp_response_send(conn->response);
        return 0;
    }

    /* routerprocess */
    if (conn->server && conn->server->router) {
        ensure_valid_url(conn->request);

        /* strip query string for route matching (Fix 1): find_handler
         * tokenizes on '/', so a trailing "?query" would corrupt the last
         * segment and 404 every request that carries one. request->url is
         * left untouched so get_query_string still works. */
        char route_path[MAX_URL_LEN];
        strncpy(route_path, conn->request->url, sizeof(route_path) - 1);
        route_path[sizeof(route_path) - 1] = '\0';
        char* query_start = strchr(route_path, '?');
        if (query_start) {
            *query_start = '\0';
        }

        uvhttp_request_handler_t handler = uvhttp_router_find_handler(
            conn->server->router, route_path,
            uvhttp_method_to_string(conn->request->method));

        if (handler) {
            dispatch_handler(handler, conn);
        } else if (conn->server->router->static_context) {
#ifdef UVHTTP_STATIC_FILES_ENABLED
            /* if no handler found but have static file context, attempt
             * static file processing */
            uvhttp_result_t result = uvhttp_static_handle_request(
                (uvhttp_static_context_t*)conn->server->router->static_context,
                conn->request, conn->response);

            if (result != UVHTTP_OK) {
                /* static miss — fall through to the server-level handler so an
                 * embedder (e.g. qwrt's JS serve()) can respond before 404 */
                if (conn->server->handler) {
                    dispatch_handler(conn->server->handler, conn);
                } else {
                    uvhttp_response_set_status(conn->response, 404);
                    uvhttp_response_set_header(conn->response,
                                               UVHTTP_HEADER_CONTENT_TYPE,
                                               UVHTTP_CONTENT_TYPE_TEXT);
                    uvhttp_response_set_body(conn->response,
                                             UVHTTP_MESSAGE_NOT_FOUND,
                                             strlen(UVHTTP_MESSAGE_NOT_FOUND));
                    uvhttp_response_send(conn->response);
                }
            }
#endif
        } else if (conn->server->handler) {
            /* no router match and no static context — server-level catch-all
             * handler (set via uvhttp_server_set_handler) */
            dispatch_handler(conn->server->handler, conn);
        } else {
            uvhttp_response_set_status(conn->response, 404);
            uvhttp_response_set_header(conn->response,
                                       UVHTTP_HEADER_CONTENT_TYPE,
                                       UVHTTP_CONTENT_TYPE_TEXT);
            uvhttp_response_set_body(conn->response, UVHTTP_MESSAGE_NOT_FOUND,
                                     strlen(UVHTTP_MESSAGE_NOT_FOUND));
            uvhttp_response_send(conn->response);
        }
    } else if (conn->server && conn->server->handler) {
        /* no router — the server-level handler is the whole dispatch table */
        dispatch_handler(conn->server->handler, conn);
    } else {
        /* no router, send default response */
        uvhttp_response_set_status(conn->response, 200);
        uvhttp_response_set_header(conn->response, UVHTTP_HEADER_CONTENT_TYPE,
                                   UVHTTP_CONTENT_TYPE_TEXT);
        uvhttp_response_set_body(conn->response, UVHTTP_MESSAGE_OK,
                                 strlen(UVHTTP_MESSAGE_OK));
        uvhttp_response_send(conn->response);
    }

    return 0;
}

const char* uvhttp_request_get_method(uvhttp_request_t* request) {
    if (!request)
        return NULL;

    /* map uvhttp_method_t to llhttp_method_t */
    llhttp_method_t method;
    switch (request->method) {
    case UVHTTP_GET:
        method = HTTP_GET;
        break;
    case UVHTTP_POST:
        method = HTTP_POST;
        break;
    case UVHTTP_PUT:
        method = HTTP_PUT;
        break;
    case UVHTTP_DELETE:
        method = HTTP_DELETE;
        break;
    case UVHTTP_HEAD:
        method = HTTP_HEAD;
        break;
    case UVHTTP_OPTIONS:
        method = HTTP_OPTIONS;
        break;
    case UVHTTP_PATCH:
        method = HTTP_PATCH;
        break;
    case UVHTTP_ANY:
        return "ANY";
    default:
        return "UNKNOWN";
    }

    return llhttp_method_name(method);
}

const char* uvhttp_request_get_url(uvhttp_request_t* request) {
    if (!request)
        return NULL;
    return request->url;
}

const char* uvhttp_request_get_header(uvhttp_request_t* request,
                                      const char* name) {
    /* inputverify */
    if (!request || !name) {
        return NULL;
    }

    /* verify header name length and content */
    size_t name_len = strlen(name);
    if (name_len == 0 || name_len > UVHTTP_MAX_HEADER_NAME_LENGTH) {
        return NULL;
    }

    /* check if header name contains illegal characters */
    for (size_t i = 0; i < name_len; i++) {
        char c = name[i];
        /* HTTP header name can only contain specific characters */
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            return NULL;
        }
    }

    /* find header (case-insensitive) */
    for (size_t i = 0; i < request->header_count; i++) {
        uvhttp_header_t* header = uvhttp_request_get_header_at(request, i);
        /* Cheap pre-filter: most headers differ in the first character, so
         * the full case-insensitive compare runs rarely. */
        if (header && header->name[0] != '\0' &&
            (header->name[0] | 0x20) == (name[0] | 0x20) &&
            strcasecmp(header->name, name) == 0) {
            /* verify header value */
            if (strlen(header->value) <= UVHTTP_MAX_HEADER_VALUE_LENGTH) {
                return header->value;
            }
        }
    }

    return NULL;
}

int uvhttp_request_has_header_token(uvhttp_request_t* request,
                                    const char* name, const char* token) {
    if (!request || !name || !token || !*token) {
        return 0;
    }
    size_t token_len = strlen(token);
    for (size_t i = 0; i < request->header_count; ++i) {
        uvhttp_header_t* header = uvhttp_request_get_header_at(request, i);
        if (!header || strcasecmp(header->name, name) != 0) {
            continue;
        }
        const char* p = header->value;
        while (*p) {
            while (*p == ' ' || *p == '\t' || *p == ',') {
                ++p;
            }
            const char* start = p;
            while (*p && *p != ',' && *p != ' ' && *p != '\t') {
                ++p;
            }
            if ((size_t)(p - start) == token_len &&
                strncasecmp(start, token, token_len) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

const char* uvhttp_request_get_body(uvhttp_request_t* request) {
    if (!request)
        return NULL;
    return request->body;
}

size_t uvhttp_request_get_body_length(uvhttp_request_t* request) {
    if (!request)
        return 0;
    return request->body_length;
}

const char* uvhttp_request_get_path(uvhttp_request_t* request) {
    if (!request) {
        return NULL;
    }

    const char* url = request->url;
    const char* query_start = strchr(url, '?');

    if (query_start) {
        // return path part (without query parameters)
        static char path_buffer[UVHTTP_MAX_PATH_SIZE];
        size_t path_length = query_start - url;

        // ensure path length does not exceed buffer size
        if (path_length >= sizeof(path_buffer)) {
            // path too long, return root path
            return "/";
        }

        // copy path part (without query parameters)
        memcpy(path_buffer, url, path_length);
        path_buffer[path_length] = '\0';

        // verify path safety
        if (!uvhttp_validate_url_path(path_buffer)) {
            return "/";
        }

        return path_buffer;
    }

    /* Same check as the query branch: the client controls this string
     * ("GET /../etc/passwd"), so an unsafe path must not be handed back
     * unchecked just because it carries no query. Empty url stays "" - it is
     * not a path, and existing callers test for that. */
    if (url[0] && !uvhttp_validate_url_path(url)) {
        return "/";
    }
    return url;
}

const char* uvhttp_request_get_query_string(uvhttp_request_t* request) {
    if (!request) {
        return NULL;
    }

    const char* query_start = strchr(request->url, '?');
    const char* query_string = query_start ? query_start + 1 : NULL;

    // verify query string safety
    if (query_string && !uvhttp_validate_query_string(query_string)) {
        return NULL;
    }

    return query_string;
}

const char* uvhttp_request_get_query_param(uvhttp_request_t* request,
                                           const char* name) {
    if (!request || !name) {
        return NULL;
    }

    const char* query_string = uvhttp_request_get_query_string(request);
    if (!query_string) {
        return NULL;
    }

    // simple query parameter parsing
    size_t name_len = strlen(name);
    const char* p = query_string;

    while (*p) {
        /* p[name_len] is only dereferenced when p is longer than name, so
         * the probe cannot run past the terminating NUL. */
        if (strlen(p) > name_len &&
            strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
            const char* value = p + name_len + 1;
            const char* end = strchr(value, '&');

            /* Static buffer is safe in single-threaded event loop architecture.
             * UVHTTP uses single-threaded design, so this buffer is only
             * accessed by one thread at a time. The returned pointer is only
             * valid until the next call to this function. */
            static char param_value[UVHTTP_MAX_URL_SIZE];
            size_t value_len;

            if (end) {
                value_len = end - value;
            } else {
                value_len = strlen(value);
            }

            if (value_len >= sizeof(param_value)) {
                value_len = sizeof(param_value) - 1;
            }

            strncpy(param_value, value, value_len);
            param_value[value_len] = '\0';

            return param_value;
        }

        p = strchr(p, '&');
        if (!p)
            break;
        p++;
    }

    return NULL;
}

/* True when entry[0..len) is an IPv4 or IPv6 literal (no port, no brackets).
 * A proxy header that is not an address must not become the client IP. */
static int ip_literal_valid(const char* entry, size_t len) {
    char buf[UVHTTP_IPV6_MAX_STRING_LENGTH];
    if (!entry || len == 0 || len >= sizeof(buf)) {
        return 0;
    }
    memcpy(buf, entry, len);
    buf[len] = '\0';
    struct in_addr v4;
    struct in6_addr v6;
    return inet_pton(AF_INET, buf, &v4) == 1 ||
           inet_pton(AF_INET6, buf, &v6) == 1;
}

const char* uvhttp_request_get_client_ip(uvhttp_request_t* request) {
    if (!request) {
        return NULL;
    }

    /* Proxy headers (X-Forwarded-For / X-Real-IP) are client-controlled and
     * trivially spoofable. Only honor them when the server is explicitly
     * configured to sit behind a trusted reverse proxy (Fix 5); otherwise
     * always report the actual TCP peer address. */
    int trust_proxy = 0;
    /* Reverse-lookup the owning connection via the parser back-pointer
     * (uvhttp_connection sets parser->data = conn). Do NOT cast
     * uv_handle_get_data(request->client): request->client may be a foreign
     * handle whose data field is not a uvhttp_connection_t. llhttp_init
     * zeroes data, so standalone requests resolve to NULL here. */
    if (request->parser) {
        uvhttp_connection_t* conn = (uvhttp_connection_t*)request->parser->data;
        const uvhttp_config_t* cfg =
            conn ? uvhttp_server_get_config(conn->server) : NULL;
        if (cfg) {
            trust_proxy = cfg->trust_proxy_headers;
        }
    }

    if (trust_proxy) {
        // attempt to get from X-Forwarded-For header (proxy/load balancer)
        const char* forwarded_for =
            uvhttp_request_get_header(request, UVHTTP_HEADER_X_FORWARDED_FOR);
        if (forwarded_for) {
            /* X-Forwarded-For is a comma-separated list: each proxy APPENDS
             * the address it saw. The leftmost entry is therefore whatever
             * the client sent and is spoofable even behind a trusted proxy;
             * the rightmost non-empty entry is the address the last trusted
             * hop actually observed. Entries are OWS-delimited: trim both
             * ends and skip empty ones (a proxy may send "", " , " or a
             * leading comma). Returning an empty string would hide the peer
             * address from per-client policies, so only a non-empty entry
             * wins. */
            static char client_ip[UVHTTP_IPV6_MAX_STRING_LENGTH];
            const char* p = forwarded_for;
            const char* last = NULL;
            size_t last_len = 0;
            while (*p) {
                const char* comma = strchr(p, ',');
                const char* entry = p;
                size_t ip_len = comma ? (size_t)(comma - entry) : strlen(entry);

                while (ip_len > 0 &&
                       (entry[0] == ' ' || entry[0] == '\t')) {
                    entry++;
                    ip_len--;
                }
                while (ip_len > 0 && (entry[ip_len - 1] == ' ' ||
                                      entry[ip_len - 1] == '\t')) {
                    ip_len--;
                }

                if (ip_len > 0) {
                    last = entry;
                    last_len = ip_len;
                }
                if (!comma) {
                    break;
                }
                p = comma + 1;
            }
            if (last && ip_literal_valid(last, last_len)) {
                if (last_len >= sizeof(client_ip)) {
                    last_len = sizeof(client_ip) - 1;
                }
                memcpy(client_ip, last, last_len);
                client_ip[last_len] = '\0';
                return client_ip;
            }
        }

        // attempt to get from X-Real-IP header
        const char* real_ip =
            uvhttp_request_get_header(request, UVHTTP_HEADER_X_REAL_IP);
        if (real_ip) {
            const char* entry = real_ip;
            size_t ip_len = strlen(entry);
            while (ip_len > 0 && (entry[0] == ' ' || entry[0] == '\t')) {
                entry++;
                ip_len--;
            }
            while (ip_len > 0 &&
                   (entry[ip_len - 1] == ' ' || entry[ip_len - 1] == '\t')) {
                ip_len--;
            }
            if (ip_len > 0 && ip_literal_valid(entry, ip_len)) {
                static char real_ip_buf[UVHTTP_IPV6_MAX_STRING_LENGTH];
                if (ip_len >= sizeof(real_ip_buf)) {
                    ip_len = sizeof(real_ip_buf) - 1;
                }
                memcpy(real_ip_buf, entry, ip_len);
                real_ip_buf[ip_len] = '\0';
                return real_ip_buf;
            }
        }
    }
    // get real IP from TCP connection (need to access underlying socket)
    if (request->client && request->client->type == UV_TCP) {
        struct sockaddr_storage addr;
        int addr_len = sizeof(addr);

        if (uv_tcp_getpeername((uv_tcp_t*)request->client,
                               (struct sockaddr*)&addr, &addr_len) == 0) {
            static char ip_string[UVHTTP_IPV6_MAX_STRING_LENGTH];

            if (addr.ss_family == AF_INET) {
                struct sockaddr_in* addr_in = (struct sockaddr_in*)&addr;
                uv_ip4_name(addr_in, ip_string, sizeof(ip_string));
                return ip_string;
            } else if (addr.ss_family == AF_INET6) {
                struct sockaddr_in6* addr_in6 = (struct sockaddr_in6*)&addr;
                if (IN6_IS_ADDR_V4MAPPED(&addr_in6->sin6_addr)) {
                    /* Dual-stack listener ("::"): report the IPv4 peer as
                     * IPv4 so per-IP policy sees one address per client. */
                    struct in_addr v4;
                    memcpy(&v4, addr_in6->sin6_addr.s6_addr + 12, sizeof(v4));
                    if (inet_ntop(AF_INET, &v4, ip_string, sizeof(ip_string))) {
                        return ip_string;
                    }
                }
                uv_ip6_name(addr_in6, ip_string, sizeof(ip_string));
                return ip_string;
            }
        }
    }

    return UVHTTP_VALUE_DEFAULT_IP;
}

void uvhttp_request_free(uvhttp_request_t* request) {
    if (!request) {
        return;
    }

    uvhttp_request_cleanup(request);
    uvhttp_free(request);
}

/* ========== Headers operation API implement ========== */

/* get header count */
size_t uvhttp_request_get_header_count(uvhttp_request_t* request) {
    if (!request) {
        return 0;
    }
    return request->header_count;
}

/* get header at specified index (internal use) */
uvhttp_header_t* uvhttp_request_get_header_at(uvhttp_request_t* request,
                                              size_t index) {
    if (!request || index >= request->headers_capacity) {
        return NULL;
    }

    /* check if in inline array */
    if (index < UVHTTP_INLINE_HEADERS_CAPACITY) {
        return &request->headers[index];
    }

    /* in dynamically expanded array */
    if (request->headers_extra) {
        return &request->headers_extra[index - UVHTTP_INLINE_HEADERS_CAPACITY];
    }

    return NULL;
}

/* add header (internal use, auto-expand) */
uvhttp_error_t uvhttp_request_add_header(uvhttp_request_t* request,
                                         const char* name, const char* value) {

    if (!request || !name || !value) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    /* RFC 7230 §3.2: header-name = token, and a token is one or more tchar —
     * an empty header name is not a valid field name. add_header() used to
     * accept "" and store a header with an empty name (probe confirmed
     * add_header("", "v") returned UVHTTP_OK with header_count == 1).
     *
     * Only the empty case is rejected here. The character-set check and the
     * length ceiling live in uvhttp_validate_header_name(), but adopting it
     * wholesale would also reject over-long names, which add_header()
     * deliberately truncates (AddHeader_LongName_Truncated). Changing that
     * truncation contract is a separate decision — it is not implied by the
     * empty-name defect, and long-name truncation is the same class of
     * silent-truncation question tracked separately for header values. */
    if (name[0] == '\0') {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    /* check if need to expand */

    if (request->header_count >= request->headers_capacity) {

        /* calculate new capacity (maximum MAX_HEADERS) */
        size_t new_capacity = request->headers_capacity * 2;
        if (new_capacity == 0) {
            new_capacity =
                UVHTTP_INLINE_HEADERS_CAPACITY; /* initial capacity */
        }
        if (new_capacity > MAX_HEADERS) {
            new_capacity = MAX_HEADERS;
        }

        /* if new capacity equals current capacity, it means maximum value
         * reached */
        if (new_capacity == request->headers_capacity) {
            return UVHTTP_ERROR_BUFFER_TOO_SMALL; /* full */
        }

        /* allocate or reallocate dynamic array */
        size_t extra_count = new_capacity - UVHTTP_INLINE_HEADERS_CAPACITY;
        int is_first_alloc = (request->headers_extra == NULL);

        uvhttp_header_t* new_extra = uvhttp_realloc(
            request->headers_extra, extra_count * sizeof(uvhttp_header_t));
        if (!new_extra) {
            return UVHTTP_ERROR_OUT_OF_MEMORY; /* memoryallocatefailure */
        }

        /* if first allocation, zero out newly allocated memory */
        if (is_first_alloc) {
            memset(new_extra, 0, extra_count * sizeof(uvhttp_header_t));
        }

        request->headers_extra = new_extra;
        request->headers_capacity = new_capacity;
    }

    /* get header pointer */
    uvhttp_header_t* header =
        uvhttp_request_get_header_at(request, request->header_count);
    if (!header) {
        return UVHTTP_ERROR_IO_ERROR;
    }

    /* copy header name */
    size_t name_len = strlen(name);
    if (name_len >= sizeof(header->name)) {
        name_len = sizeof(header->name) - 1;
    }
    memcpy(header->name, name, name_len);
    header->name[name_len] = '\0';

    /* copy header value */
    size_t value_len = strlen(value);
    if (value_len >= sizeof(header->value)) {
        value_len = sizeof(header->value) - 1;
    }
    memcpy(header->value, value, value_len);
    header->value[value_len] = '\0';

    /* increase count */
    request->header_count++;

    return UVHTTP_OK;
}

/* traverse all headers */
void uvhttp_request_foreach_header(uvhttp_request_t* request,
                                   uvhttp_header_callback_t callback,
                                   void* user_data) {
    if (!request || !callback) {
        return;
    }

    for (size_t i = 0; i < request->header_count; i++) {
        uvhttp_header_t* header = uvhttp_request_get_header_at(request, i);
        if (header) {
            callback(header->name, header->value, user_data);
        }
    }
}