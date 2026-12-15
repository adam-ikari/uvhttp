# Server API Spec

## Overview

The Server module manages the HTTP server lifecycle: creation, binding,
listening, connection acceptance, and graceful shutdown. It is the top-level
object that ties together the event loop, router, TLS context, and WebSocket
connection management.

## Interfaces

### uvhttp_server_new
- **Signature**: `uvhttp_error_t uvhttp_server_new(uv_loop_t* loop, uvhttp_server_t** server)`
- **Purpose**: Create a new HTTP server instance
- **Preconditions**: `loop` must be a valid, initialized `uv_loop_t`. `server` must be a non-NULL pointer to a `uvhttp_server_t*` that will receive the result.
- **Postconditions**: On success, `*server` points to a valid server with `is_listening=0`, `freed=0`, `active_connections=0`, `handler=NULL`, `router=NULL`, `config=NULL`, `context=NULL`, `tls_ctx=NULL`.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `loop` or `server` is NULL
  - `UVHTTP_ERROR_OUT_OF_MEMORY`: allocation failure
- **Thread safety**: Not thread-safe. Must be called from the event loop thread.

### uvhttp_server_listen
- **Signature**: `uvhttp_error_t uvhttp_server_listen(uvhttp_server_t* server, const char* host, int port)`
- **Purpose**: Bind to a host:port and start accepting connections
- **Preconditions**: `server` must be valid (created by `uvhttp_server_new`), not already listening. A handler or router must have been set.
- **Postconditions**: On success, `server->is_listening=1`, the TCP handle is bound and listening. On failure, server state is unchanged.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` or `host` is NULL
  - `UVHTTP_ERROR_SERVER_LISTEN`: bind or listen syscall failed
- **Thread safety**: Not thread-safe.

### uvhttp_server_stop
- **Signature**: `uvhttp_error_t uvhttp_server_stop(uvhttp_server_t* server)`
- **Purpose**: Stop listening and close accepted connections (stop alone would leave them alive, so `uv_run` never returns). The server object itself is kept.
- **Preconditions**: `server` must be valid. Calling it on a non-listening server is a no-op for the listen side.
- **Postconditions**: `server->is_listening=0`. The listening handle is closed, every tracked connection is closed (asynchronously - keep turning the loop), and the WS keepalive timers are disabled.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` is NULL
  - An error from disabling WS connection management, when compiled in
- **Thread safety**: Not thread-safe.

### uvhttp_server_free
- **Signature**: `uvhttp_error_t uvhttp_server_free(uvhttp_server_t* server)`
- **Purpose**: Free all server resources. Must be called after stop.
- **Preconditions**: `server` must be valid. Should not be listening (call `stop` first).
- **Postconditions**: All server memory is freed. The `freed` flag prevents double-free. Any remaining connections are cleaned up.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` is NULL
  - Double-free is handled gracefully (returns UVHTTP_OK on second call)
- **Thread safety**: Not thread-safe.

### uvhttp_server_set_handler
- **Signature**: `uvhttp_error_t uvhttp_server_set_handler(uvhttp_server_t* server, uvhttp_request_handler_t handler)`
- **Purpose**: Set the default request handler for all requests
- **Preconditions**: `server` must be valid. `handler` must be non-NULL.
- **Postconditions**: `server->handler` is set to the provided handler.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` or `handler` is NULL
- **Thread safety**: Not thread-safe.

