#include "uvhttp_connection.h"

#include "uvhttp_allocator.h"
#include "uvhttp_constants.h"
#include "uvhttp_error_handler.h"
#include "uvhttp_error_helpers.h"
#include "uvhttp_features.h"
#include "uvhttp_logging.h"
#include "uvhttp_protocol_upgrade.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_response_internal.h"
#include "uvhttp_server_internal.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"
#include "uvhttp_tls.h"
#include "uvhttp_utils.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <uv.h>

#if UVHTTP_FEATURE_TLS
#    include <mbedtls/error.h>
#    include <mbedtls/net_sockets.h>
#    include <mbedtls/ssl.h>
#    include <mbedtls/ssl_ciphersuites.h>
#endif

/* ========== Structure size validation ========== */

/* Validate structure size is within reasonable range (allows user custom
 * configuration) */

/* Note: Structure size depends on UVHTTP_INLINE_HEADERS_CAPACITY and other
 * configurable constants */

UVHTTP_STATIC_ASSERT(sizeof(uvhttp_request_t) >= 65536,
                     "uvhttp_request_t size too small");

UVHTTP_STATIC_ASSERT(sizeof(uvhttp_request_t) < 2 * 1024 * 1024,
                     "uvhttp_request_t size exceeds 2MB limit, consider "
                     "reducing UVHTTP_INLINE_HEADERS_CAPACITY");

/**
 * @brief Validate buffer capacity for additional data
 *
 * @param conn Connection to validate
 * @param additional_size Size of data to add
 * @return int 0 if sufficient capacity, -1 if overflow would occur
 *
 * @note This helper function validates if buffer has enough space for
 * additional data
 * @note Logs error and returns -1 if overflow would occur
 */
static inline int uvhttp_validate_buffer_capacity(uvhttp_connection_t* conn,
                                                  size_t additional_size) {
    if (!conn) {
        return -1;
    }

#if UVHTTP_FEATURE_TLS
    /* TLS: socket bytes land in the dedicated ciphertext buffer, not
     * read_buffer (which holds decrypted plaintext for llhttp). */
    if (conn->tls_enabled && conn->ssl && conn->tls_cipher_buf) {
        if (conn->tls_cipher_used + additional_size > conn->tls_cipher_cap) {
            UVHTTP_LOG_ERROR(
                "TLS buffer capacity exceeded: used=%zu, add=%zu, cap=%zu\n",
                conn->tls_cipher_used, additional_size, conn->tls_cipher_cap);
            return -1;
        }
        return 0;
    }
#endif

    if (conn->read_buffer_used + additional_size > conn->read_buffer_size) {
        UVHTTP_LOG_ERROR(
            "Buffer capacity exceeded: used=%zu, add=%zu, size=%zu\n",
            conn->read_buffer_used, additional_size, conn->read_buffer_size);
        return -1;
    }

    return 0;
}

UVHTTP_STATIC_ASSERT(sizeof(uvhttp_response_t) >= 65536,
                     "uvhttp_response_t size too small");

UVHTTP_STATIC_ASSERT(sizeof(uvhttp_response_t) < 2 * 1024 * 1024,

                     "uvhttp_response_t size exceeds 2MB limit, consider "
                     "reducing UVHTTP_INLINE_HEADERS_CAPACITY");

// Idle callback for safe connection reuse
static void on_idle_restart_read(uv_idle_t* handle);

/* connection pool get function implementation */
static void on_alloc_buffer(uv_handle_t* handle, size_t suggested_size,
                            uv_buf_t* buf) {
    (void)suggested_size;
    uvhttp_connection_t* conn = (uvhttp_connection_t*)handle->data;
    if (!conn) {
        buf->base = NULL;
        buf->len = 0;
        return;
    }

#if UVHTTP_FEATURE_TLS
    if (conn->tls_enabled && conn->ssl && conn->tls_cipher_buf) {
        /* TLS: ciphertext lands in the dedicated ciphertext buffer */
        size_t remaining = conn->tls_cipher_cap - conn->tls_cipher_used;
        if (remaining == 0) {
            /* len==0 makes libuv deliver UV_ENOBUFS to on_read, which
             * treats it as a fatal error and closes the connection. Hand a
             * 1-byte scratch window instead; on_read drains the buffered
             * ciphertext before storing the byte (tls_cipher_full path). */
            static unsigned char tls_full_read_scratch;
            buf->base = (char*)&tls_full_read_scratch;
            buf->len = 1;
            return;
        }
        buf->base = conn->tls_cipher_buf + conn->tls_cipher_used;
        buf->len = remaining;
        return;
    }
#endif

    if (!conn->read_buffer) {
        buf->base = NULL;
        buf->len = 0;
        return;
    }

    size_t remaining = conn->read_buffer_size - conn->read_buffer_used;

    buf->base = conn->read_buffer + conn->read_buffer_used;
    buf->len = remaining;
}

/* single-threaded event-driven read callback
 * This function is called in libuv event loop thread, processes all incoming
 * data Single-threaded model advantages: no locks needed, data access is safe,
 * execution stream is predictable
 */
/* Custom BIO callbacks for TLS integration with libuv */
#if UVHTTP_FEATURE_TLS
static int mbedtls_bio_recv(void* ctx, unsigned char* buf, size_t len) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)ctx;

    if (!conn || !conn->tls_cipher_buf) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }

    /* Check if we have ciphertext pending. read_buffer is reserved for
     * decrypted plaintext only (llhttp input). */
    if (conn->tls_cipher_used == 0) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }

    /* Copy data from ciphertext buffer to SSL input */
    size_t copy_len =
        (len < conn->tls_cipher_used) ? len : conn->tls_cipher_used;
    memcpy(buf, conn->tls_cipher_buf, copy_len);

    /* Shift remaining ciphertext */
    if (copy_len < conn->tls_cipher_used) {
        memmove(conn->tls_cipher_buf, conn->tls_cipher_buf + copy_len,
                conn->tls_cipher_used - copy_len);
    }

    conn->tls_cipher_used -= copy_len;

    return (int)copy_len;
}

static int mbedtls_bio_send(void* ctx, const unsigned char* buf, size_t len) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)ctx;

    if (!conn) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }

    /* Check if TCP handle is valid */
    if (uv_is_closing((uv_handle_t*)conn->stream)) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }

    /* Write encrypted data using libuv write */
    uv_buf_t uv_buf = uv_buf_init((char*)buf, len);
    int result = uv_try_write(conn->stream, &uv_buf, 1);

    if (result < 0) {
        /* Check for EAGAIN/EWOULDBLOCK using system error codes */
        if (result == -EAGAIN) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }

    return result;
}
#endif
#if UVHTTP_FEATURE_TLS
/* Decrypt buffered ciphertext into read_buffer starting at `start`. Used by
 * on_read: the normal post-store drain starts at read_buffer_used (0 in the
 * steady state); the cipher-full pre-store drain starts at 0 and the
 * post-store call then appends after it. Returns 0 on success, -1 when the
 * connection was closed inside. */
static int tls_decrypt_pending(uvhttp_connection_t* conn, size_t start) {
    size_t total = start;
    for (;;) {
        int ret;
        if (total >= conn->read_buffer_size) {
            break;
        }
        ret = mbedtls_ssl_read((mbedtls_ssl_context*)conn->ssl,
                               (unsigned char*)conn->read_buffer + total,
                               conn->read_buffer_size - total);
        if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
            ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            /* Need more data, wait for next read callback */
            break;
        } else if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
            uvhttp_connection_close(conn);
            return -1;
        } else if (ret < 0) {
            char error_buf[256];
            mbedtls_strerror(ret, error_buf, sizeof(error_buf));
            UVHTTP_LOG_ERROR("TLS read error: %s\n", error_buf);
            uvhttp_connection_close(conn);
            return -1;
        }
        total += (size_t)ret;
    }
    conn->read_buffer_used = total;
    return 0;
}
#endif

#if UVHTTP_FEATURE_TLS
static void arm_tls_writable_poll(uvhttp_connection_t* conn);
#endif

#if UVHTTP_FEATURE_WEBSOCKET
static int on_websocket_error(uvhttp_ws_connection_t* ws_conn, int error_code,
                              const char* error_msg);

/* Map uvhttp_ws_process_data's failure to the RFC 6455 close code: 1011 for
 * server-side resource errors, 1007 for invalid payload data (bad UTF-8),
 * 1002 for every other protocol violation. */
static int ws_close_code_for_error(uvhttp_error_t err) {
    if (err == UVHTTP_ERROR_OUT_OF_MEMORY) {
        return 1011;
    }
    if (err == UVHTTP_ERROR_INVALID_DATA) {
        return 1007;
    }
    return 1002;
}
#endif

/* Parse the plaintext currently in read_buffer. Called from on_read and,
 * after a keep-alive restart, from the idle callback that re-parses bytes
 * preserved when a pipelined message paused the parser. */
