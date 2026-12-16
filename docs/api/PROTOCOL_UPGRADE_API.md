# UVHTTP Protocol Upgrade API Reference

> Version: 2.3.0
> Updated: 2026-02-03

## Contents

1. [Overview](#overview)
2. [Core types](#core-types)
3. [Protocol registration API](#protocol-registration-api)
4. [Connection ownership transfer API](#connection-ownership-transfer-api)
5. [Helpers](#helpers)
6. [Usage examples](#usage-examples)
7. [Error codes](#error-codes)

---

## Overview

The UVHTTP protocol upgrade API is a complete interface for upgrading an HTTP connection to a custom protocol (IPPS, gRPC-Web, ...).

### Design principles

- **Zero overhead**: no cost when protocol upgrade is not used
- **Type safety**: strongly typed function pointers
- **Error handling**: a complete error-code scheme
- **Backward compatible**: coexists with the existing WebSocket upgrade

### Flow

1. Define a protocol detector function
2. Define a protocol upgrade handler function
3. Register the protocol upgrade handler
4. Transfer connection ownership inside the handler
5. An external library takes over the connection lifecycle

---

## Core types

### `uvhttp_protocol_detector_t`

Protocol detector function type.

```c
typedef int (*uvhttp_protocol_detector_t)(
    uvhttp_request_t* request,
    char* protocol_name,
    size_t protocol_name_len
);
```

**Parameters**:
- `request`: HTTP request object
- `protocol_name`: output parameter, the detected protocol name
- `protocol_name_len`: size of the protocol name buffer

**Return value**:
- `1`: protocol detected
- `0`: no protocol detected

**Example**:

```c
int my_detector(uvhttp_request_t* request, char* name, size_t name_len) {
    const char* upgrade = uvhttp_request_get_header(request, "Upgrade");
    if (!upgrade) return 0;
    strncpy(name, upgrade, name_len);
    return 1;
}
```

### `uvhttp_protocol_upgrade_handler_t`

Protocol upgrade handler function type.

```c
typedef uvhttp_error_t (*uvhttp_protocol_upgrade_handler_t)(
    uvhttp_connection_t* conn,
    const char* protocol_name,
    void* user_data
);
```

**Parameters**:
- `conn`: HTTP connection object
- `protocol_name`: protocol name
- `user_data`: user data (passed at registration)

**Return value**:
- `UVHTTP_OK`: upgrade succeeded
- any other value: upgrade failed

**Example**:

```c
uvhttp_error_t my_upgrade_handler(uvhttp_connection_t* conn,
                                  const char* protocol_name,
                                  void* user_data) {
    // Send a 101 response
    uvhttp_respond_with_headers(conn->response, 101,
        (uvhttp_header_view_t[]){{"Upgrade", "myproto"},
                                 {"Connection", "Upgrade"}}, 2, NULL, 0);

    // Transfer connection ownership
    return uvhttp_connection_transfer_ownership(conn, on_transfer, user_data);
}
```

### `uvhttp_connection_transfer_cb_t`

Connection ownership transfer callback type.

```c
typedef void (*uvhttp_connection_transfer_cb_t)(
    uv_tcp_t* tcp_handle,
    int fd,
    void* user_data
);
```

**Parameters**:
- `tcp_handle`: TCP handle
- `fd`: file descriptor
- `user_data`: user data

**Example**:

```c
void on_transfer(uv_tcp_t* tcp_handle, int fd, void* user_data) {
    // Start your own protocol processing on fd
}
```

### `uvhttp_connection_lifecycle_t`

Connection lifecycle callback struct.

```c
typedef struct {
    void* user_data;
    void (*on_close)(void* user_data);
} uvhttp_connection_lifecycle_t;
```

**Fields**:
- `user_data`: user data
- `on_close`: callback invoked when the connection closes

**Example**:

```c
uvhttp_connection_lifecycle_t lifecycle = {
    .user_data = my_conn,
    .on_close = on_my_conn_close
};
uvhttp_connection_set_lifecycle(conn, &lifecycle);
```

## Protocol registration API

### `uvhttp_server_register_protocol_upgrade`

Register a protocol upgrade handler.

```c
uvhttp_error_t uvhttp_server_register_protocol_upgrade(
    uvhttp_server_t* server,
    const char* protocol_name,
    const char* upgrade_header,
    uvhttp_protocol_detector_t detector,
    uvhttp_protocol_upgrade_handler_t handler,
    void* user_data
);
```

**Parameters**:
- `server`: server object
- `protocol_name`: protocol name (e.g. "ipps", "grpc-web")
- `upgrade_header`: Upgrade header value (optional; used for fast matching)
- `detector`: protocol detector function
- `handler`: protocol upgrade handler function
- `user_data`: user data passed to the handler

**Return value**:
- `UVHTTP_OK`: registered
- `UVHTTP_ERROR_INVALID_PARAM`: invalid argument
- `UVHTTP_ERROR_OUT_OF_MEMORY`: out of memory

**Example**:

```c
uvhttp_server_register_protocol_upgrade(server, "ipps", "ipps",
                                       ipps_detector, ipps_upgrade_handler,
                                       &ctx);
```

### `uvhttp_server_unregister_protocol_upgrade`

Unregister a protocol upgrade handler.

```c
uvhttp_error_t uvhttp_server_unregister_protocol_upgrade(
    uvhttp_server_t* server,
    const char* protocol_name
);
```

**Parameters**:
- `server`: server object
- `protocol_name`: protocol name

**Return value**:
- `UVHTTP_OK`: unregistered
- `UVHTTP_ERROR_NOT_FOUND`: protocol not found

**Example**:

```c
uvhttp_server_unregister_protocol_upgrade(server, "ipps");
```

## Connection ownership transfer API

### `uvhttp_connection_transfer_ownership`

Transfer connection ownership to an external library.

```c
uvhttp_error_t uvhttp_connection_transfer_ownership(
    uvhttp_connection_t* conn,
    uvhttp_connection_transfer_cb_t callback,
    void* user_data
);
```

**Parameters**:
- `conn`: HTTP connection object
- `callback`: ownership transfer callback
- `user_data`: user data

**Return value**:
- `UVHTTP_OK`: transferred
- `UVHTTP_ERROR_INVALID_PARAM`: invalid argument
- `UVHTTP_ERROR_INVALID_STATE`: invalid connection state

**Notes**:
This function:
1. Stops HTTP reads
2. Stops the timeout timer
3. Obtains the TCP file descriptor
4. Marks the connection as upgraded
5. Calls the callback to transfer ownership

**Example**:

```c
uvhttp_connection_transfer_ownership(conn, on_transfer, ctx);
```

### `uvhttp_connection_set_lifecycle`

Set connection lifecycle callbacks.

```c
uvhttp_error_t uvhttp_connection_set_lifecycle(
    uvhttp_connection_t* conn,
    const uvhttp_connection_lifecycle_t* lifecycle
);
```

**Parameters**:
- `conn`: HTTP connection object
- `lifecycle`: lifecycle callback struct

**Return value**:
- `UVHTTP_OK`: set
- `UVHTTP_ERROR_INVALID_PARAM`: invalid argument

**Notes**:
The lifecycle callback runs when the connection closes, so the external library can release its resources.

**Example**:

```c
uvhttp_connection_lifecycle_t lifecycle = {
    .user_data = my_conn,
    .on_close = on_my_conn_close
};
uvhttp_connection_set_lifecycle(conn, &lifecycle);
```

## Helpers

### `uvhttp_connection_get_fd`

Get the connection's file descriptor.

```c
uvhttp_error_t uvhttp_connection_get_fd(
    uvhttp_connection_t* conn,
    int* fd
);
```

**Parameters**:
- `conn`: HTTP connection object
- `fd`: output parameter, the file descriptor

**Return value**:
- `UVHTTP_OK`: obtained
- `UVHTTP_ERROR_INVALID_PARAM`: invalid argument

**Example**:

```c
int fd;
if (uvhttp_connection_get_fd(conn, &fd) == UVHTTP_OK) {
    printf("fd: %d\n", fd);
}
```

### `uvhttp_connection_get_peer_address`

Get the peer address.

```c
uvhttp_error_t uvhttp_connection_get_peer_address(
    uvhttp_connection_t* conn,
    struct sockaddr_storage* addr,
    socklen_t* addr_len
);
```

**Parameters**:
- `conn`: HTTP connection object
- `addr`: output parameter, the peer address
- `addr_len`: in/out parameter, address length

**Return value**:
- `UVHTTP_OK`: obtained
- `UVHTTP_ERROR_INVALID_PARAM`: invalid argument
- `UVHTTP_ERROR_IO_ERROR`: I/O error

**Example**:

```c
struct sockaddr_storage addr;
socklen_t addr_len = sizeof(addr);

uvhttp_error_t result = uvhttp_connection_get_peer_address(conn, &addr, &addr_len);
if (result == UVHTTP_OK) {
    if (addr.ss_family == AF_INET) {
        struct sockaddr_in* addr_in = (struct sockaddr_in*)&addr;
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &addr_in->sin_addr, ip, sizeof(ip));
        printf("Client IP: %s\n", ip);
    }
}
```

---

## Usage examples

### Full IPPS integration

```c
#include <uvhttp.h>
#include <ipps.h>

// IPPS context
typedef struct {
    uv_loop_t* loop;
    ipps_server_t* ipps_server;
} ipps_context_t;

// IPPS protocol detector
int ipps_protocol_detector(uvhttp_request_t* request,
                           char* protocol_name,
                           size_t protocol_name_len) {
    const char* upgrade = uvhttp_request_get_header(request, "Upgrade");
    if (!upgrade || strcasecmp(upgrade, "ipps") != 0) {
        return 0;
    }

    const char* connection = uvhttp_request_get_header(request, "Connection");
    if (!connection || strstr(connection, "Upgrade") == NULL) {
        return 0;
    }

    strncpy(protocol_name, "ipps", protocol_name_len);
    return 1;
}

// IPPS upgrade handler
uvhttp_error_t ipps_upgrade_handler(uvhttp_connection_t* conn,
                                     const char* protocol_name,
                                     void* user_data) {
    ipps_context_t* ctx = (ipps_context_t*)user_data;

    // 1. Send the 101 Switching Protocols response

    uvhttp_respond_with_headers(conn->response, 101, (uvhttp_header_view_t[]){{"Upgrade", "ipps"}, {"Connection", "Upgrade"}}, 2, NULL, 0);

    // 2. Transfer connection ownership
    uvhttp_error_t result = uvhttp_connection_transfer_ownership(
        conn,
        on_transfer_to_ipps,
        ctx
    );

    if (result != UVHTTP_OK) {
        UVHTTP_LOG_ERROR("Failed to transfer ownership: %s",
                         uvhttp_error_string(result));
        return result;
    }

    return UVHTTP_OK;
}

// Ownership transfer callback
void on_transfer_to_ipps(uv_tcp_t* tcp_handle, int fd, void* user_data) {
    ipps_context_t* ctx = (ipps_context_t*)user_data;

    // 1. Create the IPPS connection
    ipps_connection_t* ipps_conn = ipps_connection_create(ctx->ipps_server, fd);
    if (!ipps_conn) {
        close(fd);
        return;
    }

    // 2. Set the lifecycle callback
    uvhttp_connection_lifecycle_t lifecycle = {
        .user_data = ipps_conn,
        .on_close = on_ipps_connection_close
    };

    // 3. Start IPPS protocol processing
    ipps_connection_start(ipps_conn);
}

// IPPS connection close callback
void on_ipps_connection_close(void* user_data) {
    ipps_connection_t* ipps_conn = (ipps_connection_t*)user_data;
    ipps_connection_free(ipps_conn);
}

// HTTP request handler (for ordinary HTTP requests)
int http_handler(uvhttp_request_t* request, uvhttp_response_t* response) {

    return uvhttp_respond(response, 200, "text/plain", "Hello from HTTP", 17);
}

int main() {
    // 1. Create the event loop
    uv_loop_t* loop = uv_default_loop();

    // 2. Create the IPPS context
    ipps_context_t ctx;
    ctx.loop = loop;
    ctx.ipps_server = ipps_server_create(loop);

    // 3. Create the HTTP server
    uvhttp_server_t* server = NULL;
    uvhttp_server_new(loop, &server);

    // 4. Register the HTTP route
    uvhttp_router_t* router = NULL;
    uvhttp_router_new(&router);
    uvhttp_router_add_route(router, "/", http_handler);
    uvhttp_server_take_router(server, router);

    // 5. Register the IPPS protocol upgrade
    uvhttp_server_register_protocol_upgrade(
        server,
        "ipps",
        "ipps",
        ipps_protocol_detector,
        ipps_upgrade_handler,
        &ctx
    );

    // 6. Start the server
    uvhttp_server_listen(server, "0.0.0.0", 8080);

    // 7. Run the event loop
    uv_run(loop, UV_RUN_DEFAULT);

    // 8. Clean up resources
    uvhttp_server_free(server);
    ipps_server_free(ctx.ipps_server);

    return 0;
}
```

### gRPC-Web integration

```c
// gRPC-Web protocol detector
int grpc_web_detector(uvhttp_request_t* request, char* name, size_t name_len) {
    const char* content_type = uvhttp_request_get_header(request, "Content-Type");
    if (content_type && strstr(content_type, "application/grpc-web")) {
        strncpy(name, "grpc-web", name_len);
        return 1;
    }
    return 0;
}

// gRPC-Web upgrade handler
uvhttp_error_t grpc_web_handler(uvhttp_connection_t* conn,
                                const char* protocol_name,
                                void* user_data) {
    // gRPC-Web sends no 101 response; it upgrades directly
    return uvhttp_connection_transfer_ownership(conn, on_transfer_to_grpc, user_data);
}

// Register gRPC-Web
uvhttp_server_register_protocol_upgrade(
    server,
    "grpc-web",
    NULL,  // no Upgrade header
    grpc_web_detector,
    grpc_web_handler,
    grpc_ctx
);
```

## Error codes

### Protocol registration errors

| Code | Description | Remedy |
|------|-------------|--------|
| `UVHTTP_ERROR_INVALID_PARAM` | Invalid argument | Check that the server, protocol name, etc. are valid |
| `UVHTTP_ERROR_OUT_OF_MEMORY` | Out of memory | Check system memory and register fewer protocols |
| `UVHTTP_ERROR_NOT_FOUND` | Protocol not found | Make sure the protocol name is correct |

### Connection ownership transfer errors

| Code | Description | Remedy |
|------|-------------|--------|
| `UVHTTP_ERROR_INVALID_PARAM` | Invalid argument | Check that the connection and callback are valid |
| `UVHTTP_ERROR_INVALID_STATE` | Invalid connection state | Make sure the connection is in the right state (HTTP_PROCESSING) |
| `UVHTTP_ERROR_IO_ERROR` | I/O error | Check that the file descriptor is valid |

### Helper errors

| Code | Description | Remedy |
|------|-------------|--------|
| `UVHTTP_ERROR_INVALID_PARAM` | Invalid argument | Check that the connection and output parameters are valid |
| `UVHTTP_ERROR_IO_ERROR` | I/O error | Check the network connection state |

---

**Document version**: 1.0
**Last updated**: 2026-02-03
**Maintainer**: UVHTTP developers
