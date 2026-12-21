# uvhttp WebSocket code review

**Scope**: `src/uvhttp_websocket.c` (1118 lines), the call chain in `src/uvhttp_connection.c`, and the tests in `test/unit/test_websocket_boost_coverage.cpp`
**Method**: code review plus ASan reproduction (double free / leak / fragmentation reassembly were all compiled and run)

## 1. Severe defects (memory safety / security, reproduced)

### S1. Double free (confirmed by ASan)
- **Location**: `src/uvhttp_websocket.c:235` (`uvhttp_free(buffer)` in `uvhttp_ws_build_frame`) and `:531` (`uvhttp_free(buffer)` in `uvhttp_ws_send_frame`)
- **Trigger**: a client (`is_server=0`) calls `uvhttp_ws_send_*` while the context's DRBG is not initialized (context is NULL, or `ws_drbg_initialized=0`). The mask branch of `build_frame` frees the caller's buffer, then the error branch of `send_frame` frees it again -> **double free / UAF**.
- **Corroborating signal**: of the 3 error branches in `build_frame`, only the mask branch frees the buffer and the others do not -- inconsistent behavior, which suggests that free was added by mistake.
- **Measured output**: `ERROR: AddressSanitizer: attempting double-free ... uvhttp_ws_build_frame:235 ... uvhttp_ws_send_frame:531`
- **Fix**: delete `uvhttp_free(buffer)` at line 235 of `uvhttp_ws_build_frame` (the buffer belongs to the caller).

### S2. Every send leaks its send buffer (confirmed by ASan)
- **Location**: `uvhttp_ws_send_frame` in `src/uvhttp_websocket.c`: the success path (`send`/`mbedtls_ssl_write` succeeded) **never frees** `buffer`. Only the two error paths do.
- **Impact**: every successful WebSocket send leaks `buffer_size` bytes. Frequent sends on a long-lived connection is a steady memory-exhaustion DoS.
- **Measured output**: `LeakSanitizer: 500000 byte(s) leaked in 20000 allocation(s)` (20000 sends of 25 bytes).
- **Fix**: `uvhttp_free(buffer)` after a successful `send`/`ssl` send, before `return UVHTTP_OK`.

### S3. Fragmented-message reassembly broken + CONTINUATION frames silently dropped (reproduced)
- **Location**: `uvhttp_ws_process_data` in `src/uvhttp_websocket.c` (~lines 820-890)
- **Problem**: the fragment path is entered only for `opcode == TEXT || BINARY`; `UVHTTP_WS_OPCODE_CONTINUATION` (0x0) is **never handled**. RFC 6455 §5.4 requires CONTINUATION frames (including the final one) to carry the rest of the data after a non-final fragment. Here CONTINUATION frames enter neither the TEXT/BINARY branch nor the CLOSE/PING branch, so they are dropped entirely.
- **Consequence**: a standard multi-frame fragmented message can never complete reassembly and `on_message` never fires; `fragmented_message` stays around until the connection closes.
- **Measured output**: after sending `TEXT(FIN=0,"Hel")` + `CONTINUATION(FIN=1,"lo")`, `msg_called=0` (on_message was not called).
- **Note**: the existing test `test_websocket_boost_coverage.cpp` already **acknowledges** this defect -- a comment says "this implementation only enters the fragment path for TEXT/BINARY opcodes" -- and "completes" fragmentation with same-opcode TEXT/BINARY FIN frames (not an RFC-legal sequence). That is the anti-pattern of adapting the test to a wrong implementation: the test hides the defect instead of exposing it.

### S4. Unbounded fragment accumulation + integer overflow + NULL dereference (memory DoS)
- **Location**: `src/uvhttp_websocket.c:835-867`
- **Problem**:
  1. `config.max_message_size` is assigned in `uvhttp_ws_connection_create` and then **never used in process_data**. An attacker can send non-FIN fragments endlessly; `fragmented_capacity` doubles each time and `realloc` grows without bound until OOM (each frame is bounded by max_frame_size, but the total is not).
  2. `fragmented_size + header.payload_length` (size_t addition) and `fragmented_capacity *= 2` can both overflow.
  3. `fragmented_capacity = header.payload_length * 2` can overflow.
  4. The return values of `uvhttp_alloc` / `uvhttp_realloc` are `memcpy`'d into without a NULL check -> crash on OOM.