static void process_http_buffer(uvhttp_connection_t* conn) {
    /* single-threaded HTTP parse - no synchronization needed */
    llhttp_t* parser = (llhttp_t*)conn->request->parser;
    enum llhttp_errno parse_err = HPE_OK;
    if (parser) {
        UVHTTP_LOG_DEBUG("on_read: Parsing %zu bytes\n",
                         conn->read_buffer_used);
        UVHTTP_LOG_DEBUG("on_read: parser->data = %p, conn = %p\n",
                         parser->data, conn);
        parse_err =
            llhttp_execute(parser, conn->read_buffer, conn->read_buffer_used);
        enum llhttp_errno err = parse_err;
        /* HPE_PAUSED_UPGRADE is the normal result for Upgrade requests
         * (WebSocket handshake): the request was fully parsed and the
         * connection is being handed over to the upgraded protocol.
         * HPE_PAUSED is returned when a pipelined second request is refused
         * (on_message_begin pauses); the first response is still in flight.
         * Neither is a parse error. */
        if (err != HPE_OK && err != HPE_PAUSED_UPGRADE &&
            err != HPE_PAUSED) {
            const char* err_name = llhttp_errno_name(err);
            UVHTTP_LOG_ERROR("HTTP parse error: %d (%s)\n", err,
                             err_name ? err_name : "unknown");
            UVHTTP_LOG_ERROR("HTTP parse error reason: %s\n",
                             llhttp_get_error_reason(parser));
            uvhttp_log_safe_error(err, "http_parse", err_name);
            /* Parse failures have no caller to return to — report them
             * through the server's observer seam before closing. */
            if (conn->server && conn->server->error_callback) {
                /* llhttp_errno values are small positive integers; casting
                 * them to uvhttp_error_t produced codes outside the enum and
                 * uvhttp_error_string returned "Unknown error". Map to the
                 * library's protocol-level error instead; the raw errno is
                 * already in the log line above. */
                conn->server->error_callback(
                    conn->server, UVHTTP_ERROR_INVALID_PARAM, conn,
                    conn->server->error_callback_user_data);
            }
            /* RFC 9112 §9.6: an invalid request gets a 400 before the
             * connection is closed. The response object is single-use, so
             * that is only possible while no earlier response on this
             * connection is in flight. In the pipelined case mark the
             * in-flight response as the last one and let its write
             * completion close the connection: closing now would cancel
             * the pending write and drop a response the peer is waiting
             * for. */
            int status = conn->parse_error_status;
            conn->parse_error_status = 0;
            if (status == 0) {
                status = (err == HPE_INTERNAL)
                             ? UVHTTP_STATUS_INTERNAL_ERROR
                             : UVHTTP_STATUS_BAD_REQUEST;
            }
            if (conn->response) {
                conn->response->keepalive = 0;
                uv_read_stop(conn->stream);
                if (!conn->response->sent) {
                    const char* body =
                        (status == UVHTTP_STATUS_BAD_REQUEST)
                            ? "Bad Request"
                            : "Internal Server Error";
                    uvhttp_response_set_status(conn->response, status);
                    uvhttp_response_set_header(conn->response,
                                               UVHTTP_HEADER_CONTENT_TYPE,
                                               UVHTTP_CONTENT_TYPE_TEXT);
                    uvhttp_response_set_body(conn->response, body,
                                             strlen(body));
                    uvhttp_response_send(conn->response);
                    conn->read_buffer_used = 0;
                }
                return;
            }
            uvhttp_connection_close(conn);
            return;
        }

        /* on_body paused because the request body exceeded the configured
         * limit (or allocation failed). Send a real status before closing so
         * the peer can distinguish 413 from a dropped connection. */
        if (conn->body_error_status && conn->response) {
            int status = conn->body_error_status;
            conn->body_error_status = 0;
            conn->response->keepalive = 0;
            uvhttp_response_set_status(conn->response, status);
            uvhttp_response_set_header(conn->response,
                                       UVHTTP_HEADER_CONTENT_TYPE,
                                       UVHTTP_CONTENT_TYPE_TEXT);
            const char* body = (status == UVHTTP_STATUS_REQUEST_ENTITY_TOO_LARGE)
                                   ? "Payload Too Large"
                                   : "Internal Server Error";
            uvhttp_response_set_body(conn->response, body, strlen(body));
            uvhttp_response_send(conn->response);
            conn->read_buffer_used = 0;
            return;
        }

        /* on_message_begin paused because the client pipelined the next
         * request while the current response was still in flight. Keep the
         * unconsumed bytes: the idle restart after the response resets the
         * parser and feeds them back through process_http_buffer. Dropping
         * them (the old behaviour) closed the connection and also lost the
         * next request of a fast sequential keep-alive client, which sends
         * only after it has read the previous response. */
        if (parse_err == HPE_PAUSED) {
            /* Do not read more until the in-flight response is done: a
             * second on_read would append to a buffer the paused parser is
             * not allowed to consume yet. restart_read starts the read
             * again after resetting the parse state. */
            uv_read_stop(conn->stream);
            const char* stop = llhttp_get_error_pos(parser);
            if (stop && stop >= conn->read_buffer &&
                stop <= conn->read_buffer + conn->read_buffer_used) {
                size_t consumed = (size_t)(stop - conn->read_buffer);
                size_t remaining = conn->read_buffer_used - consumed;
                if (remaining > 0) {
                    memmove(conn->read_buffer, conn->read_buffer + consumed,
                            remaining);
                }
                conn->read_buffer_used = remaining;
            } else {
                conn->read_buffer_used = 0;
            }
            return;
        }

        UVHTTP_LOG_DEBUG(
            "on_read: llhttp_execute success, parsing_complete = %d\n",
            conn->parsing_complete);
    } else {
        UVHTTP_LOG_ERROR("on_read: parser is NULL\n");
    }

#if UVHTTP_FEATURE_WEBSOCKET
    /* A client may write its first WebSocket frame in the same TCP write (or
     * TLS record batch) as the upgrade request. llhttp stops at the upgrade
     * boundary and leaves those bytes unconsumed; switch_to_websocket has
     * already installed the WS read callback on an empty buffer, so without
     * this hand-off the first frame is silently dropped. error_pos for
     * HPE_PAUSED_UPGRADE is exactly the byte after the request headers. */
    if (parse_err == HPE_PAUSED_UPGRADE && conn->ws_connection) {
        const char* stop = llhttp_get_error_pos(parser);
        if (stop && stop >= conn->read_buffer &&
            stop <= conn->read_buffer + conn->read_buffer_used) {
            size_t consumed = (size_t)(stop - conn->read_buffer);
            size_t remaining = conn->read_buffer_used - consumed;
            if (remaining > 0) {
                int ws_rc = uvhttp_ws_process_data(
                    (uvhttp_ws_connection_t*)conn->ws_connection,
                    (const uint8_t*)(conn->read_buffer + consumed), remaining);
                if (ws_rc != 0) {
                    /* Same RFC 6455 §7.1.7 response as the normal WS read
                     * path: a malformed first frame still gets a Close frame
                     * before the connection is torn down. */
                    int ws_code =
                        ws_close_code_for_error((uvhttp_error_t)ws_rc);
                    on_websocket_error(
                        (uvhttp_ws_connection_t*)conn->ws_connection,
                        ws_code, uvhttp_error_string((uvhttp_error_t)ws_rc));
                    uvhttp_ws_close(
                        NULL, (uvhttp_ws_connection_t*)conn->ws_connection,
                        ws_code, ws_code == 1007 ? "invalid payload"
                                                 : "protocol error");
                    uvhttp_connection_websocket_close(conn);
                    return;
                }
            }
        }
    }
#endif

    /* Backpressure: if queued writes are large, stop reading until the write
     * completion callback drains the queue. Explicitly passing the queue size
     * keeps the decision testable without a real backlog. */
    uvhttp_connection_apply_backpressure(
        conn, uv_stream_get_write_queue_size(conn->stream));

    /* Clear read buffer after parsing */
    conn->read_buffer_used = 0;
#if UVHTTP_FEATURE_TLS
    /* Ciphertext buffer is drained by mbedtls; any remainder waits for the
     * next read callback. */
    (void)0;
#endif
}

static void on_read(uv_stream_t* stream, ssize_t nread, const uv_buf_t* buf) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)stream->data;
    if (!conn || !conn->request) {
        UVHTTP_LOG_ERROR("on_read: conn or conn->request is NULL\n");
        return;
    }

    if (nread < 0) {
        if (nread != UV_EOF) {
            uvhttp_log_safe_error(nread, "connection_read", NULL);
        }
        /* async close connection - safe to execute in event loop */
        uvhttp_connection_close(conn);
        return;
    }

    if (nread == 0) {
        return;
    }

    /* check buffer validity */
    if (!buf || !buf->base) {
        UVHTTP_LOG_ERROR("Invalid buffer in on_read\n");
        uvhttp_connection_close(conn);
        return;
    }

    /* TLS: when the cipher buffer is full, on_alloc_buffer handed libuv a
     * 1-byte scratch window; skip the pre-store capacity check — the byte
     * is stored after the pre-copy decrypt drain below. */
    int tls_cipher_full = 0;
#if UVHTTP_FEATURE_TLS
    if (conn->tls_enabled && conn->ssl && conn->tls_cipher_buf &&
        conn->tls_cipher_used == conn->tls_cipher_cap) {
        tls_cipher_full = 1;
    }
#endif
    if (!tls_cipher_full &&
        uvhttp_validate_buffer_capacity(conn, (size_t)nread) != 0) {
        uvhttp_connection_close(conn);
        return;
    }

    /* Copy received data to the appropriate buffer. TLS ciphertext goes to the
     * dedicated ciphertext buffer (consumed by mbedtls_bio_recv); plain HTTP
     * goes straight to read_buffer for llhttp. read_buffer is ONLY decrypted
     * plaintext for TLS connections — never ciphertext — otherwise
     * mbedtls_ssl_read output would clobber not-yet-consumed ciphertext and
     * HTTPS keep-alive (second request on a connection) would stall. */