### uvhttp_server_take_router
- **Signature**: `uvhttp_error_t uvhttp_server_take_router(uvhttp_server_t* server, uvhttp_router_t* router)`
- **Purpose**: Hand a router over to the server for path-based request dispatching. Ownership transfers.
- **Preconditions**: `server` must be valid. `router` must be a valid router, or NULL when the server holds no router.
- **Postconditions**: `server->router` is set. **The server owns the router from this point and releases it in `uvhttp_server_free`; the caller must NOT call `uvhttp_router_free` on it** (doing so is a double free). There is no detach operation: a taken router can neither be replaced nor cleared. Passing the same router again is idempotent (returns `UVHTTP_OK`).
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` is NULL, or the server already owns a different router (overwriting would leak the previous one)
- **Thread safety**: Not thread-safe.
- **History**: Renamed from `uvhttp_server_set_router` in v3.0.0. "set" implied a borrow while the behavior was a transfer - that mismatch made the official embedding example double-free on its listen-failure path.

### uvhttp_server_take_context
- **Signature**: `uvhttp_error_t uvhttp_server_take_context(uvhttp_server_t* server, struct uvhttp_context* context)`
- **Purpose**: Hand a context object over to the server for shared state. Ownership transfers.
- **Preconditions**: `server` must be valid. `context` must be a valid context, or NULL when the server holds none.
- **Postconditions**: `server->context` is set. The server owns the context and releases it in `uvhttp_server_free`; the caller must NOT free it. No detach operation exists; passing the same context again is idempotent.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` is NULL, or the server already owns a different context
- **Thread safety**: Not thread-safe.
- **History**: Renamed from `uvhttp_server_set_context` in v3.0.0, for the same reason as `uvhttp_server_take_router`.

### uvhttp_server_listen_routes
- **Signature**: `uvhttp_error_t uvhttp_server_listen_routes(uv_loop_t* loop, const uvhttp_route_t* routes, size_t route_count, const char* host, int port, uvhttp_server_t** server)`
- **Purpose**: Atomic construction: create a server, install a route table, and start listening in one call - all-or-nothing.
- **Preconditions**: `loop` must be a valid, initialized `uv_loop_t`. `host` must be non-NULL. `routes` must be non-NULL when `route_count > 0`. Each entry needs a non-NULL `path` and `handler` and a method within `UVHTTP_ANY..UVHTTP_PATCH`. `server` must be a non-NULL out pointer.
- **Postconditions**: On success, `*server` points to a fully listening server with all routes installed. On any failure, `*server` is NULL and nothing is allocated - there is no partial state for the caller to roll back. Route entries are copied (the `routes` array may be freed by the caller afterwards); the router is internal to the server and its handle is not reachable afterwards, so later routes must be registered on a router before calling this (or via the five-step sequence).
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `loop`, `host`, or `server` is NULL; `route_count > 0` with NULL `routes`; an entry with NULL `path`/`handler` or an out-of-range method
  - `UVHTTP_ERROR_OUT_OF_MEMORY`: server or router allocation failed, or a route failed to register
  - `UVHTTP_ERROR_SERVER_LISTEN`: bind or listen syscall failed
- **Thread safety**: Not thread-safe. Must be called from the event loop thread.

### uvhttp_server_new_with_loop
- **Signature**: `uvhttp_error_t uvhttp_server_new_with_loop(uvhttp_server_t** server)`
- **Purpose**: Create a server that **owns** its event loop (`uv_loop_new` internally; released by `uvhttp_server_free`).
- **Preconditions**: `server` must be a non-NULL out pointer.
- **Postconditions**: `*server` is a valid, non-listening server with `config == NULL` and `context == NULL` (no context is created).
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` is NULL
  - `UVHTTP_ERROR_OUT_OF_MEMORY`: server or loop allocation failed
- **Thread safety**: Not thread-safe.
- **Note**: Prefer `uvhttp_server_new(loop, &server)` - the caller-owns-the-loop shape is what most embedding code already does. This entry exists for the rare case where the server should outlive the caller's loop.

### Removed in v3.0.0: the builder layer

`uvhttp_server_create`, `uvhttp_get/post/put/delete/any`,
`uvhttp_set_max_connections`, `uvhttp_server_run`, `uvhttp_server_stop_simple`,
`uvhttp_server_simple_free` and `uvhttp_serve` were removed together with the
`uvhttp_server_builder_t` type. uvhttp is an HTTP **library**: it hands out
primitives for the caller to compose, and it does not take over construction,
run the caller's event loop, or own the process lifecycle. Every capability the
builder offered has a primitive equivalent:

| Was | Use instead |
|---|---|
| `uvhttp_server_create(loop, host, port, &b)` + chained routes | `uvhttp_server_listen_routes(loop, routes, n, host, port, &server)` |
| builder + a router you keep a handle on | `uvhttp_server_new` + `uvhttp_router_new` + `uvhttp_router_add_route*` + `uvhttp_server_take_router` + `uvhttp_server_listen` |
| `uvhttp_set_max_connections(b, n)` | `uvhttp_config_update_max_connections(ctx, n)` on a context attached with `uvhttp_server_take_context` |
| `uvhttp_server_run(b)` / `stop_simple` | `uv_run(loop, UV_RUN_DEFAULT)` / `uvhttp_server_stop(server)` - the loop is the caller's |
| `uvhttp_server_simple_free(b)` | `uvhttp_server_free(server)` (releases the router it owns) |
| `uvhttp_serve(loop, host, port)` (one-key start, default route, blocking) | `uvhttp_server_listen_routes` with your own `routes[]`, then `uv_run` |


### uvhttp_server_enable_health_check
- **Signature**: `uvhttp_error_t uvhttp_server_enable_health_check(uvhttp_server_t* server, const char* path)`
- **Purpose**: Register a `{"status":"ok"}` handler at `path` for load-balancer probes.
- **Preconditions**: `server` and `path` must be non-NULL. A router is created if the server has none.
- **Postconditions**: `GET path` returns 200 `application/json` `{"status":"ok"}`.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` or `path` is NULL, or route registration failed
- **Thread safety**: Not thread-safe.

