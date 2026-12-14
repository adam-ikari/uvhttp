/**
 * @file uvhttp_protocol_upgrade.c
 * @brief UVHTTP protocol upgrade framework implementation
 *
 * @copyright Copyright (c) 2026
 * @license MIT License
 */

#include "uvhttp_protocol_upgrade.h"

#include "uvhttp_allocator.h"
#include "uvhttp_connection.h"
#include "uvhttp_logging.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <string.h>

/* ========== Protocol registration API implementation ========== */

uvhttp_error_t uvhttp_server_register_protocol_upgrade(
    uvhttp_server_t* server, const char* protocol_name,
    const char* upgrade_header, uvhttp_protocol_detector_t detector,
    uvhttp_protocol_upgrade_handler_t handler, void* user_data) {

    if (!server || !protocol_name || !detector || !handler) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Check protocol name length */
    if (strlen(protocol_name) >= 32) {
        UVHTTP_LOG_ERROR("Protocol name too long: %s", protocol_name);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Check Upgrade header length */
    if (upgrade_header && strlen(upgrade_header) >= 64) {
        UVHTTP_LOG_ERROR("Upgrade header too long: %s", upgrade_header);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Create protocol registry (if not exists) */
    if (!server->protocol_registry) {
        uvhttp_protocol_registry_t* registry =
            uvhttp_alloc(sizeof(uvhttp_protocol_registry_t));
        if (!registry) {
            UVHTTP_LOG_ERROR("Failed to allocate protocol registry");
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }
        memset(registry, 0, sizeof(uvhttp_protocol_registry_t));
        server->protocol_registry = registry;
    }

    uvhttp_protocol_registry_t* registry =
        (uvhttp_protocol_registry_t*)server->protocol_registry;

    /* Check if protocol already registered */
    uvhttp_protocol_info_t* existing = registry->protocols;
    while (existing) {
        if (strcasecmp(existing->name, protocol_name) == 0) {
            UVHTTP_LOG_WARN("Protocol already registered: %s", protocol_name);
            return UVHTTP_ERROR_ALREADY_EXISTS;
        }
        existing = existing->next;
    }

    /* Capacity limit — parameters are valid but the registry is full.
     * UVHTTP_ERROR_INVALID_PARAM is returned for API compatibility; the
     * real semantics here are "capacity exceeded", not "bad argument". */
    if (registry->protocol_count >= 10) {
        UVHTTP_LOG_WARN("Protocol registry full (max 10), cannot register: %s",
                        protocol_name);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Create protocol info */
    uvhttp_protocol_info_t* info = uvhttp_alloc(sizeof(uvhttp_protocol_info_t));
    if (!info) {
        UVHTTP_LOG_ERROR("Failed to allocate protocol info");
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    /* Initialize protocol info */
    memset(info, 0, sizeof(uvhttp_protocol_info_t));

    /* Normalize protocol name to lowercase */
    size_t protocol_name_len = strlen(protocol_name);
    for (size_t i = 0; i < protocol_name_len && i < sizeof(info->name) - 1;
         i++) {
        info->name[i] = (char)tolower((unsigned char)protocol_name[i]);
    }
    info->name[sizeof(info->name) - 1] = '\0';

    if (upgrade_header) {
        /* Normalize upgrade header to lowercase */
        size_t upgrade_header_len = strlen(upgrade_header);
        for (size_t i = 0;
             i < upgrade_header_len && i < sizeof(info->upgrade_header) - 1;
             i++) {
            info->upgrade_header[i] =
                (char)tolower((unsigned char)upgrade_header[i]);
        }
        info->upgrade_header[sizeof(info->upgrade_header) - 1] = '\0';
    }

    info->detector = detector;
    info->handler = handler;
    info->user_data = user_data;
    info->next = NULL;

    /* Insert at head of list (newest protocols checked first) */
    info->next = registry->protocols;
    registry->protocols = info;
    registry->protocol_count++;

    UVHTTP_LOG_INFO("Registered protocol upgrade: %s", info->name);

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_server_unregister_protocol_upgrade(
    uvhttp_server_t* server, const char* protocol_name) {

    if (!server || !protocol_name) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (!server->protocol_registry) {
        return UVHTTP_ERROR_NOT_FOUND;
    }

    uvhttp_protocol_registry_t* registry =
        (uvhttp_protocol_registry_t*)server->protocol_registry;

    /* Find and remove protocol */
    uvhttp_protocol_info_t* prev = NULL;
    uvhttp_protocol_info_t* current = registry->protocols;

    while (current) {
        if (strcasecmp(current->name, protocol_name) == 0) {
            /* Found protocol, remove from linked list */
            if (prev) {
                prev->next = current->next;
            } else {
                registry->protocols = current->next;
            }

            registry->protocol_count--;
            uvhttp_free(current);

            UVHTTP_LOG_INFO("Unregistered protocol upgrade: %s", protocol_name);

            return UVHTTP_OK;
        }

        prev = current;
        current = current->next;
    }

    UVHTTP_LOG_WARN("Protocol not found: %s", protocol_name);
    return UVHTTP_ERROR_NOT_FOUND;
}

/* ========== Connection ownership transfer API implementation ========== */

uvhttp_error_t uvhttp_connection_transfer_ownership(
    uvhttp_connection_t* conn, uvhttp_connection_ownership_callback_t callback,
    void* user_data) {

    if (!conn || !callback) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Validate connection state — must be in HTTP processing, not already
     * upgraded or closed. (The old "already upgraded" check below was dead
     * code: the line above already returned for any non-HTTP_PROCESSING
     * state, including PROTOCOL_UPGRADED.) */
    if (conn->state != UVHTTP_CONN_STATE_HTTP_PROCESSING) {
        UVHTTP_LOG_ERROR("Invalid connection state for ownership transfer: %d",
                         conn->state);
        return UVHTTP_ERROR_CONNECTION_INIT;
    }

    /* Get and validate file descriptor BEFORE stopping I/O. If this fails
     * the connection must remain in its normal HTTP_PROCESSING state with
     * reading and timers active — otherwise it enters a permanent limbo
     * (no reader, no timeout, no owner). */
    int fd = 0;
    int result = uv_fileno((uv_handle_t*)conn->stream, &fd);
    if (result != 0) {
        UVHTTP_LOG_ERROR("Failed to get file descriptor");
        return UVHTTP_ERROR_IO_ERROR;
    }
    if (fd < 0) {
        UVHTTP_LOG_ERROR("Invalid file descriptor: %d", fd);
        return UVHTTP_ERROR_CONNECTION_INIT;
    }

    /* --- Point of no return: mutate connection state --- */

    /* Stop HTTP reading */
    uv_read_stop(conn->stream);

    /* Stop timeout timer */
    if (!uv_is_closing((uv_handle_t*)&conn->timeout_timer)) {
        uv_timer_stop(&conn->timeout_timer);
    }

    /* Mark connection as upgraded */
    conn->state = UVHTTP_CONN_STATE_PROTOCOL_UPGRADED;

    /* Remove from the server's live registry: after this point the external
     * protocol owns the fd/handle. Leaving it registered made server_stop /
     * server_free uv_close a handle the new owner is using. Do not free the
     * connection struct itself here — its handles still need a normal close
     * path; the unlink alone removes the server's claim. */
    if (conn->server) {
        /* accept() incremented the counter; the connection's close callback
         * will no longer find conn->server, so balance it here exactly once. */
        if (conn->counted_by_accept) {
            if (conn->server->active_connections > 0) {
                conn->server->active_connections--;
            }
            conn->counted_by_accept = 0;
        }
        uvhttp_connection_unlink_registry(conn);
    }
    conn->server = NULL;

    /* Hand over any bytes that arrived after the upgrade request headers in
     * the same read window. on_read clears read_buffer_used unconditionally,
     * so without this the new owner never sees the first protocol frame.
     * Locate the header terminator; the remainder is the protocol payload. */
    const char* buffered = NULL;
    size_t buffered_len = 0;
    if (conn->read_buffer && conn->read_buffer_used >= 4) {
        for (size_t i = 0; i + 4 <= conn->read_buffer_used; ++i) {
            if (memcmp(conn->read_buffer + i, "\r\n\r\n", 4) == 0) {
                size_t start = i + 4;
                if (start < conn->read_buffer_used) {
                    buffered = conn->read_buffer + start;
                    buffered_len = conn->read_buffer_used - start;
                }
                break;
            }
        }
    }

    /* Call callback to transfer ownership */
    callback(&conn->tcp_handle, fd, buffered, buffered_len, user_data);

    UVHTTP_LOG_DEBUG("Connection ownership transferred, fd=%d", fd);

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_connection_set_lifecycle(
    uvhttp_connection_t* conn, uvhttp_connection_lifecycle_t* lifecycle) {

    if (!conn || !lifecycle) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    /* Reuse existing allocation if present (zero extra alloc). The struct
     * currently holds only function pointers + void* user_data, so an
     * in-place overwrite is safe — no owned heap pointers to leak. */
    if (!conn->lifecycle) {
        conn->lifecycle = uvhttp_alloc(sizeof(uvhttp_connection_lifecycle_t));
        if (!conn->lifecycle) {
            UVHTTP_LOG_ERROR("Failed to allocate lifecycle structure");
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }
    }
    memcpy(conn->lifecycle, lifecycle, sizeof(uvhttp_connection_lifecycle_t));

    return UVHTTP_OK;
}

/* ========== Helper function implementation ========== */

uvhttp_error_t uvhttp_connection_get_fd(uvhttp_connection_t* conn, int* fd) {

    if (!conn || !fd) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    int result = uv_fileno((uv_handle_t*)conn->stream, fd);
    if (result != 0) {
        UVHTTP_LOG_ERROR("Failed to get file descriptor");
        return UVHTTP_ERROR_IO_ERROR;
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_connection_get_peer_address(uvhttp_connection_t* conn,
                                                  struct sockaddr_storage* addr,
                                                  socklen_t* addr_len) {

    if (!conn || !addr || !addr_len) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Unix-domain sockets have no peer IP address. */
    if (!conn->stream || conn->stream->type != UV_TCP) {
        return UVHTTP_ERROR_NOT_SUPPORTED;
    }

    int len = (int)*addr_len;
    int result = uv_tcp_getpeername((uv_tcp_t*)conn->stream,
                                    (struct sockaddr*)addr, &len);
    if (result != 0) {
        UVHTTP_LOG_ERROR("Failed to get peer address");
        return UVHTTP_ERROR_IO_ERROR;
    }

    *addr_len = (socklen_t)len;

    return UVHTTP_OK;
}