#if UVHTTP_FEATURE_TLS
    if (conn->tls_enabled && conn->ssl && conn->tls_cipher_buf) {
        if (tls_cipher_full) {
            /* Drain buffered ciphertext into read_buffer first: every
             * record mbedtls consumes frees cipher space via bio_recv, so
             * the incoming byte can be stored below. */
            if (tls_decrypt_pending(conn, 0) != 0) {
                return; /* connection closed inside helper */
            }
            if (conn->tls_cipher_used == conn->tls_cipher_cap) {
                /* Nothing consumable (read_buffer full / truncated
                 * stream): nowhere to put the incoming byte. */
                UVHTTP_LOG_ERROR(
                    "TLS ciphertext buffer full and not drainable\n");
                uvhttp_connection_close(conn);
                return;
            }
            /* buf pointed at the 1-byte scratch window: copy the byte in */
            memcpy(conn->tls_cipher_buf + conn->tls_cipher_used, buf->base,
                   (size_t)nread);
            conn->tls_cipher_used += (size_t)nread;
        } else {
            /* on_alloc_buffer handed libuv the window cipher_buf+used
             * directly, so the bytes are already in place — memcpy from
             * buf->base would read and write the same memory. Just advance
             * the fill level. */
            conn->tls_cipher_used += (size_t)nread;
        }
    } else
#endif
    {
        memcpy(conn->read_buffer + conn->read_buffer_used, buf->base, nread);
        conn->read_buffer_used += nread;
    }

    /* For TLS connections, handle handshake or decrypt data */
#if UVHTTP_FEATURE_TLS
    if (conn->tls_enabled && conn->ssl) {
        /* Check if TLS handshake is in progress using connection state */
        if (conn->state == UVHTTP_CONN_STATE_TLS_HANDSHAKE) {
            /* Continue TLS handshake */
            int ret = mbedtls_ssl_handshake((mbedtls_ssl_context*)conn->ssl);
            if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
                /* Send buffer was full: wait for writable, not readable. */
                arm_tls_writable_poll(conn);
                return;
            }
            if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
                /* Handshake in progress, wait for more data */
                return;
            } else if (ret != 0) {
                char error_buf[256];
                mbedtls_strerror(ret, error_buf, sizeof(error_buf));
                UVHTTP_LOG_ERROR("TLS handshake failed: %s\n", error_buf);
                uvhttp_connection_close(conn);
                return;
            }
            /* Handshake completed successfully */
            UVHTTP_LOG_DEBUG("TLS handshake completed\n");
            uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_HTTP_READING);
        }

        /* Decrypt: drain all available plaintext records into read_buffer.
         * mbedtls consumes ciphertext from tls_cipher_buf via bio_recv and
         * writes decrypted bytes into read_buffer; loop until mbedtls needs
         * more socket data (WANT_READ) or the buffer is full. Starts at
         * read_buffer_used so a cipher-full pre-copy drain is not
         * clobbered. */
        if (tls_decrypt_pending(conn, conn->read_buffer_used) != 0) {
            return;
        }
    }
#else
    if (conn->tls_enabled && conn->ssl) {
        (void)conn;
        return;
    }
#endif

    process_http_buffer(conn);
}

void uvhttp_connection_apply_backpressure(uvhttp_connection_t* conn,
                                          size_t write_queue_size) {
    if (!conn || !conn->server ||
        conn->state == UVHTTP_CONN_STATE_CLOSING) {
        return;
    }
    const uvhttp_config_t* cfg = uvhttp_server_get_config(conn->server);
    size_t high = cfg ? cfg->write_queue_high_water : 0;
    if (high == 0) {
        return;
    }
    if (!conn->read_paused && write_queue_size >= high) {
        if (uv_read_stop(conn->stream) == 0) {
            conn->read_paused = 1;
            ++conn->server->backpressure_pauses;
        }
    } else if (conn->read_paused && write_queue_size < high) {
        /* Resume the SAME parse state: uv_read_start directly, not
         * restart_read, which would reset the half-parsed request. */
        if (uv_read_start(conn->stream,
                          (uv_alloc_cb)on_alloc_buffer,
                          (uv_read_cb)on_read) == 0) {
            conn->read_paused = 0;
        }
    }
}

/* restart read for new request - used for keep-alive connection */
uvhttp_error_t uvhttp_connection_restart_read(uvhttp_connection_t* conn) {
    if (!conn || !conn->request || !conn->response || !conn->request->parser ||
        !conn->request->parser_settings) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* check connection state, ensure connection is not in close process */
    if (conn->state == UVHTTP_CONN_STATE_CLOSING) {
        return UVHTTP_ERROR_CONNECTION_CLOSE;
    }

    /* optimize: stop current read first (if in progress) */
    uv_read_stop(conn->stream);

    /* performance optimization: only reset necessary fields, avoid zeroing
     * entire struct (280KB)
     *
     * Optimization principle:
     * - Original: memset(conn->request, 0, sizeof(uvhttp_request_t)) zeros
     * 280KB
     * - New: only reset 10 fields, about 80 bytes total
     * - Performance improvement: saves 279,920 bytes of memory operation per
     * connection reuse
     *
     * Notes:
     * - Must ensure all state fields are correctly reset
     * - Pointer fields require special processing (keep unchanged or release)
     * - Large block memory (headers array) doesn't need zeroing, as
     * header_count has been reset
     *
     * Field reset list:
     * - Hot path fields: method, parsing_complete, header_count
     * - Pointer fields: path, query, body, user_data (set to NULL)
     * - Buffer fields: url (zero first byte)
     * - Large block memory: headers array (marked invalid via header_count)
     */

    /* reset hot path fields of request object */
    conn->request->method = UVHTTP_ANY;
    conn->request->parsing_complete = 0;
    conn->request->header_count = 0;
    conn->request->path = NULL;
    conn->request->query = NULL;
    /* Free the request body before dropping the pointer, otherwise the
     * allocation from uvhttp_request_init leaks on every restart_read. */
    if (conn->request->body) {
        uvhttp_free(conn->request->body);
    }
    conn->request->body = NULL;
    conn->request->body_length = 0;
    conn->request->body_capacity = 0;
    conn->request->user_data = NULL;

    /* resetURLbuffer */
    conn->request->url[0] = '\0';

    /* reset headers array (only reset used parts) */
    /* Note: no need to zero entire headers array, as header_count has already
     * been reset to 0. The dynamically expanded header array however is
     * heap memory: header_count=0 does not release it, so free it here or
     * every keep-alive request with more than UVHTTP_INLINE_HEADERS_CAPACITY
     * headers leaks (Fix 2). */
    if (conn->request->headers_extra) {
        uvhttp_free(conn->request->headers_extra);
        conn->request->headers_extra = NULL;
    }
    conn->request->headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    /* reset HTTP parser */
    llhttp_t* parser = (llhttp_t*)conn->request->parser;
    if (parser) {
        llhttp_reset(parser);
        parser->data = conn;
    }

    /* performance optimization: only reset hot path fields of response object,
     * avoid zeroing entire struct (278KB)
     *
     * Optimization principle:
     * - Original: memset(conn->response, 0, sizeof(uvhttp_response_t)) zeros
     * 278KB
     * - New: only reset 10 fields, about 80 bytes total
     * - Performance improvement: saves 277,920 bytes of memory operation per
     * connection reuse
     */

    /* reset hot path fields of response object */
    conn->response->status_code = 0;
    conn->response->headers_sent = 0;
    conn->response->sent = 0;
    conn->response->finished = 0;
    conn->response->keepalive = 1; /* HTTP/1.1 default: keep connection alive */
    conn->response->head_request = 0;
    conn->response->compress = 0;
    conn->response->cache_ttl = 0;
    conn->response->compress_algorithm = 0;
    conn->response->compress_threshold = 1024;
    conn->response->header_count = 0;
    conn->response->body_length = 0;
    conn->response->cache_expires = 0;

    /* same leak as request side: the expanded header array must be freed
     * when the response is recycled (Fix 3). */
    if (conn->response->headers_extra) {
        uvhttp_free(conn->response->headers_extra);
        conn->response->headers_extra = NULL;
    }
    conn->response->headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;

    /* resetresponsebody */
    if (conn->response->body) {
        uvhttp_free(conn->response->body);
        conn->response->body = NULL;
    }

    /* reset HTTP/1.1 state flags of connection */
    conn->parsing_complete = 0;
    conn->body_error_status = 0;
    conn->parse_error_status = 0;
    conn->content_length = 0;
    conn->body_received = 0;
    conn->chunked_encoding = 0; /* reset chunked transmission encoding flag */
    conn->current_header_is_important = 0;
    conn->parsing_header_field = 0;
    conn->need_restart_read = 0;

    /* reset current header field */
    conn->current_header_field_len = 0;

    /* updateconnectionstate */
    conn->state = UVHTTP_CONN_STATE_HTTP_READING;

    /* restart read to receive new request */
    int result = uv_read_start(conn->stream, on_alloc_buffer,
                               on_read);

    if (result != 0) {
        UVHTTP_LOG_ERROR("Failed to restart reading on connection: %s\n",
                         uv_strerror(result));
    }

    return result;
}

/* Close callback for handles of a connection that failed mid-init in
 * uvhttp_connection_new: every uv_*_init'ed handle registered on the loop
 * must be uv_close'd (freeing its memory directly would leave a dangling
 * handle in the loop queue). Once the last handle has been closed, release
 * the connection struct itself. Note: this connection was never counted in
 * server->active_connections, so no decrement here. */
static void connection_new_close_cb(uv_handle_t* handle) {
    uvhttp_connection_t* c = (uvhttp_connection_t*)handle->data;
    if (c && --c->close_pending == 0) {
#if UVHTTP_FEATURE_TLS
        /* Construction-failure paths free read_buffer inline but never reach
         * free_resources, so release the lazily allocated ciphertext buffer
         * here. It is NULL on the normal close path (already freed there). */
        uvhttp_free(c->tls_cipher_buf);
        c->tls_cipher_buf = NULL;
#endif
        uvhttp_free(c);
    }
}

