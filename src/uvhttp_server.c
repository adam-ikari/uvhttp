/*
 * UVHTTP server module
 *
 * Provides core HTTP server functionality including connection management,
 * request routing, and response processing
 * Implements high-performance asynchronous I/O based on libuv event-driven
 * architecture
 */

#include "uvhttp_server.h"

#include "uvhttp_allocator.h"
#include "uvhttp_config.h"
#include "uvhttp_connection.h"
#include "uvhttp_constants.h"
#include "uvhttp_context.h"
#include "uvhttp_error.h"
#include "uvhttp_error_handler.h"
#include "uvhttp_error_helpers.h"
#include "uvhttp_features.h"
#include "uvhttp_logging.h"
#include "uvhttp_protocol_upgrade.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_response_internal.h"
#include "uvhttp_router.h"
#include "uvhttp_tls.h"
#include "uvhttp_utils.h"

#include <netinet/tcp.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <uv.h>

#if UVHTTP_FEATURE_WEBSOCKET
#    include "uvhttp_websocket.h"
#endif

#if UVHTTP_FEATURE_COMPRESSION
#    include "uvhttp_gzip_cache.h"
#endif

// WebSocket route entry forward declaration
#if UVHTTP_FEATURE_WEBSOCKET
typedef struct ws_route_entry {
    char* path;
    uvhttp_ws_handler_t handler;
    struct ws_route_entry* next;
} ws_route_entry_t;
#endif

/**
 * 503 response write completion callback function
 *
 * Handle cleanup after sending 503 Service Unavailable response
 *
 * @param req write request object
 * @param status write operation state
 */
/* The 503 body is built per rejection (it carries a Date), so the buffer must
 * outlive on_connection: it lives in the same allocation as the write request
 * and is released with it in the completion callback. */
typedef struct {
    uv_write_t req;
    char data[256];
} uvhttp_503_write_t;

static void write_503_response_cb(uv_write_t* req, int status) {
    /* The temp_client uv_tcp_t that received this 503 response is stashed in
     * req->data by on_connection. It is not tracked anywhere else, so we must
     * close and free it here; otherwise it (and libuv-internal peer info)
     * leaks. Read it before uvhttp_handle_write_error frees req. */
    uv_stream_t* temp_client = (uv_stream_t*)req->data;
    uvhttp_handle_write_error(req, status, "503_response");
    if (temp_client) {
        if (!uv_is_closing((uv_handle_t*)temp_client)) {
            uv_close((uv_handle_t*)temp_client, (uv_close_cb)uvhttp_free);
        } else {
            uvhttp_free(temp_client);
        }
    }
}

/**
 * Single-threaded event-driven connection processing callback
 *
 * This is the core callback function of libuv event loop, processes all new
 * connections Single-threaded model advantages: no locks needed, data access is
 * safe, execution stream is predictable
 *
 * @param server_handle server handle
 * @param status connection state
 */
/* Close whichever listen handle this server uses (TCP or Unix). */
void uvhttp_server_release_ref(uvhttp_server_t* server);
void uvhttp_server_release_handle_cb(uv_handle_t* handle);

static void on_listen_close(uv_handle_t* handle) {
    uvhttp_server_t* server = (uvhttp_server_t*)handle->data;
    if (!server) {
        return;
    }
    server->listen_close_outstanding = 0;
    uvhttp_server_release_ref(server);
}

/* Close the listen handle exactly once.
 * Returns 1 when its close callback is (now or already) outstanding, 0 when
 * the handle is fully closed - the deferred-release accounting in
 * uvhttp_server_free needs to know which. */
static int close_listen_handle(uvhttp_server_t* server) {
    uv_handle_t* h = server->is_unix ? (uv_handle_t*)&server->unix_handle
                                    : (uv_handle_t*)&server->tcp_handle;
    if (server->listen_close_outstanding) {
        return 1;
    }
    if (uv_is_closing(h)) {
        /* Closed earlier with this same callback: the callback already ran. */
        return 0;
    }
    server->listen_close_outstanding = 1;
    uv_close(h, on_listen_close);
    return 1;
}

static void on_connection(uv_stream_t* server_handle, int status) {
    UVHTTP_LOG_DEBUG("on_connection called with status: %d\n", status);

    if (status < 0) {
        uvhttp_log_safe_error(status, "connection_accept", NULL);
        return;
    }

    if (!server_handle || !server_handle->data) {
        UVHTTP_LOG_ERROR("Invalid server handle or data\n");
        return;
    }

    uvhttp_server_t* server = (uvhttp_server_t*)server_handle->data;
    /* uvhttp_server_free is in progress: the accepted socket is dropped when
     * the listen handle closes; do not create a connection nobody counts. */
    if (server->freed) {
        return;
    }
#if UVHTTP_FEATURE_TLS
    UVHTTP_LOG_DEBUG("Server TLS enabled: %d\n", server->tls_enabled);
#else
    UVHTTP_LOG_DEBUG("Server TLS disabled (feature not compiled)\n");
#endif

    /* One channel: the config installed on the context. No fallback chain
     * between two fields whose values could disagree. */
    size_t max_connections = server->max_connections;
    const uvhttp_config_t* cfg = uvhttp_server_get_config(server);
    if (cfg) {
        max_connections = cfg->max_connections;
    }

    if (server->active_connections >= max_connections) {
        UVHTTP_LOG_WARN("Connection limit reached: %zu/%zu\n",
                        server->active_connections, (size_t)max_connections);
        /* Create temporary connection to send 503 response. Its type must
         * match the listener, so a Unix server accepts a pipe client. */
        uv_stream_t* temp_client;
        if (server->is_unix) {
            uv_pipe_t* pipe = uvhttp_alloc(sizeof(uv_pipe_t));
            if (!pipe) {
                uvhttp_handle_memory_failure("temporary_client_allocation",
                                             NULL, NULL);
                return;
            }
            if (uv_pipe_init(server->loop, pipe, 0) != 0) {
                UVHTTP_LOG_ERROR("Failed to initialize temporary client\n");
                uvhttp_free(pipe);
                return;
            }
            temp_client = (uv_stream_t*)pipe;
        } else {
            uv_tcp_t* tcp = uvhttp_alloc(sizeof(uv_tcp_t));
            if (!tcp) {
                uvhttp_handle_memory_failure("temporary_client_allocation",
                                             NULL, NULL);
                return;
            }
            if (uv_tcp_init(server->loop, tcp) != 0) {
                UVHTTP_LOG_ERROR("Failed to initialize temporary client\n");
                uvhttp_free(tcp);
                return;
            }
            temp_client = (uv_stream_t*)tcp;
        }

        if (uv_accept(server_handle, temp_client) == 0) {
            /* Send HTTP 503 response - use static constants to avoid repeated
             * allocation */
                /* RFC 9110 §6.6.1: an origin server must date every response
                 * except 1xx, and this one is generated outside the response
                 * builder. */
                char date[64] = "";
                time_t now = time(NULL);
                struct tm tm_buf;
                if (now != (time_t)-1 && gmtime_r(&now, &tm_buf)) {
                    strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S GMT",
                             &tm_buf);
                }
                uvhttp_503_write_t* w = uvhttp_alloc(sizeof(*w));
                if (!w) {
                    UVHTTP_LOG_ERROR(
                        "Failed to allocate write request for 503 response\n");
                    uv_close((uv_handle_t*)temp_client,
                             (uv_close_cb)uvhttp_free);
                    return;
                }
                int n = snprintf(w->data, sizeof(w->data),
                                 UVHTTP_VERSION_1_1
                                 " 503 Service Unavailable\r\n"
                                 "Date: %s\r\n"
                                 "Content-Type: text/plain\r\n"
                                 "Content-Length: " UVHTTP_STRINGIFY(
                                     UVHTTP_503_RESPONSE_CONTENT_LENGTH)
                                 "\r\n"
                                 "Connection: close\r\n"
                                 "\r\n"
                                 "Service Unavailable",
                                 date);
                if (n < 0 || (size_t)n >= sizeof(w->data)) {
                    uvhttp_free(w);
                    uv_close((uv_handle_t*)temp_client,
                             (uv_close_cb)uvhttp_free);
                    return;
                }
                uv_buf_t buf = uv_buf_init(w->data, (unsigned int)n);

                /* Stash temp_client on the write request so
                 * write_503_response_cb can close+free it after the response is
                 * flushed. */
                w->req.data = temp_client;

                int write_result =
                    uv_write(&w->req, (uv_stream_t*)temp_client, &buf, 1,
                             write_503_response_cb);
                if (write_result < 0) {
                    /* Use uv_strerror_r, not uv_strerror: consistent with
                     * uvhttp_error_helpers.c, which documents that uv_strerror
                     * can leak (via uv__strdup) for status values outside the
                     * libuv errno map. uv_strerror_r writes into a caller
                     * buffer and never allocates. */
                    char err_desc[UVHTTP_ERROR_CONTEXT_BUFFER_SIZE];
                    uv_strerror_r(write_result, err_desc, sizeof(err_desc));
                    UVHTTP_LOG_ERROR("Failed to send 503 response: %s\n",
                                     err_desc);
                    // If write failure, immediately release the request and
                    // close connection
                    uvhttp_free(w);
                    uv_close((uv_handle_t*)temp_client,
                             (uv_close_cb)uvhttp_free);
                    return;
                }
        } else {
            UVHTTP_LOG_ERROR("Failed to accept temporary connection\n");
            /* uv_close, not uvhttp_free: temp_client was initialized via
             * uv_tcp_init, so it is registered in the loop's handle queue.
             * Freeing the memory directly leaves a dangling pointer in the
             * queue -> use-after-free on the next uv_run / uv_loop_close.
             * uv_close drops it from the queue and frees it via the close
             * callback. */
            uv_close((uv_handle_t*)temp_client, (uv_close_cb)uvhttp_free);
        }

        return;
    }

    /* Create new connection object - single-threaded allocation, no
     * synchronization needed */
    uvhttp_connection_t* conn = NULL;
    uvhttp_error_t conn_result = uvhttp_connection_new(server, &conn);
    if (conn_result != UVHTTP_OK) {
        return;
    }

    /* Count the connection BEFORE accept: the failure path below goes
     * uvhttp_connection_free -> uvhttp_connection_close -> on_handle_close,
     * which decrements active_connections unconditionally. Incrementing only
     * after a successful accept left failure-path decrements unpaired,
     * underflowing the size_t counter (-> SIZE_MAX) and locking the server
     * into a permanent 503 "connection limit reached" state. */
    server->active_connections++;
    conn->counted_by_accept = 1;

    /* acceptconnection */
    int accept_result =
        uv_accept(server_handle, conn->stream);

    if (accept_result != 0) {
        UVHTTP_LOG_ERROR("Failed to accept connection: %d\n", accept_result);
        /* free -> close -> on_handle_close pairs the increment above */
        uvhttp_connection_free(conn);
        return;
    }

    if (server->context) {
        server->context->total_connections++;
    }

    UVHTTP_LOG_DEBUG("Connection accepted, TLS enabled: %d\n",
                     conn->tls_enabled);

    /* Request and response objects have been initialized when connection was
     * created */

    /* Start connection process (TLS handshake or HTTP read)
     * All subsequent processes are done asynchronously through libuv callback
     * in event loop */
    UVHTTP_LOG_DEBUG("Starting connection...\n");
    int start_result = uvhttp_connection_start(conn);
    UVHTTP_LOG_DEBUG("Connection start result: %d\n", start_result);
    if (start_result == 0) {
        uvhttp_connection_start_timeout(conn);
    }

    if (start_result != 0) {
        uvhttp_connection_close(conn);
        return;
    }
}

