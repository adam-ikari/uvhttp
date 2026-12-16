# uvhttp PR #348 code review

**Scope**: `sync/qwrt-to-main` -> `main`, 7 commits, 15 files, 862+/108-
**PR title**: fix: qwrt embedding fixes -- method enum map, real gzip, fallthrough, static index
**Method**: static analysis + build and run (`UVHTTP_FEATURE_ROUTER_CACHE=1`) + GDB evidence

## 1. Severe defects (memory safety / crash, reproduced)

### S1. `cache_optimized_router_t` layout incompatible -> out-of-bounds read + segfault (reproduced)

- **Location**: `cache_optimized_router_t` in `src/uvhttp_router_cache.c` vs `uvhttp_router_t` in `include/uvhttp_router.h`
- **Problem**:
  - `uvhttp_router_t` (public struct) has 17 fields, **120 bytes** in total: `use_trie`, `route_count`, `node_pool`, `root_index`, `node_pool_size`, `node_pool_used`, `array_routes`, `array_route_count`, `array_capacity`, `static_prefix`, `static_context`, `static_data`, `static_data_len`, `static_handler`, `fallback_context`, `fallback_handler`.
  - `cache_optimized_router_t` (router_cache's internal struct) has only 2 fields, about **40 bytes**: `hash_table` (32 bytes) + `total_routes` (8 bytes).
  - `uvhttp_router_new()` allocates `cache_optimized_router_t` (40 bytes), but the code casts it to `uvhttp_router_t*` at `src/uvhttp_request.c:515` and reads `router->static_context` (offset 72) -- **reading garbage 32 bytes past the allocation**.
- **Trigger**: with `UVHTTP_FEATURE_ROUTER_CACHE=1` any request can hit it: when no route matches, `router->static_context` is read, the garbage is non-zero, the static handler branch is taken, and the garbage is used as a pointer in `uvhttp_static_handle_request(ctx=0xc0, ...)` -> **segfault**.
- **Measured output**:
  ```
  Program received signal SIGSEGV, Segmentation fault.
  #4 uvhttp_safe_strncpy(dest=..., src=0x8f8 <error: Cannot access memory at address 0x8f8>)
  #5 uvhttp_static_handle_request(ctx=0xc0, ...)
  #6 on_message_complete (parser=...) at uvhttp_request.c:527
  ```
- **Root cause**: the `router_cache` module is by design incompatible with the public `uvhttp_router_t` -- it implements only the routing table and not `static_context`, `fallback_context`, etc. The module had never worked since it was introduced, because of a compile error (duplicate `case 'P':` label); PR #348 fixed the compile error, which exposed the ABI incompatibility as a runtime crash.
- **Suggested fix**: **ROUTER_CACHE=1 is not production-usable**. Either embed `uvhttp_router_t` as the leading part of `cache_optimized_router_t`, or remove the router_cache module, or provide valid initialization for every missing field.

### S2. `find_in_hash_table` does not match UVHTTP_ANY routes -> all routes break

- **Location**: `src/uvhttp_router_cache.c:260` (`find_in_hash_table`)
- **Problem**: the match condition is `entry->method == method` with **no check for `entry->method == UVHTTP_ANY`**. Both `uvhttp_any()` and `uvhttp_router_add_route()` register routes as `UVHTTP_ANY(0)`. When a request arrives, `fast_method_parse("GET")` returns `UVHTTP_GET(1)`, `1 != 0` -> **every `uvhttp_any` route 404s**.
- **Compare**: `uvhttp_router.c` (the non-caching version) handles `route->method == UVHTTP_ANY` correctly in both `find_array_route` and trie matching.
- **Measured result**:
  ```
  [  FAILED  ] DefaultHandlerTest.DefaultRoute_RespondsWithUnifiedApiBody
  Response: HTTP/1.1 404 Not Found
  ```
- **Fix**: change line 260 of `find_in_hash_table` to:
  ```c
  if (strcmp(entry->path, path) == 0 &&
      (entry->method == method || entry->method == UVHTTP_ANY)) {
  ```

---

## 2. Code quality issues (no crash, but worth noting)

### L1. Compressing an empty body `uvhttp_compress_gzip(empty_body)` returns INVALID_PARAM

- **Location**: `src/uvhttp_response.c:67` (the new `input_len == 0` guard)
- The old code called `compress2` on an empty body and produced a valid zlib stream; the new code rejects empty input. Since compression only runs when `body_length >= compress_threshold`, and the threshold is usually > 0, the practical impact is limited. But note: with `compress_threshold = 0`, compressing an empty body now falls back to the raw data, which differs from the old behavior.

### L2. Silent truncation of input bodies > 4GB (theoretical)

- **Location**: `uvhttp_compress_gzip` in `src/uvhttp_response.c`
- `zs.avail_in = (uInt)(input_len > 0xFFFFFFFFUL ? 0xFFFFFFFFUL : input_len)`: the input is truncated to 4GB-1, deflate processes only the first 4GB, and CRC32/ISIZE are similarly truncated by `crc32()`'s uInt argument. For a response body > 4GB this produces a silently corrupt gzip stream. The old `compress2` took a `uLong` length and did not have this problem.
- **Fix**: return `UVHTTP_ERROR_IO_ERROR` for `input_len > UINT_MAX` so it falls back to uncompressed.

### L3. gzip cache `total_memory` does not count struct overhead

- `total_memory` tracks only `compressed_len`, not the per-entry cost of `gzip_cache_entry_t` (~40 bytes/entry). The "memory budget guarantee" of `max_memory_usage` is therefore approximate.

### L4. `set_max_entries` silently ineffective above `capacity`

- `uvhttp_gzip_cache_set_max_entries(cache, N)` sets `cache->max_entries = N` but leaves `capacity` (the real array size) unchanged. When `N > capacity`, the count-based eviction loop in `put()` is never true, and once the slots are full `slot < 0` -> the cache is silently skipped.

### L5. router_cache has no hash-table growth path

- `add_to_hash_table` calls `hash_table_resize` when `count >= threshold`. Is `hash_table_resize` fully implemented? Confirmed: it exists, allocates a new table and rehashes. The initial size comes from `UVHTTP_ROUTER_HASH_BASE_SIZE`, which is not visible in the code, but that is not a problem per se.

### L6. Comment typos

- `include/uvhttp_server.h`: `/* 48bytes - paddingto64bytes */` is missing spaces
- `include/uvhttp_response.h`: the `_padding2` comment changed from 10 to 8 ints while the type did not change

## 3. Commit-by-commit review

### Commit 1: `34e9046` fix(router_cache): fix duplicate case labels and undefined method references

**Review: correct.** It fixed the two `case 'P':` labels in `fast_method_parse()` (a compile error) and the `UVHTTP_TRACE`/`UVHTTP_CONNECT` references (which do not exist in `uvhttp_method_t`), and cleaned up the matching entries in `uvhttp_method_to_string`. **But those fixes made the router_cache module usable and simultaneously exposed the two runtime defects S1 (struct incompatibility) and S2 (UVHTTP_ANY mismatch).**

### Commit 2: `933b5fd` feat(server): fall through to the server handler on route miss

**Review: sound design, with risk.** The new `conn->server->handler` fallthrough lets an embedder install a catch-all handler. Note that:
- The handler is set with `uvhttp_server_set_handler`, via the builder's chained API (`uvhttp_get`/`uvhttp_post` etc. register into the **route table** and do not touch the `server->handler` field).
- If the handler does not send a response, the connection hangs. But that is the existing contract of route handlers, not a new problem.
- A static-path miss now falls through to the handler before 404 instead of 404ing directly; a behavior difference, but in the right direction: a more flexible embedder model.

### Commit 3: `433912e` fix(static): keep the leading slash in index file paths

**Review: correct.** It fixed index file paths lacking a leading `/` in `uvhttp_static_handle_request`, which `uvhttp_validate_url_path` rejected (403). The path concatenation logic is correct.

### Commit 4: `e3d968c` fix(integration): qwrt embedding fixes -- method enum mapping, real gzip, WS case-insensitive

**Review:** contains three independent fixes:
1. **`llhttp_method_to_uvhttp` mapping**: correct. The two enums do not line up, and the old direct cast corrupted POST/PUT/DELETE/HEAD/PATCH. The mapping function is correct.
2. **Real gzip stream**: correct. It moved from `compress2` (a zlib wrapper) to `deflateInit2` (raw deflate) + a gzip header (RFC 1952). The magic bytes, CRC32 and ISIZE in the gzip header are all correct. Note L2 (>4GB truncation) and L1 (empty body).
3. **WS case-insensitivity**: already on main (upstream #334/#335 merged); this commit keeps the main version. Confirmed `uvhttp_websocket.c` is unchanged.

### Commit 5: `1ce0bfc` test: update method enum assertions

**Review: correct.** Assertions such as `(uvhttp_method_t)HTTP_POST` became `UVHTTP_POST`. It also fixed the `RouterDispatch_PostMethodMatch` test, which had registered `UVHTTP_PUT` as a workaround for POST because the enums did not line up. Now that the mapping is correct it uses `UVHTTP_POST` -- a test correction, not a cover-up.

### Commit 6: `78c28f3` perf(response): cache gzip output by body-content hash (LRU)

**Review:** the gzip LRU cache keys on xxhash64(body content, length). On a hit, `body_to_send = cached` is only used to `memcpy` into the freshly allocated `response_data` buffer and is **not freed**, so **there is no UAF**. On a miss, the compressed result is stored in the cache (a copy). The design is safe overall. Note L3 (approximate memory budget) and L4 (set_max_entries above capacity).

### Commit 7: `97bd21a` refactor(gzip-cache): modularize the gzip LRU cache -- drop static globals, mount it on the server

**Review:** it moved the gzip cache out of a static global in `response.c` into a separate `uvhttp_gzip_cache.c/.h` module owned by `uvhttp_server_t`. `uvhttp_response_t` borrows it via a `gzip_cache` pointer (8 bytes taken from `_padding2`, so the struct size is unchanged). `uvhttp_connection_new` assigns `server->gzip_cache` to `response->gzip_cache`. `uvhttp_server_free` releases the cache after closing connections. The design is correct with no leaks.

## 4. Suggested fix priority

| Priority | Defect | Cost | Note |
|----------|--------|------|------|
| **P0** | **S1: router_cache struct layout incompatible** | high | Crash; fatal with ROUTER_CACHE=1. Needs a redesign or disabling the module |
| **P0** | **S2: find_in_hash_table ignores UVHTTP_ANY** | 1 line | All routes break; every `uvhttp_any()` call 404s |
| P2 | L1 empty-body compression fallback | small | Only matters with `compress_threshold=0` |
| P2 | L2 >4GB input truncation | small | Theoretical; HTTP response bodies > 4GB are very rare |
| P3 | L3-L5 | small | Code quality |

## 5. Overall conclusion

**Of PR #348's 7 commits, commits 1-5 head in the right direction, but the router_cache module fixed by commit 1 has a fundamental ABI incompatibility.**

- **Method mapping, gzip format, static path, fallthrough handler**: correct; can be merged.
- **router_cache module**: after the compile error was fixed, S1 (struct layout) and S2 (UVHTTP_ANY) cause a runtime crash and broken routing. **Until the ROUTER_CACHE module is properly fixed or rewritten, disable the ROUTER_CACHE path in the builder API** (i.e. `uvhttp_router_new` ignores the feature when `UVHTTP_FEATURE_ROUTER_CACHE=1` and uses the standard router).
- **gzip cache module**: sound design, no memory-safety issues; can be merged.

**Suggested order of action**:
1. Patch `router_cache.c` to fix S2 (UVHTTP_ANY matching), though that only solves part of it
2. Turn off the `ROUTER_CACHE=1` configuration (documenting that "the module is deprecated because of a struct incompatibility")
3. Merge the remaining safe changes
4. Later, rewrite router_cache as a real caching layer that embeds `uvhttp_router_t` as a prefix