/* create new HTTP connection object (single-threaded event-driven)
 * server: HTTP server that owns this connection
 * return: connection object, all operations are processed in event loop thread
 *
 * Single-threaded connection management characteristics:
 * 1. No connection pool lock mechanism needed
 * 2. Memory allocation is done in single thread, safe and reliable
 * 3. All state changes are serialized in event loop
 */
uvhttp_error_t uvhttp_connection_new(struct uvhttp_server* server,
                                     uvhttp_connection_t** conn) {
    if (!server || !conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    *conn = NULL;

    /* single-threaded safe memory allocation */
    uvhttp_connection_t* c = uvhttp_alloc(sizeof(uvhttp_connection_t));
    if (!c) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    memset(c, 0, sizeof(uvhttp_connection_t));

    c->server = server;
    c->state = UVHTTP_CONN_STATE_NEW;
#if UVHTTP_FEATURE_TLS
    c->tls_enabled = server->tls_enabled;
#else
    c->tls_enabled = 0;
#endif
    c->need_restart_read = 0;  // initialize to 0, no need to restart read
    // initialize idle handle for safe connection reuse
    if (uv_idle_init(server->loop, &c->idle_handle) != 0) {
        uvhttp_free(c);
        return UVHTTP_ERROR_IO_ERROR;
    }
    c->idle_handle.data = c;

    // initialize timeout timer
    if (uv_timer_init(server->loop, &c->timeout_timer) != 0) {
        /* idle_handle is already registered on the loop: uv_close it and
         * let the close callback release the connection memory. */
        c->close_pending = 1;
        uv_close((uv_handle_t*)&c->idle_handle, connection_new_close_cb);
        return UVHTTP_ERROR_IO_ERROR;
    }
    c->timeout_timer.data = c;

    // HTTP/1.1optimize: initializedefaultvalue
    c->chunked_encoding = 0;  /* default: no chunked transmission */
    c->close_pending = 0;     /* initialize pending close handle count */
    c->freed = 0;             /* initialize freed flag */
    c->content_length = 0;    /* default: no content length */
    c->body_received = 0;     // received body length
    c->parsing_complete = 0;  // parsing not complete
    c->current_header_is_important = 0;  // current header is not a key field
    c->read_buffer_used = 0;             // reset read buffer usage
    // HTTPparsestateinitialize
    memset(c->current_header_field, 0, sizeof(c->current_header_field));
    c->current_header_field_len = 0;
    c->parsing_header_field = 0;

    /* Stream initialize: a Unix-domain server accepts pipe clients, a TCP
     * server accepts TCP clients. */
    int init_rc;
    if (server->is_unix) {
        init_rc = uv_pipe_init(server->loop, &c->unix_handle, 0);
        if (init_rc == 0) {
            c->unix_handle.data = c;
            c->stream = (uv_stream_t*)&c->unix_handle;
        }
    } else {
        init_rc = uv_tcp_init(server->loop, &c->tcp_handle);
        if (init_rc == 0) {
            c->tcp_handle.data = c;
            c->stream = (uv_stream_t*)&c->tcp_handle;
        }
    }
    if (init_rc != 0) {
        /* idle + timeout handles are already registered on the loop:
         * release them via uv_close; the close callback frees the
         * connection memory once both handles are closed. */
        c->close_pending = 2;
        uv_close((uv_handle_t*)&c->idle_handle, connection_new_close_cb);
        uv_close((uv_handle_t*)&c->timeout_timer, connection_new_close_cb);
        return UVHTTP_ERROR_IO_ERROR;
    }

    // TCP options are set uniformly at server level (TCP_NODELAY and
    // TCP_KEEPALIVE) Avoid duplicate settings to improve performance allocate
    // read buffer
    c->read_buffer_size = UVHTTP_READ_BUFFER_SIZE;
    c->read_buffer = uvhttp_alloc(c->read_buffer_size);
    if (!c->read_buffer) {
        c->close_pending = 3;
        uv_close((uv_handle_t*)&c->idle_handle, connection_new_close_cb);
        uv_close((uv_handle_t*)&c->timeout_timer, connection_new_close_cb);
        uv_close((uv_handle_t*)c->stream, connection_new_close_cb);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    c->read_buffer_used = 0;

#if UVHTTP_FEATURE_TLS
    /* Dedicated ciphertext buffer (bio_recv input), allocated lazily only for
     * TLS servers so plain HTTP connections pay nothing extra. */
    c->tls_cipher_buf = NULL;
    c->tls_cipher_used = 0;
    c->tls_cipher_cap = 0;
    if (server->tls_enabled) {
        c->tls_cipher_buf = uvhttp_alloc(c->read_buffer_size);
        if (!c->tls_cipher_buf) {
            uvhttp_free(c->read_buffer);
            c->read_buffer = NULL;
            c->close_pending = 3;
            uv_close((uv_handle_t*)&c->idle_handle, connection_new_close_cb);
            uv_close((uv_handle_t*)&c->timeout_timer, connection_new_close_cb);
            uv_close((uv_handle_t*)c->stream, connection_new_close_cb);
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }
        c->tls_cipher_cap = c->read_buffer_size;
    }
#endif

    // create request and response objects
    c->request = uvhttp_alloc(sizeof(uvhttp_request_t));
    if (!c->request) {
        uvhttp_free(c->read_buffer);
        c->read_buffer = NULL;
        c->close_pending = 3;
        uv_close((uv_handle_t*)&c->idle_handle, connection_new_close_cb);
        uv_close((uv_handle_t*)&c->timeout_timer, connection_new_close_cb);
        uv_close((uv_handle_t*)c->stream, connection_new_close_cb);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    // correctly initialize request object (contains HTTP parser)
    if (uvhttp_request_init(c->request, c->stream) != 0) {
        uvhttp_free(c->request);
        c->request = NULL;
        uvhttp_free(c->read_buffer);
        c->read_buffer = NULL;
        c->close_pending = 3;
        uv_close((uv_handle_t*)&c->idle_handle, connection_new_close_cb);
        uv_close((uv_handle_t*)&c->timeout_timer, connection_new_close_cb);
        uv_close((uv_handle_t*)c->stream, connection_new_close_cb);
        return UVHTTP_ERROR_IO_ERROR;
    }

    c->response = uvhttp_alloc(sizeof(uvhttp_response_t));
    if (!c->response) {
        uvhttp_request_cleanup(c->request);
        uvhttp_free(c->request);
        c->request = NULL;
        uvhttp_free(c->read_buffer);
        c->read_buffer = NULL;
        c->close_pending = 3;
        uv_close((uv_handle_t*)&c->idle_handle, connection_new_close_cb);
        uv_close((uv_handle_t*)&c->timeout_timer, connection_new_close_cb);
        uv_close((uv_handle_t*)c->stream, connection_new_close_cb);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    // correctly initialize response object
    if (uvhttp_response_init(c->response, c->stream) != 0) {
        uvhttp_request_cleanup(c->request);
        uvhttp_free(c->request);
        uvhttp_free(c->response); /* no cleanup: init failed */
        c->response = NULL;
        uvhttp_free(c->read_buffer);
        c->read_buffer = NULL;
        c->close_pending = 3;
        uv_close((uv_handle_t*)&c->idle_handle, connection_new_close_cb);
        uv_close((uv_handle_t*)&c->timeout_timer, connection_new_close_cb);
        uv_close((uv_handle_t*)c->stream, connection_new_close_cb);
        return UVHTTP_ERROR_IO_ERROR;
    }

#if UVHTTP_FEATURE_COMPRESSION
    /* Borrow the server's gzip compression cache. The response does not own
     * it: the cache lives on the server and is released by uvhttp_server_free
     * after all connections/responses are gone. NULL means no caching. */
    c->response->gzip_cache = server->gzip_cache;
#endif

    // set parser's data pointer to connection object
    llhttp_t* parser = (llhttp_t*)c->request->parser;
    if (parser) {
        parser->data = c;
    }

    /* Register in the server's connection list: stop and free must reach
     * every live connection, including ones created directly through this
     * public API rather than accepted from a socket. Unlinked in
     * uvhttp_connection_free_resources. */
    c->registry_next = server->connections;
    server->connections = c;

    *conn = c;
    return UVHTTP_OK;
}

void uvhttp_connection_free(uvhttp_connection_t* conn) {
    if (!conn) {
        return;
    }

    /* Prevent double free */
    if (conn->freed) {
        return;
    }

    /* Check if handles are being closed asynchronously */
    if (conn->close_pending > 0) {
        /* Handles are being closed asynchronously by uvhttp_connection_close.
         * on_handle_close callback will handle the actual free.
         * Don't set freed flag here, let on_handle_close handle it. */
        return;
    }

    /* If handles are not closed yet, use async close mechanism.
     * This avoids blocking the event loop with uv_run calls.
     * uvhttp_connection_close will start the async close process
     * and on_handle_close will handle the actual free.
     *
     * Important: We do NOT free resources here because:
     * 1. uvhttp_connection_close() sets close_pending > 0
     * 2. The close callbacks (on_handle_close) will be called later
     * 3. on_handle_close will call uvhttp_connection_free_resources()
     * 4. uvhttp_connection_free_resources() will free all resources
     */
    uvhttp_connection_close(conn);

    /* Do NOT set freed flag here - let the second call from on_handle_close
     * (when close_pending == 0) do the actual resource cleanup */

    /* Return immediately - on_handle_close will do the actual cleanup */
    return;
}

void uvhttp_connection_unlink_registry(uvhttp_connection_t* conn) {
    if (!conn || !conn->server) {
        return;
    }
    uvhttp_connection_t** link = &conn->server->connections;
    while (*link && *link != conn) {
        link = &(*link)->registry_next;
    }
    if (*link == conn) {
        *link = conn->registry_next;
    }
    conn->registry_next = NULL;
}

/* Internal function to free connection resources.
 * Called when all handles are closed (close_pending == 0). */
static void uvhttp_connection_free_resources(uvhttp_connection_t* conn) {
    if (!conn) {
        return;
    }

    /* Prevent double free */
    if (conn->freed) {
        return;
    }

    /* Notify embedder before any resource is freed so it can drop references
     * (e.g. qwrt pending async responses) to conn->request/response. */
    if (conn->on_destroy) {
        void (*cb)(uvhttp_connection_t*) = conn->on_destroy;
        conn->on_destroy = NULL;
        cb(conn);
    }
    /* Protocol-upgrade lifecycle: the API promises on_close when the
     * connection closes so the external protocol can release its state.
     * Fire it exactly once (clear the pointer first to guard re-entry). */
    if (conn->lifecycle) {
        /* set_lifecycle copies into an owned block; embedders may also set
         * conn->lifecycle directly (a borrowed pointer). Never mutate that
         * memory here. Take a local copy so firing the callback cannot be
         * re-entered through a modified on_close field, and the block stays
         * exactly as the caller left it until it is freed below. */
        uvhttp_connection_lifecycle_t life;
        memcpy(&life, conn->lifecycle, sizeof(life));
        if (life.on_close) {
            life.on_close(life.user_data);
        }
    }
#if UVHTTP_FEATURE_WEBSOCKET
    /* Any path that reaches free_resources (timeout, read error, EOF) must
     * tear down the WebSocket wrapper too. The WS-specific close path
     * (uvhttp_connection_websocket_close) already cleared both fields before
     * closing the handles, so this is a no-op there. */
    if (conn->is_websocket && conn->ws_connection) {
        uvhttp_ws_connection_t* ws_conn =
            (uvhttp_ws_connection_t*)conn->ws_connection;
        conn->ws_connection = NULL;
        conn->is_websocket = 0;
        if (conn->server) {
            uvhttp_server_ws_remove_connection(conn->server, ws_conn);
        }
        if (ws_conn->on_close) {
            ws_conn->on_close(ws_conn, 1000, "");
        }
        uvhttp_ws_connection_free(ws_conn);
    }
#endif

    /* Free read buffer */
    if (conn->read_buffer) {
        uvhttp_free(conn->read_buffer);
        conn->read_buffer = NULL;
    }

#if UVHTTP_FEATURE_TLS
    /* Free dedicated ciphertext buffer */
    if (conn->tls_cipher_buf) {
        uvhttp_free(conn->tls_cipher_buf);
        conn->tls_cipher_buf = NULL;
        conn->tls_cipher_used = 0;
        conn->tls_cipher_cap = 0;
    }
#endif

    /* Free request object and parser */
    if (conn->request) {
        uvhttp_request_cleanup(conn->request);
        uvhttp_free(conn->request);
        conn->request = NULL;
    }

    /* Free response object */
    if (conn->response) {
        uvhttp_response_cleanup(conn->response);
        uvhttp_free(conn->response);
        conn->response = NULL;
    }

    /* Free TLS context if enabled */
#if UVHTTP_FEATURE_TLS
    if (conn->ssl) {
        mbedtls_ssl_free((mbedtls_ssl_context*)conn->ssl);
        uvhttp_free(conn->ssl);
        conn->ssl = NULL;
    }
#endif

    /* Release the protocol-upgrade lifecycle callbacks (allocated by
     * uvhttp_connection_set_lifecycle) */
    if (conn->lifecycle) {
        uvhttp_free(conn->lifecycle);
        conn->lifecycle = NULL;
    }

    uvhttp_connection_unlink_registry(conn);

    /* Set freed flag */
    conn->freed = 1;

    /* Free connection structure */
    uvhttp_free(conn);
}

uvhttp_error_t uvhttp_connection_start(uvhttp_connection_t* conn) {
    if (!conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* start HTTP read - complete implementation */
    if (uv_read_start(conn->stream,
                      (uv_alloc_cb)on_alloc_buffer, (uv_read_cb)on_read) != 0) {
        UVHTTP_LOG_ERROR("Failed to start reading on connection\n");
        uvhttp_connection_close(conn);
        return UVHTTP_ERROR_CONNECTION_START;
    }

    /* TLSprocess - start TLS handshake if enabled */
    if (conn->tls_enabled) {
        uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_TLS_HANDSHAKE);
        uvhttp_error_t result = uvhttp_connection_tls_handshake_func(conn);
        if (result == UVHTTP_ERROR_TLS_WANT_READ ||
            result == UVHTTP_ERROR_TLS_WANT_WRITE) {
            /* TLS handshake in progress, wait for more data */
            UVHTTP_LOG_DEBUG("TLS handshake in progress, waiting for data\n");
            return UVHTTP_OK;
        } else if (result != UVHTTP_OK) {
            UVHTTP_LOG_ERROR("TLS handshake failed\n");
            uvhttp_connection_close(conn);
            return UVHTTP_ERROR_CONNECTION_START;
        }
        /* TLS handshake completed successfully */
        uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_HTTP_READING);
        UVHTTP_LOG_DEBUG("TLS handshake completed\n");
    } else {
        uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_HTTP_READING);
    }

    return UVHTTP_OK;
}

/* Handle close callback (general) */
static void on_handle_close(uv_handle_t* handle) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)handle->data;
    if (!conn) {
        return;
    }

#if UVHTTP_FEATURE_TLS
    /* The writable poll runs on a dup of the socket fd; libuv does not close
     * the fd it was given, so release the dup here. */
    if (handle == (uv_handle_t*)&conn->tls_write_poll) {
        int poll_fd = ((uv_poll_t*)handle)->io_watcher.fd;
        if (poll_fd >= 0) {
            close(poll_fd);
            ((uv_poll_t*)handle)->io_watcher.fd = -1;
        }
    }
#endif

    /* decrease pending close handle count */
    conn->close_pending--;

    /* release connection when all handles are closed */
    if (conn->close_pending == 0) {
        /* single-threaded safe connection count decrement */
        if (conn->server && conn->counted_by_accept) {
            if (conn->server->active_connections > 0) {
                conn->server->active_connections--;
            }
            conn->counted_by_accept = 0;
        }
        /* release connection resources - safe to execute in event loop thread
         */
        uvhttp_server_t* server = conn->server;
        uvhttp_connection_free_resources(conn);
        /* Last statement: this may release the server memory itself. */
        if (server) {
            uvhttp_server_release_ref(server);
        }
    }
}