### uvhttp_server_enable_tls / uvhttp_server_disable_tls
- **Signature**: `uvhttp_error_t uvhttp_server_enable_tls(uvhttp_server_t* server, uvhttp_tls_context_t* tls_ctx)` / `uvhttp_error_t uvhttp_server_disable_tls(uvhttp_server_t* server)`
- **Purpose**: Enable or disable TLS on the server
- **Preconditions**: `server` must be valid. TLS must be compiled in (`UVHTTP_FEATURE_TLS`).
- **Postconditions**: `server->tls_enabled` is set accordingly.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: `server` is NULL
  - `UVHTTP_ERROR_TLS_INIT`: TLS context is invalid
- **Thread safety**: Not thread-safe.
- **Feature gate**: `#if UVHTTP_FEATURE_TLS`

## Behavior Rules

1. **Server-request binding**: Each incoming connection creates a `uvhttp_request_t` and `uvhttp_response_t` pair. The handler is called once per request.

2. **Handler dispatch priority**: If a router is set, the router is consulted first. If the router finds a matching handler, it is used. Otherwise, the default handler is used.

3. **Connection limit**: The server enforces `max_connections`. When the limit is reached, new connections receive a 503 response.

4. **Shutdown**: `uvhttp_server_stop` stops accepting new connections *and closes the accepted ones* - it is not a graceful drain. To drain, use `uvhttp_server_set_draining` (new requests get 503 + `Connection: close`) and stop once `uvhttp_server_get_stats` reports zero active connections. `uvhttp_server_free` cleans up all resources.

5. **Double-free protection**: The `freed` flag prevents double-free. Calling `uvhttp_server_free` twice is safe.

6. **Request filter**: The built-in rate limiter was removed in v3.0.0. `uvhttp_server_set_request_filter` runs one caller-supplied callback before routing; throttling policy (window, key, storage) belongs to the caller.

## Performance Requirements

- Connection acceptance: O(1) per new connection
- Handler dispatch: O(1) when router cache is used
- Memory: ~256 bytes per server instance (plus per-connection allocations)

## Test Requirements

- Server creation and destruction (with and without router, config, context)
- Listen on valid and invalid hosts/ports
- Stop and restart
- Multiple server instances on the same loop
- Connection limit enforcement
- Double-free protection
- Request filter dispatch (and the fallback reply when a filter stops a request without replying)
- Draining mode (`503` + `Connection: close` for new requests)
- `uvhttp_server_close_connections` brings the active count to zero
- TLS enable/disable
- WebSocket connection management enable/disable
- Handler dispatch with router and without
- Server configuration through the context (`uvhttp_server_take_context`)