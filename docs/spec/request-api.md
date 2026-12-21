# Request API Spec

## Overview

The Request module parses incoming HTTP requests using llhttp, provides
access to request method, path, headers, query parameters, and body.

## Interfaces

### uvhttp_request_init
- **Signature**: `uvhttp_error_t uvhttp_request_init(uvhttp_request_t* request, uv_stream_t* client)`
- **Purpose**: Initialize a request object for a client connection
- **Preconditions**: `request` must be a valid pointer to uninitialized memory. `client` must be a valid stream handle (TCP or Unix-domain pipe).
- **Postconditions**: Request is initialized with empty state, ready for parsing.
- **Error conditions**:
  - `UVHTTP_ERROR_INVALID_PARAM`: request or client is NULL. When request is non-NULL it has been zeroed first, so `uvhttp_request_cleanup` is safe even after a failed init.
- **Thread safety**: Not thread-safe.

### uvhttp_request_cleanup
- **Signature**: `void uvhttp_request_cleanup(uvhttp_request_t* request)`
- **Purpose**: Free request resources (body, headers)
- **Preconditions**: `request` must be valid.
- **Postconditions**: All allocated fields are freed. Pointers are NULLed.
- **Thread safety**: Not thread-safe.

### uvhttp_request_get_method
- **Signature**: `const char* uvhttp_request_get_method(uvhttp_request_t* request)`
- **Purpose**: Get the HTTP method string
- **Preconditions**: `request` must be valid.
- **Returns**: Method string (e.g., "GET", "POST"), or NULL if not yet parsed.
- **Thread safety**: Thread-safe for reads.

### uvhttp_request_get_path
- **Signature**: `const char* uvhttp_request_get_path(uvhttp_request_t* request)`
- **Purpose**: Get the request path
- **Preconditions**: `request` must be valid.
- **Returns**: Path string (e.g., "/api/users") in per-call static storage, valid until the next call; NULL for a NULL request, "" when no URL was parsed. Copy it to keep it longer.
- **Thread safety**: Not thread-safe (shared static buffer).

### uvhttp_request_get_header
- **Signature**: `const char* uvhttp_request_get_header(uvhttp_request_t* request, const char* name)`
- **Purpose**: Get a specific header value
- **Preconditions**: `request` must be valid. `name` must be non-NULL.
- **Returns**: Header value string, or NULL if not found.
- **Error conditions**: Returns NULL if request or name is NULL.
- **Thread safety**: Thread-safe for reads.

### uvhttp_request_get_query_param
- **Signature**: `const char* uvhttp_request_get_query_param(uvhttp_request_t* request, const char* name)`
- **Purpose**: Get a specific query parameter value
- **Preconditions**: `request` must be valid. `name` must be non-NULL.
- **Returns**: Parameter value string, or NULL if not found.
- **Thread safety**: Thread-safe for reads.

### uvhttp_request_get_body
- **Signature**: `const char* uvhttp_request_get_body(uvhttp_request_t* request)`
- **Purpose**: Get the request body
- **Preconditions**: `request` must be valid.
- **Returns**: Body pointer, or NULL if empty.
- **Thread safety**: Thread-safe for reads.

### uvhttp_request_get_body_length
- **Signature**: `size_t uvhttp_request_get_body_length(uvhttp_request_t* request)`
- **Purpose**: Get the request body length
- **Preconditions**: `request` must be valid.
- **Returns**: Body length in bytes.
- **Thread safety**: Thread-safe for reads.

### uvhttp_request_get_client_ip
- **Signature**: `const char* uvhttp_request_get_client_ip(uvhttp_request_t* request)`
- **Purpose**: Get the client IP address
- **Preconditions**: `request` must be valid.
- **Returns**: IP address string in per-call static storage, valid until the next call. Copy it to keep it longer.
  - Without `config->trust_proxy_headers`: the TCP peer address. IPv4 peers on a dual-stack (`"::"`) listener are reported as plain IPv4 (`127.0.0.1`, not `::ffff:127.0.0.1`).
  - With it: the rightmost non-empty `X-Forwarded-For` entry (each proxy appends, so the leftmost is client-controlled), else `X-Real-IP`, else the peer. An entry that is not an IPv4/IPv6 literal is ignored and the peer address is used.
- **Thread safety**: Not thread-safe (shared static buffer).

### uvhttp_request_foreach_header
- **Signature**: `void uvhttp_request_foreach_header(uvhttp_request_t* request, uvhttp_header_callback_t callback, void* user_data)`
- **Purpose**: Iterate over all request headers
- **Preconditions**: `request` must be valid. `callback` must be non-NULL.
- **Thread safety**: Thread-safe for reads.

## Behavior Rules

1. **Parsing**: HTTP parsing is done via llhttp callbacks. The request object is populated incrementally as data arrives.

2. **Header limits**: Maximum header count is `UVHTTP_MAX_HEADERS` (64). Maximum header name length is 256 bytes. Maximum header value length is 4096 bytes. An over-limit header block is rejected with `431 Request Header Fields Too Large`.

3. **URL limits**: Maximum URL length is 2048 bytes; an over-long request target is rejected with `414 URI Too Long`. Path traversal (`../`) is checked and rejected. Absolute-form targets (`GET http://host/path`) are accepted and normalized to origin-form before routing (RFC 9112 §3.2.2); `OPTIONS *` is answered `200` by the server itself.

4. **Body limits**: Maximum body size is the compile-time `UVHTTP_MAX_BODY_SIZE` (default 1 MB). Larger bodies are rejected with `413 Payload Too Large`.

5. **Query parsing**: Query parameters are parsed from the URL. Parameter names and values are validated for dangerous characters.

6. **Header validation**: Header names must be alphanumeric with hyphens. Header values are checked for control characters.

7. **Framing errors**: Ambiguous or invalid framing (repeated `Content-Length`, `Content-Length` together with `Transfer-Encoding`, invalid chunk sizes, obs-fold) is rejected with `400 Bad Request` and the connection is closed (RFC 9112 §9.6).

## Test Requirements

- Method, path, header access
- Query parameter extraction
- Body access
- NULL parameter handling for all accessors
- Header iteration
- URL validation (path traversal rejection)
- Maximum limits enforcement
- Empty request handling