void uvhttp_connection_close(uvhttp_connection_t* conn) {
    if (!conn) {
        return;
    }
    /* Idempotent: if a close is already in progress (handles mid-close, with
     * pending on_handle_close callbacks), do not re-enter. A second close
     * previously reset close_pending to 0 here, discarding the in-flight count
     * so on_handle_close would underflow past 0 and never free the connection
     * (leak). Let the existing close sequence complete. */
    if (conn->state == UVHTTP_CONN_STATE_CLOSING && conn->close_pending > 0) {
        return;
    }

    uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_CLOSING);

    /* initialize pending close handle count */
    conn->close_pending = 0;

    /* Track how many handles were already mid-close before this call. Those
     * have pending on_handle_close callbacks that we did not initiate (and did
     * not count into close_pending); they will fire later. */
    int already_closing = 0;

    /* stop idle handle (if running) */
    if (!uv_is_closing((uv_handle_t*)&conn->idle_handle)) {
        uv_idle_stop(&conn->idle_handle);
        uv_close((uv_handle_t*)&conn->idle_handle, on_handle_close);
        conn->close_pending++;
    } else if (uv_is_closing((uv_handle_t*)&conn->idle_handle)) {
        already_closing++;
    }

    /* stop timeout timer (if running) */
    if (!uv_is_closing((uv_handle_t*)&conn->timeout_timer)) {
        uv_timer_stop(&conn->timeout_timer);
        uv_close((uv_handle_t*)&conn->timeout_timer, on_handle_close);
        conn->close_pending++;
    } else if (uv_is_closing((uv_handle_t*)&conn->timeout_timer)) {
        already_closing++;
    }

#if UVHTTP_FEATURE_TLS
    /* The writable poll is lazily created. It must be closed whenever it was
     * initialized, even if it is currently stopped: otherwise the dup fd and
     * the libuv handle leak after a successful handshake. */
    if (conn->tls_write_poll.type == UV_POLL &&
        !uv_is_closing((uv_handle_t*)&conn->tls_write_poll)) {
        uv_poll_stop(&conn->tls_write_poll);
        uv_close((uv_handle_t*)&conn->tls_write_poll, on_handle_close);
        conn->close_pending++;
        conn->tls_poll_active = 0;
    }
#endif

    /* close TCP handle */
    if (!uv_is_closing((uv_handle_t*)conn->stream)) {
        uv_close((uv_handle_t*)conn->stream, on_handle_close);
        conn->close_pending++;
    } else if (uv_is_closing((uv_handle_t*)conn->stream)) {
        already_closing++;
    }

    /* If this call initiated no closes (close_pending == 0) AND no handles were
     * already mid-close (already_closing == 0), then no on_handle_close
     * callback will ever fire for this connection and its resources would
     * never be released (leak). Free synchronously. This is safe precisely
     * because no close callback is pending to later dereference conn.
     * free_resources is idempotent (guards on conn->freed). */
    if (conn->close_pending == 0 && already_closing == 0) {
        uvhttp_connection_free_resources(conn);
    }
}

