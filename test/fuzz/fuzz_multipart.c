/*
 * libFuzzer harness for the streaming multipart/form-data parser.
 *
 * The input is interpreted as: [1 byte chunk hint][1 byte boundary length
 * L][L boundary bytes][rest = body]. The body is fed in chunk sizes derived
 * from the hint, so the fuzzer explores splits inside the boundary
 * delimiter, inside part headers and inside binary payloads - the cases the
 * unit tests can only sample.
 *
 * Note for seed corpora: the boundary bytes in the input are mapped to
 * printable letters ('a' + byte % 26) before they reach the parser, so the
 * body of a seed must delimit parts with the *mapped* boundary, not with the
 * raw bytes stored in the input.
 *
 * Callbacks count and checksum instead of storing, so memory stays bounded
 * no matter what the input claims.
 *
 * Build (clang + libFuzzer + ASan):
 *   clang -g -O1 -fsanitize=fuzzer,address -fno-omit-frame-pointer \
 *     -Iinclude test/fuzz/fuzz_multipart.c \
 *     build_static/dist/lib/libuvhttp.a \
 *     -Wl,--start-group \
 *     deps/llhttp/build/libllhttp.a deps/cjson/build/libcjson.a \
 *     deps/mbedtls/build/library/libmbedtls.a \
 *     deps/mbedtls/build/library/libmbedx509.a \
 *     deps/mbedtls/build/library/libmbedcrypto.a \
 *     deps/libuv/build/libuv.a -Wl,--end-group \
 *     -lpthread -lm -ldl -o fuzz_multipart
 *
 * Run:
 *   ./fuzz_multipart -max_total_time=60 -max_len=4096
 */
#include "uvhttp_multipart.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    size_t parts;
    size_t bytes;
    size_t checksum;
    size_t errors;
} counters_t;

static void on_begin(const char* name, const char* filename,
                     const char* content_type, void* user_data) {
    (void)name;
    (void)filename;
    (void)content_type;
    ((counters_t*)user_data)->parts++;
}

static int on_data(const char* data, size_t length, void* user_data) {
    counters_t* c = (counters_t*)user_data;
    c->bytes += length;
    for (size_t i = 0; i < length; ++i) {
        c->checksum = c->checksum * 31 + (unsigned char)data[i];
    }
    return 0;
}

static void on_end(void* user_data) { (void)user_data; }

static void on_error(const char* reason, void* user_data) {
    (void)reason;
    ((counters_t*)user_data)->errors++;
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 3) {
        return 0;
    }
    size_t chunk_hint = 1 + (data[0] % 64);
    size_t boundary_len = data[1] % 64;
    if (size < 2 + boundary_len + 1) {
        return 0;
    }
    const char* boundary = (const char*)data + 2;
    const char* body = (const char*)data + 2 + boundary_len;
    size_t body_len = size - 2 - boundary_len;

    char content_type[128];
    size_t used = 0;
    const char* prefix = "multipart/form-data; boundary=";
    size_t prefix_len = strlen(prefix);
    if (prefix_len + boundary_len >= sizeof(content_type)) {
        return 0;
    }
    memcpy(content_type, prefix, prefix_len);
    used = prefix_len;
    /* Map the boundary to printable characters so init accepts most inputs
     * and the fuzzer spends its time on the parser, not on rejection. */
    for (size_t i = 0; i < boundary_len; ++i) {
        content_type[used + i] = (char)('a' + ((unsigned char)boundary[i] % 26));
    }
    used += boundary_len;
    content_type[used] = '\0';

    counters_t counters = {0, 0, 0, 0};
    uvhttp_multipart_callbacks_t callbacks = {on_begin, on_data, on_end,
                                              on_error};
    uvhttp_multipart_parser_t parser;
    if (uvhttp_multipart_init(&parser, content_type, &callbacks, &counters) !=
        UVHTTP_OK) {
        return 0;
    }

    for (size_t off = 0; off < body_len; off += chunk_hint) {
        size_t n = body_len - off < chunk_hint ? body_len - off : chunk_hint;
        if (uvhttp_multipart_feed(&parser, body + off, n) != 0) {
            break;
        }
    }
    (void)uvhttp_multipart_finish(&parser);
    uvhttp_multipart_cleanup(&parser);
    return 0;
}