/* Create single-threaded event-driven HTTP server
 * loop: libuv event loop (must be provided by application layer)
 * return: server object, all operations are done in single event loop thread
 * Single-threaded design advantages:
 * 1. No lock mechanism needed, avoid deadlocks and race conditions
 * 2. Memory access is safer, no atomic operations needed
 * 3. Performance is predictable, avoid thread switching overhead
 * 4. Debug is simple, execution stream is clear */
#if UVHTTP_FEATURE_ASYNC_STOP
/* Posted from a foreign thread, executed on the loop thread. */
static void on_async_stop(uv_async_t* handle) {
    uvhttp_server_t* server = (uvhttp_server_t*)handle->data;
    if (server) {
        (void)uvhttp_server_stop(server);
    }
}
#endif /* UVHTTP_FEATURE_ASYNC_STOP */

uvhttp_error_t uvhttp_server_new(uv_loop_t* loop, uvhttp_server_t** server) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Clear the out parameter before any validation: on failure the caller
     * must not be left holding an uninitialised pointer it may free. */
    *server = NULL;

    if (!loop) {
        UVHTTP_LOG_ERROR("loop parameter is required - must be provided by "
                         "application layer");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Ignore SIGPIPE: writes to a disconnected peer (e.g. sendfile to a
     * closed socket on the thread pool) must return EPIPE and be handled
     * by the event loop, not terminate the process. */
    signal(SIGPIPE, SIG_IGN);

/* Initialize TLS module (if not yet initialized) */
#if UVHTTP_FEATURE_TLS
    UVHTTP_LOG_DEBUG("Initializing TLS module...");
    /* Use global variable to keep backward compatibility */
    /* New projects should use uvhttp_context for TLS config */
    UVHTTP_LOG_DEBUG("TLS module initialization skipped (using global "
                     "variables for backward compatibility)");
#endif
    UVHTTP_LOG_DEBUG("Allocating uvhttp_server_t, size=%zu",
                     sizeof(uvhttp_server_t));
    uvhttp_server_t* s = uvhttp_alloc(sizeof(uvhttp_server_t));
    if (!s) {
        UVHTTP_LOG_ERROR("Failed to allocate uvhttp_server_t");
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    UVHTTP_LOG_DEBUG("uvhttp_alloc success, server=%p", (void*)s);
    memset(s, 0, sizeof(uvhttp_server_t));

    // initializeconnectionlimitdefaultvalue
    s->max_connections =
        UVHTTP_MAX_CONNECTIONS_DEFAULT;          // default max connection count
    s->max_message_size = UVHTTP_MAX_BODY_SIZE;  // default max message size 1MB
// Initialize WebSocket router table
#if UVHTTP_FEATURE_WEBSOCKET
    s->ws_routes = NULL;
    s->ws_connection_manager = NULL;
#endif

    // Initialize the pre-dispatch request filter seam
    s->request_filter = NULL;
    s->body_consumer = NULL;
    s->reuse_port = 0;
#if UVHTTP_FEATURE_WEBSOCKET
    s->ws_subprotocol = NULL;
#endif
    s->body_consumer_user_data = NULL;
    s->request_filter_user_data = NULL;

    // Loop is owned by the application layer
    s->loop = loop;

    if (uv_tcp_init(s->loop, &s->tcp_handle) != 0) {
        uvhttp_free(s);
        return UVHTTP_ERROR_IO_ERROR;
    }
    s->tcp_handle.data = s;

#if UVHTTP_FEATURE_ASYNC_STOP
    /* Cross-thread stop wakeup. Initialized on the loop thread and unref'd so
     * an idle server loop is still allowed to exit. */
    if (uv_async_init(s->loop, &s->async_stop_handle, on_async_stop) != 0) {
        close_listen_handle(s);
        uv_run(s->loop, UV_RUN_NOWAIT);
        uvhttp_free(s);
        return UVHTTP_ERROR_IO_ERROR;
    }
    s->async_stop_handle.data = s;
    uv_unref((uv_handle_t*)&s->async_stop_handle);
#endif /* UVHTTP_FEATURE_ASYNC_STOP */
    s->active_connections = 0;
#if UVHTTP_FEATURE_TLS
    s->tls_enabled = 0;
    s->tls_ctx = NULL;
#endif

    /* Register WebSocket protocol upgrade */
#if UVHTTP_FEATURE_WEBSOCKET
    uvhttp_error_t result = uvhttp_server_register_websocket_upgrade(s);
    if (result != UVHTTP_OK) {
        UVHTTP_LOG_WARN("Failed to register WebSocket protocol upgrade: %s",
                        uvhttp_error_string(result));
        /* Continue execution, WebSocket upgrade will not be available */
    }
#endif

#if UVHTTP_FEATURE_COMPRESSION
    /* Create the gzip compression cache. Failure to create the cache is not
     * fatal: responses fall back to compressing without caching (graceful
     * degradation), matching the philosophy that cache is an optimization. */
    uvhttp_gzip_cache_t* gzip_cache = NULL;
    uvhttp_error_t gzip_err =
        uvhttp_gzip_cache_create(UVHTTP_GZIP_CACHE_DEFAULT_MAX_MEMORY,
                                 UVHTTP_GZIP_CACHE_DEFAULT_MAX_ENTRIES,
                                 UVHTTP_GZIP_CACHE_DEFAULT_TTL, &gzip_cache);
    if (gzip_err == UVHTTP_OK && gzip_cache) {
        s->gzip_cache = gzip_cache;
    } else {
        UVHTTP_LOG_WARN("Failed to create gzip cache: %s",
                        uvhttp_error_string(gzip_err));
    }
#endif

    *server = s;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_free(uvhttp_server_t* server) {
    /* NULL is a safe no-op: supports the standard "free(p); p=NULL; free(p)"
     * idempotent-free idiom without touching freed memory. */
    if (!server) {
        return UVHTTP_OK;
    }

    /* Best-effort double-free guard (see the note in the header): it only
     * protects a second call that reuses the same still-valid pointer. */
    if (server->freed) {
        return UVHTTP_OK;
    }

    /* Set freed flag before releasing any resources. */
    server->freed = 1;

    /* Deferred release: the server memory and everything it owns is freed by
     * the LAST reference. Every handle and connection that may call back into
     * the server holds one, so no callback can run after the memory is gone.
     * (Before this, the teardown ran after a bounded drain: if any close
     * callback had not fired yet, it dereferenced freed memory.) */
    server->release_armed = 1;
    server->release_pending = 1; /* sentinel, dropped at the end of this call */

    /* One reference per live connection: on_handle_close releases it once the
     * connection's own resources are gone. */
    for (uvhttp_connection_t* c = server->connections; c;
         c = c->registry_next) {
        server->release_pending++;
    }
    (void)uvhttp_server_close_connections(server);

    if (close_listen_handle(server)) {
        server->release_pending++;
    }

#if UVHTTP_FEATURE_ASYNC_STOP
    if (!uv_is_closing((uv_handle_t*)&server->async_stop_handle)) {
        server->release_pending++;
        uv_close((uv_handle_t*)&server->async_stop_handle,
                 uvhttp_server_release_handle_cb);
    }
#endif

    /* Bounded non-blocking drain so the common case releases resources
     * promptly. Correctness no longer depends on it: whatever is still
     * pending holds a reference. UV_RUN_NOWAIT never blocks. */
    if (server->loop) {
        for (int index = 0; index < UVHTTP_SERVER_CLEANUP_LOOP_ITERATIONS;
             index++) {
            uv_run(server->loop, UV_RUN_NOWAIT);
        }
    }

    /* Drop the sentinel: frees now when nothing is pending, else later. */
    uvhttp_server_release_ref(server);
    return UVHTTP_OK;
}

/* Releases everything the server owns, then its memory. Runs exactly once,
 * when the last reference is dropped. */
static void server_destroy(uvhttp_server_t* server) {
    /* Clean connection pool */
    if (server->router) {
        uvhttp_router_free(server->router);
        server->router = NULL; /* same post-free reset as the fields below */
    }
#if UVHTTP_FEATURE_TLS
    if (server->tls_ctx) {
        uvhttp_tls_context_free(server->tls_ctx);
        server->tls_ctx = NULL; /* Prevent double-free */
    }
#endif
    /* The config is owned by the context (uvhttp_server_take_config), so
     * uvhttp_context_destroy below releases it. No second owner here. */

    /* cleancontext */
    if (server->context) {
        uvhttp_context_destroy(server->context);
        server->context = NULL;
    }

// Release WebSocket router table
#if UVHTTP_FEATURE_WEBSOCKET
    /* The optional connection manager owns two timer handles and a list of
     * connections; without this call server_free would leak the manager and
     * leave live handles that make uv_loop_close report UV_EBUSY. */
    if (server->ws_connection_manager) {
        uvhttp_server_ws_disable_connection_management(server);
    }

    if (server->ws_routes) {
        ws_route_entry_t* current = (ws_route_entry_t*)server->ws_routes;
        while (current) {
            ws_route_entry_t* next = current->next;
            if (current->path) {
                uvhttp_free(current->path);
            }
            uvhttp_free(current);
            current = next;
        }
        server->ws_routes = NULL;
    }
#endif

    /* The request filter's user_data is borrowed (same contract as
     * server->handler): the server never frees it. */

    // Clean protocol registry
    if (server->protocol_registry) {
        uvhttp_protocol_registry_t* registry =
            (uvhttp_protocol_registry_t*)server->protocol_registry;
        uvhttp_protocol_info_t* current = registry->protocols;

        while (current) {
            uvhttp_protocol_info_t* next = current->next;
            uvhttp_free(current);
            current = next;
        }
        uvhttp_free(registry);
        server->protocol_registry = NULL;
    }

#if UVHTTP_FEATURE_COMPRESSION
    /* Free the gzip compression cache (releases all cached compressed
     * streams). Done here so it is released before server memory. */
    if (server->gzip_cache) {
        uvhttp_gzip_cache_free((uvhttp_gzip_cache_t*)server->gzip_cache);
        server->gzip_cache = NULL;
    }
#endif

    /* The loop belongs to the caller: never close or free it here. */

    uvhttp_free(server);
}

void uvhttp_server_release_ref(uvhttp_server_t* server) {
    if (!server || !server->release_armed || server->release_pending <= 0) {
        return;
    }
    if (--server->release_pending == 0) {
        server_destroy(server);
    }
}

void uvhttp_server_release_handle_cb(uv_handle_t* handle) {
    uvhttp_server_release_ref((uvhttp_server_t*)handle->data);
}

uvhttp_error_t uvhttp_server_listen(uvhttp_server_t* server, const char* host,
                                    int port) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (!host) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Range-check the port here rather than trusting the libuv address
     * helpers: libuv writes it with htons(), so an out-of-range value is
     * silently truncated
     * (65536 -> 0, i.e. an ephemeral port; 99999 -> 34463) and the caller
     * ends up listening somewhere else with no error. This used to live in
     * uvhttp_serve, which was the only caller that validated it; when that
     * entry went away in v3.0.0 the check moved to the choke point both
     * uvhttp_server_listen and uvhttp_server_listen_routes pass through.
     * Port 0 stays legal: "bind an ephemeral port" is meaningful libuv
     * semantics at this layer (uvhttp_serve rejected it, but that was its
     * own one-key-start policy, not a property of listen). */
    if (port < 0 || port > 65535) {
        UVHTTP_LOG_ERROR("port %d out of range (must be 0-65535)", port);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* A validator that nobody calls protects nothing. Reject invalid config
     * before bind/listen consumes a socket, and name the real cause instead
     * of letting a bogus value reach uv_timer_start / uv_listen later. */
    const uvhttp_config_t* cfg = uvhttp_server_get_config(server);
    if (cfg) {
        int cfg_err = uvhttp_config_validate(cfg);
        if (cfg_err != UVHTTP_OK) {
            UVHTTP_LOG_ERROR("Invalid config: %s",
                             uvhttp_error_string((uvhttp_error_t)cfg_err));
            return UVHTTP_ERROR_SERVER_INVALID_CONFIG;
        }
    }

    /* IPv4 and IPv6: libuv binds a sockaddr, so pick the family from the
     * literal. A host containing ':' can only be IPv6 (a malformed string is
     * rejected by uv_ip6_addr). */
    struct sockaddr_storage addr;
    memset(&addr, 0, sizeof(addr));
    int addr_rc;
    if (strchr(host, ':')) {
        addr_rc = uv_ip6_addr(host, port, (struct sockaddr_in6*)&addr);
    } else {
        addr_rc = uv_ip4_addr(host, port, (struct sockaddr_in*)&addr);
    }
    if (addr_rc != 0) {
        UVHTTP_LOG_ERROR("Invalid listen host: %s\n", host);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* libuv creates the socket inside bind, so SO_REUSEPORT cannot be set by
     * hand beforehand; the bind flag is the supported way (every socket
     * sharing the port must pass it). Enables one worker per core. */
    unsigned int bind_flags = 0;
#if defined(UV_VERSION_HEX) && UV_VERSION_HEX >= 0x013100
    /* UV_TCP_REUSEPORT exists since libuv 1.49 as an enum value, so the
     * preprocessor cannot test for the name itself. */
    if (server->reuse_port) {
        bind_flags |= UV_TCP_REUSEPORT;
    }
#endif

    /* Nginx optimize: bindport */
    int ret = uv_tcp_bind(&server->tcp_handle, (const struct sockaddr*)&addr,
                          bind_flags);
    if (ret != 0) {
        /* uv_strerror_r (not uv_strerror): see error_helpers.c - uv_strerror
         * can leak for unmapped status values. */
        char err_desc[UVHTTP_ERROR_CONTEXT_BUFFER_SIZE];
        uv_strerror_r(ret, err_desc, sizeof(err_desc));
        UVHTTP_LOG_DEBUG("uv_tcp_bind failed with code: %d (%s)\n", ret,
                         err_desc);
        UVHTTP_LOG_ERROR("uv_tcp_bind failed: %s\n", err_desc);
        return UVHTTP_ERROR_SERVER_LISTEN;
    }

    /* TCP optimization: set TCP_NODELAY and TCP_KEEPALIVE */
    int enable = 1;
    uv_tcp_nodelay(&server->tcp_handle, enable);

    /* setkeepalive */
    const uvhttp_config_t* keepalive_cfg = uvhttp_server_get_config(server);
    unsigned int keepalive_timeout =
        keepalive_cfg ? keepalive_cfg->tcp_keepalive_timeout
                      : UVHTTP_TCP_KEEPALIVE_TIMEOUT;
    if (keepalive_timeout == 0) {
        /* config 0 disables the keepalive idle time — fall back to default
         * instead of passing 0 to TCP_KEEPIDLE (EINVAL, silently ignored). */
        keepalive_timeout = UVHTTP_TCP_KEEPALIVE_TIMEOUT;
    }
    uv_tcp_keepalive(&server->tcp_handle, enable, keepalive_timeout);

    /* performanceoptimize: set TCP buffersize */
    int sockfd;
    if (uv_fileno((uv_handle_t*)&server->tcp_handle, &sockfd) == 0) {
        /* setsendbuffersize */
        int send_buf_size = UVHTTP_SOCKET_SEND_BUF_SIZE;
        setsockopt(sockfd, SOL_SOCKET, SO_SNDBUF, &send_buf_size,
                   sizeof(send_buf_size));

        /* setreceivebuffersize */
        int recv_buf_size = UVHTTP_SOCKET_RECV_BUF_SIZE;
        setsockopt(sockfd, SOL_SOCKET, SO_RCVBUF, &recv_buf_size,
                   sizeof(recv_buf_size));

        /* Set TCP_CORK/TCP_NOPUSH (delay small packets, used only when
         * sending large files). Default disabled; platforms without either
         * option simply skip it. */
        int cork = 0;
#if defined(__linux__)
        setsockopt(sockfd, IPPROTO_TCP, TCP_CORK, &cork, sizeof(cork));
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || \
    defined(__NetBSD__)
        setsockopt(sockfd, IPPROTO_TCP, TCP_NOPUSH, &cork, sizeof(cork));
#endif
    }

    /* Single read path for the active config. */
    const uvhttp_config_t* config = uvhttp_server_get_config(server);

    int backlog = UVHTTP_BACKLOG;
    if (config && config->backlog > 0) {
        backlog = config->backlog > SOMAXCONN ? SOMAXCONN : config->backlog;
    }

    ret = uv_listen((uv_stream_t*)&server->tcp_handle, backlog, on_connection);
    if (ret != 0) {
        /* uv_strerror_r (not uv_strerror): see error_helpers.c - uv_strerror
         * can leak for unmapped status values. */
        char err_desc[UVHTTP_ERROR_CONTEXT_BUFFER_SIZE];
        uv_strerror_r(ret, err_desc, sizeof(err_desc));
        UVHTTP_LOG_DEBUG("uv_listen failed with code: %d (%s)\n", ret,
                         err_desc);
        UVHTTP_LOG_ERROR("uv_listen failed: %s\n", err_desc);
        return UVHTTP_ERROR_SERVER_LISTEN;
    }

    server->is_listening = 1;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_listen_unix(uvhttp_server_t* server,
                                         const char* path) {
    if (!server || !path || path[0] == '\0') {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (server->is_listening) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    const uvhttp_config_t* cfg = uvhttp_server_get_config(server);
    if (cfg) {
        int cfg_err = uvhttp_config_validate(cfg);
        if (cfg_err != UVHTTP_OK) {
            UVHTTP_LOG_ERROR("Invalid config: %s",
                             uvhttp_error_string((uvhttp_error_t)cfg_err));
            return UVHTTP_ERROR_SERVER_INVALID_CONFIG;
        }
    }

    if (uv_pipe_init(server->loop, &server->unix_handle, 0) != 0) {
        return UVHTTP_ERROR_SERVER_LISTEN;
    }
    server->unix_handle.data = server;
    /* From here on connections may arrive: on_connection must already know
     * the listener type. */
    server->is_unix = 1;

    int ret = uv_pipe_bind(&server->unix_handle, path);
    if (ret != 0) {
        char err_desc[UVHTTP_ERROR_CONTEXT_BUFFER_SIZE];
        uv_strerror_r(ret, err_desc, sizeof(err_desc));
        UVHTTP_LOG_ERROR("uv_pipe_bind(%s) failed: %s\n", path, err_desc);
        server->is_unix = 0;
        uv_close((uv_handle_t*)&server->unix_handle, NULL);
        uv_run(server->loop, UV_RUN_NOWAIT);
        return UVHTTP_ERROR_SERVER_LISTEN;
    }

    int backlog = UVHTTP_BACKLOG;
    if (cfg && cfg->backlog > 0) {
        backlog = cfg->backlog > SOMAXCONN ? SOMAXCONN : cfg->backlog;
    }

    ret = uv_listen((uv_stream_t*)&server->unix_handle, backlog, on_connection);
    if (ret != 0) {
        char err_desc[UVHTTP_ERROR_CONTEXT_BUFFER_SIZE];
        uv_strerror_r(ret, err_desc, sizeof(err_desc));
        UVHTTP_LOG_ERROR("uv_listen on unix socket failed: %s\n", err_desc);
        server->is_unix = 0;
        uv_close((uv_handle_t*)&server->unix_handle, NULL);
        uv_run(server->loop, UV_RUN_NOWAIT);
        return UVHTTP_ERROR_SERVER_LISTEN;
    }

    /* server_new always initialises the TCP handle; in Unix mode it is
     * unused, and an open handle keeps uv_loop_close from ever succeeding. */
    if (!uv_is_closing((uv_handle_t*)&server->tcp_handle)) {
        uv_close((uv_handle_t*)&server->tcp_handle, NULL);
    }

    server->is_listening = 1;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_set_handler(uvhttp_server_t* server,
                                         uvhttp_request_handler_t handler) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    server->handler = handler;
    return UVHTTP_OK;
}

/* ========== Atomic construction ========== */

uvhttp_error_t uvhttp_server_listen_routes(uv_loop_t* loop,
                                           const uvhttp_route_t* routes,
                                           size_t route_count, const char* host,
                                           int port, uvhttp_server_t** server) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    *server = NULL;

    if (!loop || !host) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (route_count > 0 && !routes) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* This is the atomic form of the five-step sequence the API used to
     * require (server_new -> router_new -> add_route xN -> set_router ->
     * listen). Every partial state below is cleaned up before returning, so
     * the caller either gets a fully listening server or nothing at all -
     * no hand-written rollback branches, no ownership questions. */

    uvhttp_server_t* s = NULL;
    uvhttp_error_t err = uvhttp_server_new(loop, &s);
    if (err != UVHTTP_OK) {
        return err;
    }

    /* Routes may be empty (a server that only serves via a later
     * uvhttp_server_take_router or a raw handler). */
    if (route_count > 0) {
        uvhttp_router_t* router = NULL;
        err = uvhttp_router_new(&router);
        if (err != UVHTTP_OK) {
            uvhttp_server_free(s);
            return err;
        }

        for (size_t i = 0; i < route_count; i++) {
            if (!routes[i].path || !routes[i].handler) {
                uvhttp_router_free(router);
                uvhttp_server_free(s);
                return UVHTTP_ERROR_INVALID_PARAM;
            }
            if (routes[i].method < UVHTTP_ANY ||
                routes[i].method > UVHTTP_PATCH) {
                /* An out-of-range method would register a route that can
                 * never match - every lookup is an equality test - i.e. a
                 * silently dead route. Reject it here rather than build a
                 * server whose route table lies. */
                uvhttp_router_free(router);
                uvhttp_server_free(s);
                return UVHTTP_ERROR_INVALID_PARAM;
            }
            err = routes[i].method == UVHTTP_ANY
                      ? uvhttp_router_add_route(router, routes[i].path,
                                                routes[i].handler)
                      : uvhttp_router_add_route_method(router, routes[i].path,
                                                       routes[i].method,
                                                       routes[i].handler);
            if (err != UVHTTP_OK) {
                /* Router is still owned locally here - freeing it before the
                 * server is the correct order, and the server has not taken
                 * ownership yet, so there is nothing to un-claim. */
                uvhttp_router_free(router);
                uvhttp_server_free(s);
                return err;
            }
        }

        err = uvhttp_server_take_router(s, router);
        if (err != UVHTTP_OK) {
            uvhttp_router_free(router);
            uvhttp_server_free(s);
            return err;
        }
    }

    err = uvhttp_server_listen(s, host, port);
    if (err != UVHTTP_OK) {
        /* The server owns the router by now, so uvhttp_server_free releases
         * it. Freeing the router here as well is exactly the double free the
         * old five-step sequence invited. */
        uvhttp_server_free(s);
        return err;
    }

    *server = s;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_take_router(uvhttp_server_t* server,
                                         uvhttp_router_t* router) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Ownership transfer is deliberate and is now named as such
     * (uvhttp_server_take_router, v3.0.0; was uvhttp_server_set_router).
     * "set" implied a borrow, but the server frees the router in
     * uvhttp_server_free - a mismatch that made the official embedding
     * example double-free on its listen-failure path.
     *
     * Handing over a router that is already owned leaves the previous one
     * leaked; reject it rather than silently drop the reference. NULL is
     * only a no-op when the server holds no router yet - there is no detach
     * operation, so a router that has been taken can neither be replaced
     * nor cleared. */
    if (server->router && server->router != router) {
        UVHTTP_LOG_ERROR(
            "server already owns a router; pass the same router again "
            "(idempotent) or use a new server - a taken router cannot be "
            "detached, and freeing it from the caller is a use-after-free");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    server->router = router;
    return UVHTTP_OK;
}

/* Health check endpoint handler */
static int health_check_handler(uvhttp_request_t* req,
                                uvhttp_response_t* resp) {
    (void)req;
    const char* body = "{\"status\":\"ok\"}";
    uvhttp_response_set_status(resp, 200);
    uvhttp_response_set_header(resp, "Content-Type", "application/json");
    uvhttp_response_set_body(resp, body, strlen(body));
    return uvhttp_response_send(resp);
}

uvhttp_error_t uvhttp_server_enable_health_check(uvhttp_server_t* server,
                                                 const char* path) {
    if (!server || !path) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Register the health check handler on the server's router.
     * If the server has no router yet, create one. */
    if (!server->router) {
        uvhttp_error_t err = uvhttp_router_new(&server->router);
        if (err != UVHTTP_OK) {
            return err;
        }
    }

    uvhttp_error_t err =
        uvhttp_router_add_route(server->router, path, health_check_handler);
    if (err != UVHTTP_OK) {
        UVHTTP_LOG_ERROR("Failed to add health check route: %d\n", err);
        return err;
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_take_context(uvhttp_server_t* server,
                                          struct uvhttp_context* context) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Ownership transfer - see uvhttp_server_take_router. */
    if (server->context && server->context != context) {
        UVHTTP_LOG_ERROR(
            "server already owns a context; pass the same context again "
            "(idempotent) or use a new server - a taken context cannot be "
            "detached, and freeing it from the caller is a use-after-free");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    server->context = context;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_close_connections(uvhttp_server_t* server) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    /* Callers must be on the loop thread. Closing is asynchronous: each
     * connection unlinks itself in free_resources once its handles close. */
    uvhttp_connection_t* conn = server->connections;
    while (conn) {
        uvhttp_connection_t* next = conn->registry_next;
        uvhttp_connection_close(conn);
        conn = next;
    }
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_set_draining(uvhttp_server_t* server,
                                          int enabled) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    server->draining = enabled ? 1 : 0;
    return UVHTTP_OK;
}

const uvhttp_config_t* uvhttp_server_get_config(
    const uvhttp_server_t* server) {
    if (!server || !server->context) {
        return NULL;
    }
    /* Read the field directly: uvhttp_config_get_current logs a warning for
     * a context with no config, which is the normal "defaults" state. */
    return (const uvhttp_config_t*)server->context->current_config;
}

uvhttp_error_t uvhttp_server_take_config(uvhttp_server_t* server,
                                         uvhttp_config_t* config) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (!config) {
        /* Clear the channel: release an owned config, keep built-in defaults. */
        if (server->context) {
            uvhttp_config_set_current(server->context, NULL);
            server->context->config_owned = 0;
        }
        return UVHTTP_OK;
    }
    if (!server->context) {
        uvhttp_context_t* context = NULL;
        uvhttp_error_t err = uvhttp_context_create(server->loop, &context);
        if (err != UVHTTP_OK) {
            return err;
        }
        err = uvhttp_server_take_context(server, context);
        if (err != UVHTTP_OK) {
            uvhttp_context_destroy(context);
            return err;
        }
    }
    /* set_current releases a previously owned config; mark this one owned so
     * the context (and therefore server_free) releases it exactly once. */
    uvhttp_config_set_current(server->context, config);
    server->context->config_owned = 1;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_get_stats(uvhttp_server_t* server,
                                       uvhttp_server_stats_t* out) {
    if (!server || !out) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    out->active_connections = server->active_connections;
    out->total_connections = 0;
    out->total_requests = 0;
    if (server->context) {
        out->total_connections = server->context->total_connections;
        out->total_requests = server->context->total_requests;
    }
    out->backpressure_pauses = server->backpressure_pauses;
    return UVHTTP_OK;
}

#if UVHTTP_FEATURE_ASYNC_STOP
uvhttp_error_t uvhttp_server_async_stop(uvhttp_server_t* server) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    return uv_async_send(&server->async_stop_handle) == 0
               ? UVHTTP_OK
               : UVHTTP_ERROR_IO_ERROR;
}
#endif /* UVHTTP_FEATURE_ASYNC_STOP */

uvhttp_error_t uvhttp_server_stop(uvhttp_server_t* server) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (server->is_listening) {
        close_listen_handle(server);
        server->is_listening = 0;
    }

    /* Closing the listening handle alone leaves accepted connections alive,
     * so uv_run(UV_RUN_DEFAULT) never returns after stop. Close them too. */
    (void)uvhttp_server_close_connections(server);

    /* The WS keepalive timers are handles on this loop. Without this, a
     * stopped server with ws management enabled keeps uv_run(UV_RUN_DEFAULT)
     * alive forever — stop claimed to shut down but the loop never returned.
     * The call is idempotent; server_free may safely call it again. */
#if UVHTTP_FEATURE_WEBSOCKET
    uvhttp_error_t ws_rc =
        uvhttp_server_ws_disable_connection_management(server);
    if (ws_rc != UVHTTP_OK) {
        return ws_rc;
    }
#else
    (void)0;
#endif

    return UVHTTP_OK;
}

#if UVHTTP_FEATURE_TLS
uvhttp_error_t uvhttp_server_enable_tls(uvhttp_server_t* server,
                                        uvhttp_tls_context_t* tls_ctx) {
    if (!server || !tls_ctx) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Established TLS connections keep ssl->conf pointing into the old
     * context. Replace it only after those connections are gone, otherwise
     * their next mbedtls read dereferences freed memory. */
    if (server->tls_ctx && server->tls_ctx != tls_ctx) {
        (void)uvhttp_server_close_connections(server);
        uvhttp_tls_context_free(server->tls_ctx);
    }

    server->tls_ctx = tls_ctx;
    server->tls_enabled = 1;

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_disable_tls(uvhttp_server_t* server) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Same lifetime rule as enable_tls: connections using this context must
     * be closed before the context (and its conf/session cache) is freed. */
    if (server->tls_ctx) {
        (void)uvhttp_server_close_connections(server);
        uvhttp_tls_context_free(server->tls_ctx);
        server->tls_ctx = NULL;
    }

    server->tls_enabled = 0;

    return UVHTTP_OK;
}

int uvhttp_server_is_tls_enabled(uvhttp_server_t* server) {
    return server ? server->tls_enabled : 0;
}
#else
uvhttp_error_t uvhttp_server_enable_tls(uvhttp_server_t* server,
                                        void* tls_ctx) {
    (void)server;
    (void)tls_ctx;
    return UVHTTP_ERROR_INVALID_PARAM;
}

uvhttp_error_t uvhttp_server_disable_tls(uvhttp_server_t* server) {
    (void)server;
    return UVHTTP_ERROR_INVALID_PARAM;
}

int uvhttp_server_is_tls_enabled(uvhttp_server_t* server) {
    (void)server;
    return 0;
}
#endif

// ========== Unified API Implementation ==========

// ========== WebSocket implement ==========

#if UVHTTP_FEATURE_WEBSOCKET

// WebSocket handshake verification (single-thread safe)
// register WebSocket handler (add to server's router table)
uvhttp_error_t uvhttp_server_register_ws_handler(uvhttp_server_t* server,
                                                 const char* path,
                                                 uvhttp_ws_handler_t* handler) {
    if (!server || !path || !handler) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // create new router entry
    ws_route_entry_t* entry =
        (ws_route_entry_t*)uvhttp_alloc(sizeof(ws_route_entry_t));
    if (!entry) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    // allocate and copy path (use uvhttp_alloc to avoid mixing allocators)
    size_t path_len = strlen(path);
    entry->path = (char*)uvhttp_alloc(path_len + 1);
    if (!entry->path) {
        uvhttp_free(entry);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    memcpy(entry->path, path, path_len + 1);

    // copyhandler
    memcpy(&entry->handler, handler, sizeof(uvhttp_ws_handler_t));
    entry->next = NULL;

    // add to server's WebSocket router table (single-thread safe)
    if (!server->ws_routes) {
        server->ws_routes = entry;
    } else {
        ws_route_entry_t* current = (ws_route_entry_t*)server->ws_routes;
        while (current->next) {
            current = current->next;
        }
        current->next = entry;
    }

    return UVHTTP_OK;
}

// find WebSocket handler (by path)
uvhttp_ws_handler_t* uvhttp_server_find_ws_handler(uvhttp_server_t* server,
                                                   const char* path) {
    if (!server || !path) {
        return NULL;
    }

    // traverse WebSocket router table
    ws_route_entry_t* current = (ws_route_entry_t*)server->ws_routes;
    while (current) {
        if (current->path && strcmp(current->path, path) == 0) {
            // found matching path, return handler pointer
            return &current->handler;
        }
        current = current->next;
    }

    // no matching handler found
    return NULL;
}

// sendWebSocketmessage
uvhttp_error_t uvhttp_server_ws_send(uvhttp_ws_connection_t* ws_conn,
                                     const char* data, size_t len) {
    if (!ws_conn || !data) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (len == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // get context
    uvhttp_context_t* context = NULL;
    if (ws_conn->ssl) {
        // TLS connection: reach the owning HTTP connection through the
        // wrapper (ws_conn->user_data is uvhttp_ws_wrapper_t, NOT a
        // uvhttp_connection_t; casting it directly reads past the wrapper
        // and dereferences garbage).
        uvhttp_ws_wrapper_t* wrapper = (uvhttp_ws_wrapper_t*)ws_conn->user_data;
        uvhttp_connection_t* conn = wrapper ? wrapper->conn : NULL;
        if (conn && conn->server && conn->server->context) {
            context = conn->server->context;
        }
    }

    // call native WebSocket API to send text message
    int result = uvhttp_ws_send_text(context, ws_conn, data, len);
    if (result != 0) {
        return UVHTTP_ERROR_WEBSOCKET_FRAME;
    }

    return UVHTTP_OK;
}

// closeWebSocketconnection
uvhttp_error_t uvhttp_server_ws_close(uvhttp_ws_connection_t* ws_conn, int code,
                                      const char* reason) {
    if (!ws_conn) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // get context
    uvhttp_context_t* context = NULL;
    if (ws_conn->ssl) {
        // TLS connection: reach the owning HTTP connection through the
        // wrapper (ws_conn->user_data is uvhttp_ws_wrapper_t, NOT a
        // uvhttp_connection_t; casting it directly reads past the wrapper
        // and dereferences garbage).
        uvhttp_ws_wrapper_t* wrapper = (uvhttp_ws_wrapper_t*)ws_conn->user_data;
        uvhttp_connection_t* conn = wrapper ? wrapper->conn : NULL;
        if (conn && conn->server && conn->server->context) {
            context = conn->server->context;
        }
    }

    // call native WebSocket API to close connection
    int result = uvhttp_ws_close(context, ws_conn, code, reason);
    if (result != 0) {
        return UVHTTP_ERROR_WEBSOCKET_FRAME;
    }

    return UVHTTP_OK;
}

#endif  // UVHTTP_FEATURE_WEBSOCKET

// ========== pre-dispatch request filter ==========

uvhttp_error_t uvhttp_server_set_request_filter(uvhttp_server_t* server,
                                                uvhttp_request_filter_t filter,
                                                void* user_data) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    server->request_filter = filter;
    server->request_filter_user_data = user_data;

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_set_body_consumer(uvhttp_server_t* server,
                                               uvhttp_body_consumer_t consumer,
                                               void* user_data) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    server->body_consumer = consumer;
    server->body_consumer_user_data = user_data;

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_set_ws_subprotocol(uvhttp_server_t* server,
                                                const char* subprotocol) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
#if UVHTTP_FEATURE_WEBSOCKET
    server->ws_subprotocol = subprotocol;
    return UVHTTP_OK;
#else
    (void)subprotocol;
    return UVHTTP_ERROR_NOT_SUPPORTED;
#endif
}

uvhttp_error_t uvhttp_server_set_reuse_port(uvhttp_server_t* server,
                                            int enable) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
#if !defined(UV_VERSION_HEX) || UV_VERSION_HEX < 0x013100
    if (enable) {
        return UVHTTP_ERROR_NOT_SUPPORTED; /* libuv < 1.49 */
    }
#endif
    server->reuse_port = enable ? 1 : 0;
    return UVHTTP_OK;
}

// ========== WebSocket connectionmanageimplement ==========

#if UVHTTP_FEATURE_WEBSOCKET

/**
 * timeout detection timer callback
 * check all connections' activity time, close timeout connections
 */
static void ws_timeout_timer_callback(uv_timer_t* handle) {
    if (!handle || !handle->data) {
        return;
    }

    ws_connection_manager_t* manager = (ws_connection_manager_t*)handle->data;
    uint64_t current_time = uv_hrtime() / 1000000; /* convert to milliseconds */
    uint64_t timeout_ms = manager->timeout_seconds * 1000;

    ws_connection_node_t* current = manager->connections;
    ws_connection_node_t* prev = NULL;

    while (current) {
        ws_connection_node_t* next = current->next;

        /* check if connection has timed out */
        if (current_time - current->last_activity > timeout_ms) {
            UVHTTP_LOG_WARN("WebSocket connection timeout, closing...\n");

            /* closetimeoutconnection */
            if (current->ws_conn) {
                uvhttp_ws_close(NULL, current->ws_conn, 1000,
                                "Connection timeout");
                current->ws_conn = NULL;
            }

            /* remove from list */
            if (prev) {
                prev->next = next;
            } else {
                manager->connections = next;
            }

            /* release node */
            uvhttp_free(current);
            manager->connection_count--;
        } else {
            prev = current;
        }

        current = next;
    }
}

/**
 * heartbeat detection timer callback
 * periodically send Ping frame to detect connection active state
 */
static void ws_heartbeat_timer_callback(uv_timer_t* handle) {
    if (!handle || !handle->data) {
        return;
    }

    ws_connection_manager_t* manager = (ws_connection_manager_t*)handle->data;
    uint64_t current_time = uv_hrtime() / 1000000; /* convert to milliseconds */

    ws_connection_node_t* current = manager->connections;

    while (current) {
        if (current->ws_conn &&
            current->ws_conn->state == UVHTTP_WS_STATE_OPEN) {
            /* check if need to send Ping */
            if (!current->ping_pending) {
                /* send Ping frame */
                if (uvhttp_ws_send_ping(NULL, current->ws_conn, NULL, 0) == 0) {
                    current->last_ping_sent = current_time;
                    current->ping_pending = 1;
                }
            } else {
                /* check if Ping has timed out (no Pong response received) */
                if (current_time - current->last_ping_sent >
                    manager->ping_timeout_ms) {
                    UVHTTP_LOG_WARN(
                        "WebSocket ping timeout, closing connection...\n");

                    /* close connection without response */
                    uvhttp_ws_close(NULL, current->ws_conn, 1000,
                                    "Ping timeout");
                }
            }
        }

        current = current->next;
    }
}

/**
 * enable WebSocket connectionmanage
 *
 * @param server serverinstance
 * @param timeout_seconds timeout time (seconds), range: 10-3600
 * @param heartbeat_interval heartbeat interval (seconds), range: 5-300
 * @return UVHTTP_OK success, other values indicate failure
 */
uvhttp_error_t uvhttp_server_ws_enable_connection_management(
    uvhttp_server_t* server, int timeout_seconds, int heartbeat_interval) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* parameterverify */
    if (timeout_seconds < 10 || timeout_seconds > 3600) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (heartbeat_interval < 5 || heartbeat_interval > 300) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* if already enabled, disable first */
    if (server->ws_connection_manager) {
        uvhttp_error_t result =
            uvhttp_server_ws_disable_connection_management(server);
        if (result != UVHTTP_OK) {
            return result;
        }
    }

    /* create connection manager */
    ws_connection_manager_t* manager =
        uvhttp_alloc(sizeof(ws_connection_manager_t));
    if (!manager) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    memset(manager, 0, sizeof(ws_connection_manager_t));
    manager->connections = NULL;
    manager->connection_count = 0;
    manager->timeout_seconds = timeout_seconds;
    manager->heartbeat_interval = heartbeat_interval;
    manager->ping_timeout_ms = 10000; /* default 10 seconds Ping timeout */
    manager->enabled = 1;

    /* initialize timeout detection timer */
    int ret = uv_timer_init(server->loop, &manager->timeout_timer);
    if (ret != 0) {
        uvhttp_free(manager);
        return UVHTTP_ERROR_SERVER_INIT;
    }
    manager->timeout_timer.data = manager;

    /* initialize heartbeat detection timer */
    ret = uv_timer_init(server->loop, &manager->heartbeat_timer);
    if (ret != 0) {
        uv_close((uv_handle_t*)&manager->timeout_timer, NULL);
        uvhttp_free(manager);
        return UVHTTP_ERROR_SERVER_INIT;
    }
    manager->heartbeat_timer.data = manager;

    /* start timer */
    ret = uv_timer_start(&manager->timeout_timer, ws_timeout_timer_callback,
                         timeout_seconds * 1000, timeout_seconds * 1000);
    if (ret != 0) {
        uv_close((uv_handle_t*)&manager->timeout_timer, NULL);
        uv_close((uv_handle_t*)&manager->heartbeat_timer, NULL);
        uvhttp_free(manager);
        return UVHTTP_ERROR_SERVER_INIT;
    }

    ret = uv_timer_start(&manager->heartbeat_timer, ws_heartbeat_timer_callback,
                         heartbeat_interval * 1000, heartbeat_interval * 1000);
    if (ret != 0) {
        uv_timer_stop(&manager->timeout_timer);
        uv_close((uv_handle_t*)&manager->timeout_timer, NULL);
        uv_close((uv_handle_t*)&manager->heartbeat_timer, NULL);
        uvhttp_free(manager);
        return UVHTTP_ERROR_SERVER_INIT;
    }

    server->ws_connection_manager = manager;

    UVHTTP_LOG_INFO(
        "WebSocket connection management enabled: timeout=%ds, heartbeat=%ds\n",
        timeout_seconds, heartbeat_interval);

    return UVHTTP_OK;
}

/**
 * disable WebSocket connectionmanage
 *
 * @param server serverinstance
 * @return UVHTTP_OK success, other values indicate failure
 */
uvhttp_error_t uvhttp_server_ws_disable_connection_management(
    uvhttp_server_t* server) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    ws_connection_manager_t* manager = server->ws_connection_manager;
    if (!manager) {
        return UVHTTP_OK; /* not enabled, directly return success */
    }

    /* stop timer */
    if (!uv_is_closing((uv_handle_t*)&manager->timeout_timer)) {
        uv_timer_stop(&manager->timeout_timer);
        uv_close((uv_handle_t*)&manager->timeout_timer, NULL);
    }

    if (!uv_is_closing((uv_handle_t*)&manager->heartbeat_timer)) {
        uv_timer_stop(&manager->heartbeat_timer);
        uv_close((uv_handle_t*)&manager->heartbeat_timer, NULL);
    }

    /* close all connections */
    ws_connection_node_t* current = manager->connections;
    while (current) {
        ws_connection_node_t* next = current->next;

        if (current->ws_conn) {
            /* close and null out the ws_conn pointer so a concurrent
             * timeout/heartbeat callback does not double-close it */
            uvhttp_ws_close(NULL, current->ws_conn, 1000, "Server shutdown");
            current->ws_conn = NULL;
        }

        uvhttp_free(current);
        current = next;
    }

    manager->connections = NULL;
    manager->connection_count = 0;
    manager->enabled = 0;

    /* The timer handles are embedded in the manager struct. uv_close() above
     * schedules close callbacks that libuv will invoke on the next loop
     * iteration(s), accessing that memory. We must NOT uvhttp_free(manager)
     * until those callbacks have run, otherwise libuv dereferences freed
     * memory (use-after-free). Drain the close callbacks now. UV_RUN_ONCE
     * processes pending callbacks and returns; a bounded loop avoids hanging
     * if the loop never goes idle. */
    if (server->loop) {
        for (int i = 0; i < UVHTTP_SERVER_CLEANUP_LOOP_ITERATIONS; i++) {
            uv_run(server->loop, UV_RUN_NOWAIT);
        }
    }

    /* release manager */
    uvhttp_free(manager);
    server->ws_connection_manager = NULL;

    UVHTTP_LOG_INFO("WebSocket connection management disabled\n");

    return UVHTTP_OK;
}

/**
 * get total WebSocket connection count
 *
 * @param server serverinstance
 * @return connectioncount
 */
int uvhttp_server_ws_get_connection_count(uvhttp_server_t* server) {
    if (!server || !server->ws_connection_manager) {
        return 0;
    }

    return server->ws_connection_manager->connection_count;
}

/**
 * get WebSocket connection count for specified path
 *
 * @param server serverinstance
 * @param path path
 * @return connectioncount
 */
int uvhttp_server_ws_get_connection_count_by_path(uvhttp_server_t* server,
                                                  const char* path) {
    if (!server || !server->ws_connection_manager || !path) {
        return 0;
    }

    int count = 0;
    ws_connection_node_t* current = server->ws_connection_manager->connections;

    while (current) {
        if (strcmp(current->path, path) == 0) {
            count++;
        }
        current = current->next;
    }

    return count;
}

/**
 * broadcast message to all connections on specified path
 *
 * @param server serverinstance
 * @param path path (NULL means broadcast to all connections)
 * @param data messagedata
 * @param len messagelength
 * @return UVHTTP_OK success, other values indicate failure
 */
uvhttp_error_t uvhttp_server_ws_broadcast(uvhttp_server_t* server,
                                          const char* path, const char* data,
                                          size_t len) {
    if (!server || !server->ws_connection_manager) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (!data || len == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    ws_connection_node_t* current = server->ws_connection_manager->connections;
    /* Only consumed by UVHTTP_LOG_DEBUG; with logging compiled out it is a
     * dead store, which clang's -Wunused-but-set-variable flags. */
    UVHTTP_UNUSED int sent_count = 0;

    while (current) {
        /* check if path matches (if path is specified) */
        if (!path || strcmp(current->path, path) == 0) {
            if (current->ws_conn &&
                current->ws_conn->state == UVHTTP_WS_STATE_OPEN) {
                uvhttp_ws_send_text(NULL, current->ws_conn, data, len);
                sent_count++;
            }
        }

        current = current->next;
    }

    UVHTTP_LOG_DEBUG("WebSocket broadcast: sent to %d connections\n",
                     sent_count);

    return UVHTTP_OK;
}

/**
 * close all connections on specified path
 *
 * @param server server instance
 * @param path path (NULL means close all connections)
 * @return UVHTTP_OK success, other values indicate failure
 */
uvhttp_error_t uvhttp_server_ws_close_all(uvhttp_server_t* server,
                                          const char* path) {
    if (!server || !server->ws_connection_manager) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Only consumed by UVHTTP_LOG_DEBUG; unused when logging is compiled out.
     */
    UVHTTP_UNUSED int closed_count = 0;
    ws_connection_node_t* current = server->ws_connection_manager->connections;
    ws_connection_node_t* prev = NULL;

    while (current) {
        ws_connection_node_t* next = current->next;

        /* check if path matches (if path is specified) */
        if (!path || strcmp(current->path, path) == 0) {
            /* closeconnection */
            if (current->ws_conn) {
                uvhttp_ws_close(NULL, current->ws_conn, 1000,
                                "Server closed connection");
            }

            /* remove from list */
            if (prev) {
                prev->next = next;
            } else {
                server->ws_connection_manager->connections = next;
            }

            /* release node */
            uvhttp_free(current);
            server->ws_connection_manager->connection_count--;
            closed_count++;
        } else {
            prev = current;
        }

        current = next;
    }

    UVHTTP_LOG_DEBUG("WebSocket close_all: closed %d connections\n",
                     closed_count);

    return UVHTTP_OK;
}

/**
 * internal function: add WebSocket connection to manager
 */
void uvhttp_server_ws_add_connection(uvhttp_server_t* server,
                                     uvhttp_ws_connection_t* ws_conn,
                                     const char* path) {
    if (!server || !ws_conn || !path) {
        return;
    }

    ws_connection_manager_t* manager = server->ws_connection_manager;
    if (!manager || !manager->enabled) {
        return;
    }

    /* create connection node */
    ws_connection_node_t* node = uvhttp_alloc(sizeof(ws_connection_node_t));
    if (!node) {
        UVHTTP_LOG_ERROR("Failed to allocate WebSocket connection node\n");
        return;
    }

    memset(node, 0, sizeof(ws_connection_node_t));
    node->ws_conn = ws_conn;
    uvhttp_safe_strncpy(node->path, path, sizeof(node->path));
    node->last_activity = uv_hrtime() / 1000000; /* convert to milliseconds */
    node->last_ping_sent = 0;
    node->ping_pending = 0;
    node->next = NULL;

    /* add to list header */
    node->next = manager->connections;
    manager->connections = node;
    manager->connection_count++;

    UVHTTP_LOG_DEBUG("WebSocket connection added: path=%s, total=%d\n", path,
                     manager->connection_count);
}

/**
 * internal function: remove WebSocket connection from manager
 */
void uvhttp_server_ws_remove_connection(uvhttp_server_t* server,
                                        uvhttp_ws_connection_t* ws_conn) {
    if (!server || !ws_conn) {
        return;
    }

    ws_connection_manager_t* manager = server->ws_connection_manager;
    if (!manager || !manager->enabled) {
        return;
    }

    ws_connection_node_t* current = manager->connections;
    ws_connection_node_t* prev = NULL;

    while (current) {
        if (current->ws_conn == ws_conn) {
            /* remove from list */
            if (prev) {
                prev->next = current->next;
            } else {
                manager->connections = current->next;
            }

            /* release node */
            uvhttp_free(current);
            manager->connection_count--;

            UVHTTP_LOG_DEBUG("WebSocket connection removed: total=%d\n",
                             manager->connection_count);
            return;
        }

        prev = current;
        current = current->next;
    }
}

/**
 * internal function: update WebSocket connection activity time
 */
void uvhttp_server_ws_update_activity(uvhttp_server_t* server,
                                      uvhttp_ws_connection_t* ws_conn) {
    if (!server || !ws_conn) {
        return;
    }

    ws_connection_manager_t* manager = server->ws_connection_manager;
    if (!manager || !manager->enabled) {
        return;
    }

    ws_connection_node_t* current = manager->connections;

    while (current) {
        if (current->ws_conn == ws_conn) {
            current->last_activity =
                uv_hrtime() / 1000000; /* convert to milliseconds */
            current->ping_pending = 0; /* clear pending Ping flag */
            return;
        }

        current = current->next;
    }
}

/* ========== WebSocket authenticate API ========== */

#endif /* UVHTTP_FEATURE_WEBSOCKET */
uvhttp_error_t uvhttp_server_set_timeout_callback(
    uvhttp_server_t* server, uvhttp_timeout_callback_t callback,
    void* user_data) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    server->timeout_callback = callback;
    server->timeout_callback_user_data = user_data;

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_set_error_callback(
    uvhttp_server_t* server, uvhttp_error_callback_t callback,
    void* user_data) {
    if (!server) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    server->error_callback = callback;
    server->error_callback_user_data = user_data;
    return UVHTTP_OK;
}