void uvhttp_connection_set_state(uvhttp_connection_t* conn,
                                 uvhttp_connection_state_t state) {
    if (conn) {
        conn->state = state;
    }
}

const char* uvhttp_connection_get_state_string(
    uvhttp_connection_state_t state) {
    switch (state) {
    case UVHTTP_CONN_STATE_NEW:
        return "NEW";
    case UVHTTP_CONN_STATE_TLS_HANDSHAKE:
        return "TLS_HANDSHAKE";
    case UVHTTP_CONN_STATE_HTTP_READING:
        return "HTTP_READING";
    case UVHTTP_CONN_STATE_HTTP_PROCESSING:
        return "HTTP_PROCESSING";
    case UVHTTP_CONN_STATE_HTTP_WRITING:
        return "HTTP_WRITING";
    case UVHTTP_CONN_STATE_PROTOCOL_UPGRADED:
        return "PROTOCOL_UPGRADED";
    case UVHTTP_CONN_STATE_CLOSING:
        return "CLOSING";
    default:
        return "UNKNOWN";
    }
}

#if UVHTTP_FEATURE_TLS
/* Retry a handshake that stalled on a full socket send buffer. The poll handle
 * is one-shot: stop it before re-entering mbedtls so a second WANT_WRITE can
 * re-arm cleanly. */
static void on_tls_writable(uv_poll_t* handle, int status, int events) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)handle->data;
    if (!conn || conn->state == UVHTTP_CONN_STATE_CLOSING) {
        return;
    }
    uv_poll_stop(handle);
    conn->tls_poll_active = 0;
    if (status < 0 || !(events & UV_WRITABLE)) {
        uvhttp_connection_close(conn);
        return;
    }
    int ret = mbedtls_ssl_handshake((mbedtls_ssl_context*)conn->ssl);
    if (ret == 0) {
        uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_HTTP_READING);
        return;
    }
    if (ret != MBEDTLS_ERR_SSL_WANT_READ && ret != MBEDTLS_ERR_SSL_WANT_WRITE) {
        UVHTTP_LOG_ERROR("TLS handshake failed after writable: %d\n", ret);
        uvhttp_connection_close(conn);
        return;
    }
    /* Still blocked: re-arm for the next writable event. */
    uv_poll_start(handle, UV_WRITABLE, on_tls_writable);
    conn->tls_poll_active = 1;
}

/* Arm a one-shot writable poll when mbedtls reports WANT_WRITE. */
static void arm_tls_writable_poll(uvhttp_connection_t* conn) {
    if (conn->tls_poll_active) {
        return;
    }
    int fd = -1;
    if (uv_fileno((uv_handle_t*)conn->stream, &fd) != 0 || fd < 0) {
        uvhttp_connection_close(conn);
        return;
    }
    if (conn->tls_write_poll.type != UV_POLL) {
        /* uv_poll cannot share a socket fd with the uv_tcp handle that owns
         * it (uv_poll_init_socket fails with UV_EEXIST). Poll a dup instead:
         * same socket, different fd number, closed with the poll handle. */
        int poll_fd = dup(fd);
        if (poll_fd < 0) {
            uvhttp_connection_close(conn);
            return;
        }
        if (uv_poll_init_socket(uv_handle_get_loop((uv_handle_t*)conn->stream),
                                &conn->tls_write_poll,
                                (uv_os_sock_t)poll_fd) != 0) {
            close(poll_fd);
            uvhttp_connection_close(conn);
            return;
        }
        conn->tls_write_poll.data = conn;
    }
    uv_poll_start(&conn->tls_write_poll, UV_WRITABLE, on_tls_writable);
    conn->tls_poll_active = 1;
}
#endif

uvhttp_error_t uvhttp_tls_map_handshake_result(int ret) {
    if (ret == 0) {
        return UVHTTP_OK;
    }
    if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return UVHTTP_ERROR_TLS_WANT_WRITE;
    }
    if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
        return UVHTTP_ERROR_TLS_WANT_READ;
    }
    return UVHTTP_ERROR_TLS_HANDSHAKE;
}

uvhttp_error_t uvhttp_connection_tls_handshake_func(uvhttp_connection_t* conn) {
#if UVHTTP_FEATURE_TLS
    if (!conn || !conn->server || !conn->server->tls_ctx) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Initialize SSL context if not already initialized */
    if (!conn->ssl) {
        /* Create SSL context from TLS context */
        mbedtls_ssl_context* ssl = uvhttp_tls_create_ssl(conn->server->tls_ctx);
        if (!ssl) {
            return UVHTTP_ERROR_TLS_INIT;
        }

        /* Setup SSL with custom BIO callbacks */
        mbedtls_ssl_set_bio(ssl, conn, mbedtls_bio_send, mbedtls_bio_recv,
                            NULL);

        conn->ssl = ssl;
    }

    /* Perform TLS handshake */
    int ret = mbedtls_ssl_handshake((mbedtls_ssl_context*)conn->ssl);
    if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        arm_tls_writable_poll(conn);
    }
    return uvhttp_tls_map_handshake_result(ret);
#else
    if (!conn || !conn->server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    return UVHTTP_ERROR_NOT_SUPPORTED;
#endif
}

uvhttp_error_t uvhttp_connection_tls_read(uvhttp_connection_t* conn) {
#if UVHTTP_FEATURE_TLS
    if (!conn || !conn->ssl || !conn->read_buffer) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Read decrypted data from TLS */
    int ret = mbedtls_ssl_read((mbedtls_ssl_context*)conn->ssl,
                               (unsigned char*)conn->read_buffer,
                               conn->read_buffer_size);
    if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return UVHTTP_ERROR_TLS_WANT_READ;
    } else if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
        return UVHTTP_ERROR_CONNECTION_CLOSE;
    } else if (ret < 0) {
        char error_buf[256];
        mbedtls_strerror(ret, error_buf, sizeof(error_buf));
        UVHTTP_LOG_ERROR("TLS read failed: %s\n", error_buf);
        return UVHTTP_ERROR_TLS_READ;
    }

    conn->read_buffer_used = ret;
    return UVHTTP_OK;
#else
    if (!conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    return UVHTTP_ERROR_NOT_SUPPORTED;
#endif
}

void uvhttp_connection_tls_cleanup(uvhttp_connection_t* conn) {
#if UVHTTP_FEATURE_TLS
    if (!conn) {
        return;
    }

    /* Free SSL context */
    if (conn->ssl) {
        mbedtls_ssl_free((mbedtls_ssl_context*)conn->ssl);
        uvhttp_free(conn->ssl);
        conn->ssl = NULL;
    }
#else
    (void)conn;
#endif
}

uvhttp_error_t uvhttp_connection_start_tls_handshake(
    uvhttp_connection_t* conn) {
    return uvhttp_connection_tls_handshake_func(conn);
}

uvhttp_error_t uvhttp_connection_tls_write(uvhttp_connection_t* conn,
                                           const void* data, size_t len) {
#if UVHTTP_FEATURE_TLS
    if (!conn || !conn->ssl || !data) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Write data through TLS. mbedtls_ssl_write may make partial progress
     * (ret > 0 but ret < remaining) or stall on a full kernel buffer
     * (WANT_WRITE from uv_try_write in the bio send callback), so loop until
     * everything is flushed. Short sleeps avoid nested uv_run reentry in the
     * single-threaded embedding. */
    const unsigned char* p = (const unsigned char*)data;
    size_t remaining = len;
    int retries = 0;

    while (remaining > 0) {
        int ret =
            mbedtls_ssl_write((mbedtls_ssl_context*)conn->ssl, p, remaining);
        if (ret > 0) {
            p += ret;
            remaining -= ret;
            retries = 0;
            continue;
        }
        if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
            ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
            if (++retries > 200) {
                return UVHTTP_ERROR_TLS_WANT_WRITE;
            }
            struct timespec ts;
            ts.tv_sec = 0;
            ts.tv_nsec = 1000000; /* 1ms */
            nanosleep(&ts, NULL);
            continue;
        }
        char error_buf[256];
        mbedtls_strerror(ret, error_buf, sizeof(error_buf));
        UVHTTP_LOG_ERROR("TLS write failed: %s\n", error_buf);
        return UVHTTP_ERROR_TLS_WRITE;
    }

    return UVHTTP_OK;
#else
    if (!conn || !data) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    (void)len;
    return UVHTTP_ERROR_NOT_SUPPORTED;
#endif
}

/* idle callback function for safe read restart

 * Execute in next event loop, avoid direct state manipulation in write complete
 callback */
static void on_idle_restart_read(uv_idle_t* handle) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)handle->data;
    if (!conn) {
        return;
    }

    // stopidlehandle
    uv_idle_stop(handle);

    // checkconnectionstate
    if (conn->state == UVHTTP_CONN_STATE_CLOSING) {
        return;
    }

    // execute connection restart
    if (uvhttp_connection_restart_read(conn) != 0) {
        // restart failed, close connection
        uvhttp_connection_close(conn);
        return;
    }

    /* A pipelined request paused the parser; its bytes were preserved in
     * read_buffer and restart_read just reset the parse state. Parse them
     * now - no new socket data may arrive to trigger on_read. */
    if (conn->read_buffer_used > 0) {
        process_http_buffer(conn);
    }
}