- **Fix**: check `fragmented_size + payload_length <= max_message_size` before accumulating; guard the capacity doubling against overflow; check allocation results.

## 2. Protocol compliance defects (RFC 6455)

### M1. RSV bits not validated
- `parse_frame_header` parses `rsv1/2/3`, but `process_data` never checks them. RFC 6455 §5.2: with no negotiated extension, a non-zero RSV is a protocol error and the connection **must be closed**. Invalid frames are currently accepted silently.

### M2. Control frames with payload > 125 not rejected
- RFC 6455 §5.5: a control frame (PING/PONG/CLOSE) must have payload <= 125 and must not be fragmented; a violation must close the connection. The PING path (:940-955) does not check the length and echoes the payload as-is, so an oversized ping gets an oversized pong.

### M3. 64-bit length high bit / shortest encoding not validated
- RFC 6455 §5.2: with length=127 the most significant bit of the 64-bit length must be 0 (>= 2^63 is invalid), and lengths should use the shortest encoding. `parse_frame_header` checks neither (max_frame_size is a backstop, but this is a compliance gap).

### M4. Case-sensitive handshake header matching
- `uvhttp_ws_verify_handshake_response` / `uvhttp_ws_handshake_server` match with `strstr("Sec-WebSocket-Accept:")`, `strstr("Sec-WebSocket-Key:")`, `strstr("Upgrade: websocket")`. HTTP header names are case-insensitive (RFC 7230 §3.2), so a valid handshake with different casing is rejected. The same applies to the Connection header `strstr(...,"Upgrade")` in `websocket_protocol_detector`.

### M5. Protocol errors drop the connection without a close frame (1002)
- The new unmasked check returns `INVALID_PARAM` -> `uvhttp_connection_websocket_close` **closes TCP directly** (its implementation does not send a close frame). RFC 6455 §7.1.7 recommends sending a 1002 close frame before closing on a protocol error. The current behavior satisfies the §5.1 "MUST close" but does not complete the close handshake as best practice suggests.

## 3. Code quality issues

### L1. `no_sanitize("address")` hides instead of fixing
- `uvhttp_ws_close` uses `__attribute__((no_sanitize("address")))` to dodge ASan. The comment calls it a "false positive", but this takes the function out of ASan's protection entirely, so a real out-of-bounds access would go unnoticed. Find the root cause instead of disabling the sanitizer.

### L2. Duplicated comment
- `uvhttp_ws_close` (:582-588) has two nearly identical comment blocks, apparently a merge-conflict leftover.

### L3. Wrong return type for `build_frame`
- It is declared to return `uvhttp_error_t` (int enum) but actually returns `total_size` (size_t). For frames > 2GB the value truncates to a negative int, so `frame_len < 0` in `send_frame` misfires. It should return `ssize_t`/`size_t`.

### L4. Truncating the length to int in `recv_frame`
- `ret != (int)frame->header.payload_length` and `ret != (int)(header_size-2)`: converting a uint64_t length to int is implementation-defined, and the comparison can misfire above INT_MAX.

## 4. Review of the branch changes themselves (uncommitted)

The new server-side unmasked-frame rejection (`conn->is_server && !header.mask -> INVALID_PARAM`) is **the right direction**, matching RFC 6455 §5.1, and the test helper `build_raw_frame` now sends masked frames accordingly, which is self-consistent. Two notes:
1. The check returns before `total_frame_size` is known -- the connection closes as soon as the 2-byte unmasked header is parsed. That satisfies "MUST close" and is acceptable.
2. On trigger it disconnects without a 1002 close frame (see M5).

## 5. Suggested fix priority

| Priority | Defect | Cost | Note |
|----------|--------|------|------|
| P0 | S1 double free | delete 1 line | Crash/UAF, triggered by any client sending before the DRBG is ready |
| P0 | S2 leak per send | add 1 free | Steady memory DoS; must be fixed in production |
| P1 | S3 CONTINUATION unhandled | medium | Fragmented messages are completely broken + the test must be rewritten as an RFC-legal sequence |
| P1 | S4 unbounded/overflowing fragments | medium | Memory DoS; enforce max_message_size where fragments accumulate |
| P2 | M1-M5 | small-medium | Protocol compliance |
| P3 | L1-L4 | small | Code quality |