// start safe connection reuse
uvhttp_error_t uvhttp_connection_schedule_restart_read(
    uvhttp_connection_t* conn) {
    if (!conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* If the connection is already closing, the close path has stopped the
     * idle handle. Starting it again would resurrect a handle on a connection
     * about to be freed, and on_idle_restart_read would fire on freed memory
     * (heap-use-after-free). Nothing left to restart. */
    if (conn->state == UVHTTP_CONN_STATE_CLOSING) {
        return UVHTTP_OK;
    }

    // use idle handle to safely restart read in next event loop
    conn->idle_handle.data = conn;

    if (uv_idle_start(&conn->idle_handle, on_idle_restart_read) != 0) {
        UVHTTP_LOG_ERROR(
            "Failed to start idle handle for connection restart\n");
        return UVHTTP_ERROR_IO_ERROR;
    }

    return UVHTTP_OK;
}

#if UVHTTP_FEATURE_WEBSOCKET

/* WebSocket data read callback
 * Use this callback to process WebSocket framed data after WebSocket handshake
 * succeeds
 */
static void on_websocket_read(uv_stream_t* stream, ssize_t nread,
                              const uv_buf_t* buf) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)stream->data;
    if (!conn || !conn->ws_connection) {
        return;
    }

    if (nread < 0) {
        if (nread != UV_EOF) {
            UVHTTP_LOG_ERROR("WebSocket read error: %s\n", uv_strerror(nread));
        }
        uvhttp_connection_websocket_close(conn);
        return;
    }

    if (nread == 0) {
        return;
    }

    /* processWebSocketframedata */
    uvhttp_ws_connection_t* ws_conn =
        (uvhttp_ws_connection_t*)conn->ws_connection;
    int result = 0;
#    if UVHTTP_FEATURE_TLS
    if (conn->tls_enabled && conn->ssl && conn->tls_cipher_buf) {
        /* TLS: buf->base points into tls_cipher_buf (ciphertext). Track the
         * fill level (on_alloc_buffer handed uv the space, but the read
         * callback must advance tls_cipher_used) then decrypt into
         * read_buffer (plaintext) before handing frames to the WS parser. */
        if (conn->tls_cipher_used == conn->tls_cipher_cap) {
            /* Buffer was full when libuv allocated: it handed a 1-byte
             * scratch window. Drain consumable records, then copy the byte
             * in. The HTTP path does the same in on_read; without it the
             * ciphertext buffer would be over-run by one byte. */
            if (tls_decrypt_pending(conn, 0) != 0) {
                return;
            }
            if (conn->tls_cipher_used == conn->tls_cipher_cap) {
                UVHTTP_LOG_ERROR(
                    "TLS ciphertext buffer full and not drainable\n");
                uvhttp_connection_websocket_close(conn);
                return;
            }
            memcpy(conn->tls_cipher_buf + conn->tls_cipher_used, buf->base, 1);
            conn->tls_cipher_used += 1;
        } else {
            conn->tls_cipher_used += (size_t)nread;
        }
        for (;;) {
            int ret = mbedtls_ssl_read((mbedtls_ssl_context*)conn->ssl,
                                       (unsigned char*)conn->read_buffer,
                                       conn->read_buffer_size);
            if (ret == MBEDTLS_ERR_SSL_WANT_READ ||
                ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
                break;
            } else if (ret == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                uvhttp_connection_websocket_close(conn);
                return;
            } else if (ret < 0) {
                char error_buf[256];
                mbedtls_strerror(ret, error_buf, sizeof(error_buf));
                UVHTTP_LOG_ERROR("TLS read error: %s\n", error_buf);
                uvhttp_connection_websocket_close(conn);
                return;
            } else if (ret == 0) {
                break; /* no more plaintext available */
            }
            /* Feed each decrypted chunk to the WS parser immediately.
             * Accumulating up to read_buffer_size (16KB) and stopping leaves
             * plaintext stuck inside mbedtls once the peer has sent everything
             * and no further socket reads arrive — large frames (>16KB) then
             * never complete and the client stalls. The WS parser buffers
             * partial frames across chunks, so per-chunk delivery is safe and
             * frame-size independent. */
            result = uvhttp_ws_process_data(
                ws_conn, (const uint8_t*)conn->read_buffer, (size_t)ret);
            if (result != 0) {
                break; /* fall through to the M5 error handling below */
            }
        }
    } else
#    endif
    {
        result =
            uvhttp_ws_process_data(ws_conn, (const uint8_t*)buf->base, nread);
    }
    if (result == 0) {
        /* A valid frame is activity: keep the idle timer from firing on a
         * long-lived WebSocket that is otherwise healthy. */
        uvhttp_connection_refresh_timeout(conn);
    }
    if (result != 0) {
        UVHTTP_LOG_ERROR("WebSocket data processing failed: %d\n", result);
        int ws_code = ws_close_code_for_error((uvhttp_error_t)result);
        /* Give the embedder's error handler the reason before the close
         * callback runs. */
        on_websocket_error(ws_conn, ws_code,
                           uvhttp_error_string((uvhttp_error_t)result));
        /* RFC 6455 §7.1.7: on a protocol error, send a Close frame with the
         * matching status (1002 protocol error, 1007 invalid payload data,
         * 1011 internal error) before tearing down the TCP connection
         * (review M5). Best effort — send_frame may itself fail if the
         * socket is already broken. */
        uvhttp_ws_close(NULL, ws_conn, ws_code,
                        ws_code == 1007 ? "invalid payload" : "protocol error");
        uvhttp_connection_websocket_close(conn);
    }
}

/* WebSocketconnectionclosecallback */
static int on_websocket_close(uvhttp_ws_connection_t* ws_conn, int code,
                              const char* reason) {
    if (!ws_conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* get connection object and user handler from wrapper */
    uvhttp_ws_wrapper_t* wrapper = (uvhttp_ws_wrapper_t*)ws_conn->user_data;
    if (!wrapper || !wrapper->conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* call user-registered close callback */
    if (wrapper->user_handler && wrapper->user_handler->on_close) {
        int result = wrapper->user_handler->on_close(ws_conn);
        if (result != 0) {
            UVHTTP_LOG_ERROR("User on_close callback failed: %d\n", result);
        }
    }

    /* release wrapper */
    uvhttp_free(wrapper);
    ws_conn->user_data = NULL;

    (void)code;
    (void)reason;
    return UVHTTP_OK;
}

/* WebSocketerrorcallback */
static int on_websocket_error(uvhttp_ws_connection_t* ws_conn, int error_code,
                              const char* error_msg) {
    if (!ws_conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    UVHTTP_LOG_ERROR("WebSocket error: %s (code: %d)\n", error_msg, error_code);

    /* get user handler from wrapper */
    uvhttp_ws_wrapper_t* wrapper = (uvhttp_ws_wrapper_t*)ws_conn->user_data;
    if (wrapper && wrapper->user_handler) {
        /* call user-registered error callback */
        if (wrapper->user_handler->on_error) {
            int result =
                wrapper->user_handler->on_error(ws_conn, error_code, error_msg);
            if (result != 0) {
                UVHTTP_LOG_ERROR("User on_error callback failed: %d\n", result);
            }
            return result;
        }
    }

    return UVHTTP_ERROR_IO_ERROR;
}

/* WebSocketmessagecallback */
static int on_websocket_message(uvhttp_ws_connection_t* ws_conn,
                                const char* data, size_t len, int opcode) {
    if (!ws_conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* update connection activity time */
    uvhttp_ws_wrapper_t* wrapper = (uvhttp_ws_wrapper_t*)ws_conn->user_data;
    if (wrapper && wrapper->conn && wrapper->conn->server) {
        uvhttp_server_ws_update_activity(wrapper->conn->server, ws_conn);
    }

    /* get user handler from wrapper */
    if (!wrapper || !wrapper->user_handler) {
        /* no user handler, ignore message */
        return UVHTTP_OK;
    }

    /* call user-registered message callback */
    if (wrapper->user_handler->on_message) {
        int result =
            wrapper->user_handler->on_message(ws_conn, data, len, opcode);
        if (result != 0) {
            UVHTTP_LOG_ERROR("User on_message callback failed: %d\n", result);
            return result;
        }
    }

    return UVHTTP_OK;
}

/* processWebSockethandshake
 * call after handshake response send, create WebSocket connection object and
 * set callback
 */
static int switch_to_websocket_impl(uvhttp_connection_t* conn);

uvhttp_error_t uvhttp_connection_handle_websocket_handshake(
    uvhttp_connection_t* conn, const char* ws_key) {
    if (!conn || !ws_key) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* getrequestpath */
    const char* path = conn->request ? conn->request->url : NULL;
    if (!path) {
        UVHTTP_LOG_ERROR(
            "Failed to get request path for WebSocket handshake\n");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* find user-registered WebSocket handler */
    uvhttp_ws_handler_t* user_handler = NULL;
    if (conn->server) {
        user_handler = uvhttp_server_find_ws_handler(conn->server, path);
    }

    if (!user_handler) {
        UVHTTP_LOG_WARN("No WebSocket handler found for path: %s\n", path);
        /* continue creating connection, but use default callback */
    }

    /* get TCP file descriptor */
    int fd = 0;
    if (uv_fileno((uv_handle_t*)conn->stream, &fd) != 0) {
        UVHTTP_LOG_ERROR(
            "Failed to get file descriptor for WebSocket connection\n");
        return UVHTTP_ERROR_IO_ERROR;
    }

    /* create WebSocket connection object. Pass the TLS context so WS frame
     * writes go through mbedtls (encrypted); passing NULL makes send_frame
     * fall back to raw send() and leak plaintext frames onto the TLS socket. */
    uvhttp_ws_connection_t* ws_conn =
        uvhttp_ws_connection_create(fd, conn->ssl, 1,
                                    uvhttp_server_get_config(conn->server));
    if (!ws_conn) {
        UVHTTP_LOG_ERROR("Failed to create WebSocket connection object\n");
        return UVHTTP_ERROR_IO_ERROR;
    }

    /* save WebSocket Key (for verification) */
    uvhttp_safe_strncpy(ws_conn->client_key, ws_key,
                        sizeof(ws_conn->client_key));

    /* create wrapper to save connection object and user handler */
    uvhttp_ws_wrapper_t* wrapper = uvhttp_alloc(sizeof(uvhttp_ws_wrapper_t));
    if (!wrapper) {
        UVHTTP_LOG_ERROR("Failed to allocate WebSocket wrapper\n");
        uvhttp_ws_connection_free(ws_conn);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    wrapper->conn = conn;
    wrapper->user_handler = user_handler;

    /* set wrapper as WebSocket connection's user_data */
    ws_conn->user_data = wrapper;

    /* set callback function (internal callback will call user callback) */
    uvhttp_ws_set_callbacks(ws_conn, on_websocket_message, on_websocket_close,
                            on_websocket_error);

    /* save to connection object */
    conn->ws_connection = ws_conn;
    conn->is_websocket = 1;

    /* Server-side handshake is complete: transition the WebSocket connection
     * to OPEN so ws_send (which validates state == OPEN) works from
     * on_connect onward. uvhttp_ws_connection_create leaves it at CONNECTING
     * and nothing in the server handshake path sets it to OPEN. */
    ws_conn->state = UVHTTP_WS_STATE_OPEN;

    /* call user-registered connection callback */
    if (user_handler && user_handler->on_connect) {
        int result = user_handler->on_connect(ws_conn);
        if (result != 0) {
            UVHTTP_LOG_ERROR("User on_connect callback failed: %d\n", result);
            /* connectioncallbackfailure, closeconnection */
            uvhttp_connection_websocket_close(conn);
            return UVHTTP_ERROR_IO_ERROR;
        }
    }

    /* switch to WebSocket data read pattern. On failure the connection has
     * been closed (and may already be freed), so returning is the only safe
     * option: registering it in the manager or reading conn->server would be
     * a use-after-free. */
    if (switch_to_websocket_impl(conn) != 0) {
        return UVHTTP_ERROR_IO_ERROR;
    }

    /* add to connection manager */
    if (conn->server) {
        uvhttp_server_ws_add_connection(conn->server, ws_conn, path);
    }

    UVHTTP_LOG_DEBUG("WebSocket handshake completed for path: %s\n", path);
    return UVHTTP_OK;
}

/* switch to WebSocket data process pattern
 * stopHTTPread, startWebSocketframeread
 */
static int switch_to_websocket_impl(uvhttp_connection_t* conn) {
    if (!conn) {
        return -1;
    }

    /* Guard against re-entering a connection that is already closing. If the
     * connection is in CLOSING (triggered earlier by a failed uv_read_start ->
     * uvhttp_connection_close), its handle is already uv_close'd and
     * close_pending > 0, with in-flight on_handle_close callbacks not yet all
     * dispatched. Continuing here would let conn->state=HTTP_PROCESSING below
     * overwrite CLOSING, defeating uvhttp_connection_close's idempotency guard
     * (state==CLOSING && close_pending>0); close_pending would be reset to 0,
     * the in-flight callbacks would underflow the counter to a negative value,
     * uvhttp_connection_free_resources would never run, and the connection
     * would leak. Return immediately: neither overwrite the state nor call
     * uv_read_stop/uv_read_start on a handle that is being closed. */
    if (conn->state == UVHTTP_CONN_STATE_CLOSING) {
        return -1;
    }

    /* stopHTTPread */
    uv_read_stop(conn->stream);

    /* updateconnectionstate */
    conn->state = UVHTTP_CONN_STATE_HTTP_PROCESSING;

    /* startWebSocketdataread */
    if (uv_read_start(conn->stream, on_alloc_buffer,
                      on_websocket_read) != 0) {
        UVHTTP_LOG_ERROR("Failed to start WebSocket reading\n");
        /* Closes the connection; its close callbacks may free conn before
         * this function returns (mock libuv runs them synchronously), so the
         * caller must not touch conn again. */
        uvhttp_connection_close(conn);
        return -1;
    }

    UVHTTP_LOG_DEBUG("Switched to WebSocket mode for connection\n");
    return 0;
}

void uvhttp_connection_switch_to_websocket(uvhttp_connection_t* conn) {
    (void)switch_to_websocket_impl(conn);
}

/* closeWebSocketconnection */
void uvhttp_connection_websocket_close(uvhttp_connection_t* conn) {
    if (!conn) {
        return;
    }

    /* remove from connection manager */
    if (conn->server && conn->ws_connection) {
        uvhttp_server_ws_remove_connection(
            conn->server, (uvhttp_ws_connection_t*)conn->ws_connection);
    }

    /* release WebSocket connection object. Fire the close callback chain
     * first (it runs the user on_close handler and frees the wrapper) —
     * the TLS error/EOF path reaches this function directly and was
     * previously skipping it, leaking the wrapper and leaving embedders'
     * per-connection state (e.g. qwrt ws_entry) dangling. */
    if (conn->ws_connection) {
        uvhttp_ws_connection_t* ws_conn =
            (uvhttp_ws_connection_t*)conn->ws_connection;
        if (ws_conn->on_close) {
            ws_conn->on_close(ws_conn, 1000, "");
        }
        uvhttp_ws_connection_free(ws_conn);
        conn->ws_connection = NULL;
    }

    conn->is_websocket = 0;

    /* close underlying TCP connection */
    uvhttp_connection_close(conn);
}

#endif /* UVHTTP_FEATURE_WEBSOCKET */
/* Single source of truth for the idle timeout in milliseconds. */
static uint64_t connection_timeout_ms(uvhttp_connection_t* conn) {
    int seconds = UVHTTP_CONNECTION_TIMEOUT_DEFAULT;
    const uvhttp_config_t* cfg = uvhttp_server_get_config(conn->server);
    if (cfg) {
        seconds = cfg->connection_timeout;
    }
    return (uint64_t)seconds * 1000;
}

static void connection_timeout_cb(uv_timer_t* handle);

/* Refresh the idle timeout after activity. The timer is started once at
 * accept with repeat=0, so without this a busy keep-alive connection (or a
 * long-lived WebSocket) is closed at a fixed age from accept — contradicting
 * the documented idle-timeout semantics. Re-arming with uv_timer_start is
 * safe on an already-active timer (libuv stops and restarts it). */
void uvhttp_connection_refresh_timeout(uvhttp_connection_t* conn) {
    if (!conn || !conn->server ||
        uv_is_closing((uv_handle_t*)&conn->timeout_timer)) {
        return;
    }
    (void)uv_timer_start(&conn->timeout_timer, connection_timeout_cb,
                         connection_timeout_ms(conn), 0);
}

/* connectiontimeoutcallbackfunction */
static void connection_timeout_cb(uv_timer_t* handle) {
    uvhttp_connection_t* conn = (uvhttp_connection_t*)handle->data;
    if (!conn || !conn->server) {
        return;
    }

    /* trigger application layer timeout statistics callback */
    uint64_t timeout_ms = connection_timeout_ms(conn);
    if (conn->server->timeout_callback) {
        conn->server->timeout_callback(
            conn->server, conn, timeout_ms,
            conn->server->timeout_callback_user_data);
    }

    UVHTTP_LOG_WARN("Connection timeout, closing connection...\n");
    uvhttp_connection_close(conn);
}

/* start connection timeout timer */
uvhttp_error_t uvhttp_connection_start_timeout(uvhttp_connection_t* conn) {
    if (!conn || !conn->server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* stop old timer (if exists) */
    if (!uv_is_closing((uv_handle_t*)&conn->timeout_timer)) {
        uv_timer_stop(&conn->timeout_timer);
    }

    /* start timer */
    if (uv_timer_start(&conn->timeout_timer, connection_timeout_cb,
                       connection_timeout_ms(conn), 0) != 0) {
        UVHTTP_LOG_ERROR("Failed to start connection timeout timer\n");
        return UVHTTP_ERROR_CONNECTION_TIMEOUT;
    }

    return UVHTTP_OK;
}

/* start connection timeout timer (custom timeout time) */
uvhttp_error_t uvhttp_connection_start_timeout_custom(uvhttp_connection_t* conn,
                                                      int timeout_seconds) {
    if (!conn || !conn->server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* verifytimeouttimerange */
    if (timeout_seconds < UVHTTP_CONNECTION_TIMEOUT_MIN ||
        timeout_seconds > UVHTTP_CONNECTION_TIMEOUT_MAX) {
        UVHTTP_LOG_ERROR("Invalid timeout value: %d seconds\n",
                         timeout_seconds);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* check integer overflow */
    if (timeout_seconds > INT_MAX / 1000) {
        UVHTTP_LOG_ERROR("Timeout value too large: %d seconds\n",
                         timeout_seconds);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* stop old timer (if exists) */
    if (!uv_is_closing((uv_handle_t*)&conn->timeout_timer)) {
        uv_timer_stop(&conn->timeout_timer);
    }

    /* start timer */
    if (uv_timer_start(&conn->timeout_timer, connection_timeout_cb,
                       timeout_seconds * 1000, 0) != 0) {
        UVHTTP_LOG_ERROR("Failed to start connection timeout timer\n");
        return UVHTTP_ERROR_CONNECTION_TIMEOUT;
    }

    return UVHTTP_OK;
}
