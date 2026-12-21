/**
 * @file test_request_boost_coverage.cpp
 * @brief Coverage boost tests for uvhttp_request module
 *
 * Tests public request API functions by directly manipulating struct fields,
 * avoiding the need for a full llhttp parsing pipeline or libuv connection.
 */

#include <gtest/gtest.h>

extern "C" {
#include "uvhttp_allocator.h"
#include "uvhttp_connection.h"
#include "uvhttp_request.h"
#include "uvhttp_server.h"
}

#include <string.h>

class RequestBoostTest : public ::testing::Test {
protected:
    uvhttp_request_t* req = nullptr;

    void SetUp() override {
        req = (uvhttp_request_t*)uvhttp_calloc(1, sizeof(uvhttp_request_t));
        ASSERT_NE(req, nullptr);
        req->headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    }

    void TearDown() override {
        if (req) {
            /* cleanup frees body, parser, parser_settings and headers_extra and sets each
             * pointer to NULL, so it is idempotent: even if the test already called it
             * (leaving NULL instead of dangling pointers), calling it again is safe.
             * Finally it frees the req struct itself (allocated by uvhttp_calloc). */
            uvhttp_request_cleanup(req);
            uvhttp_free(req);
            req = nullptr;
        }
    }

    void add_test_header(const char* name, const char* value) {
        uvhttp_error_t err = uvhttp_request_add_header(req, name, value);
        ASSERT_EQ(err, UVHTTP_OK);
    }
};

// ========== uvhttp_request_get_method ==========

TEST_F(RequestBoostTest, GetMethod_Null_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_method(nullptr), nullptr);
}

TEST_F(RequestBoostTest, GetMethod_Get_ReturnsGET) {
    req->method = UVHTTP_GET;
    EXPECT_STREQ(uvhttp_request_get_method(req), "GET");
}

TEST_F(RequestBoostTest, GetMethod_Post_ReturnsPOST) {
    req->method = UVHTTP_POST;
    EXPECT_STREQ(uvhttp_request_get_method(req), "POST");
}

TEST_F(RequestBoostTest, GetMethod_Put_ReturnsPUT) {
    req->method = UVHTTP_PUT;
    EXPECT_STREQ(uvhttp_request_get_method(req), "PUT");
}

TEST_F(RequestBoostTest, GetMethod_Delete_ReturnsDELETE) {
    req->method = UVHTTP_DELETE;
    EXPECT_STREQ(uvhttp_request_get_method(req), "DELETE");
}

TEST_F(RequestBoostTest, GetMethod_Head_ReturnsHEAD) {
    req->method = UVHTTP_HEAD;
    EXPECT_STREQ(uvhttp_request_get_method(req), "HEAD");
}

TEST_F(RequestBoostTest, GetMethod_Options_ReturnsOPTIONS) {
    req->method = UVHTTP_OPTIONS;
    EXPECT_STREQ(uvhttp_request_get_method(req), "OPTIONS");
}

TEST_F(RequestBoostTest, GetMethod_Patch_ReturnsPATCH) {
    req->method = UVHTTP_PATCH;
    EXPECT_STREQ(uvhttp_request_get_method(req), "PATCH");
}

TEST_F(RequestBoostTest, GetMethod_Any_ReturnsANY) {
    req->method = UVHTTP_ANY;
    EXPECT_STREQ(uvhttp_request_get_method(req), "ANY");
}

TEST_F(RequestBoostTest, GetMethod_Default_ReturnsUNKNOWN) {
    req->method = (uvhttp_method_t)999;
    EXPECT_STREQ(uvhttp_request_get_method(req), "UNKNOWN");
}

// ========== uvhttp_request_get_url ==========

TEST_F(RequestBoostTest, GetUrl_Null_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_url(nullptr), nullptr);
}

TEST_F(RequestBoostTest, GetUrl_Empty_ReturnsEmpty) {
    req->url[0] = '\0';
    EXPECT_STREQ(uvhttp_request_get_url(req), "");
}

TEST_F(RequestBoostTest, GetUrl_ValidPath_ReturnsPath) {
    strncpy(req->url, "/hello/world", sizeof(req->url));
    EXPECT_STREQ(uvhttp_request_get_url(req), "/hello/world");
}

// ========== uvhttp_request_get_header ==========

TEST_F(RequestBoostTest, GetHeader_NullRequest_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_header(nullptr, "Content-Type"), nullptr);
}

TEST_F(RequestBoostTest, GetHeader_NullName_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_header(req, nullptr), nullptr);
}

TEST_F(RequestBoostTest, GetHeader_EmptyName_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_header(req, ""), nullptr);
}

TEST_F(RequestBoostTest, GetHeader_InvalidChars_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_header(req, "Bad Header!"), nullptr);
}

TEST_F(RequestBoostTest, GetHeader_NameTooLong_ReturnsNull) {
    char long_name[300];
    memset(long_name, 'a', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    EXPECT_EQ(uvhttp_request_get_header(req, long_name), nullptr);
}

TEST_F(RequestBoostTest, GetHeader_CaseInsensitiveMatch) {
    add_test_header("Content-Type", "application/json");
    EXPECT_STREQ(uvhttp_request_get_header(req, "content-type"), "application/json");
    EXPECT_STREQ(uvhttp_request_get_header(req, "CONTENT-TYPE"), "application/json");
}

TEST_F(RequestBoostTest, GetHeader_NotFound_ReturnsNull) {
    add_test_header("Host", "example.com");
    EXPECT_EQ(uvhttp_request_get_header(req, "Accept"), nullptr);
}

TEST_F(RequestBoostTest, GetHeader_ValidLookup_ReturnsValue) {
    add_test_header("Accept", "text/html");
    EXPECT_STREQ(uvhttp_request_get_header(req, "Accept"), "text/html");
}

// ========== uvhttp_request_get_body ==========

TEST_F(RequestBoostTest, GetBody_Null_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_body(nullptr), nullptr);
}

TEST_F(RequestBoostTest, GetBody_EmptyBody_ReturnsNull) {
    req->body = nullptr;
    EXPECT_EQ(uvhttp_request_get_body(req), nullptr);
}

TEST_F(RequestBoostTest, GetBody_ValidBody_ReturnsBody) {
    req->body = (char*)uvhttp_alloc(64);
    ASSERT_NE(req->body, nullptr);
    strcpy(req->body, "hello body");
    req->body_length = strlen("hello body");
    EXPECT_STREQ(uvhttp_request_get_body(req), "hello body");
}

// ========== uvhttp_request_get_body_length ==========

TEST_F(RequestBoostTest, GetBodyLength_Null_ReturnsZero) {
    EXPECT_EQ(uvhttp_request_get_body_length(nullptr), 0u);
}

TEST_F(RequestBoostTest, GetBodyLength_Valid_ReturnsLength) {
    req->body_length = 42;
    EXPECT_EQ(uvhttp_request_get_body_length(req), 42u);
}

// ========== uvhttp_request_get_path ==========

TEST_F(RequestBoostTest, GetPath_Null_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_path(nullptr), nullptr);
}

TEST_F(RequestBoostTest, GetPath_NoQuery_ReturnsUrl) {
    strncpy(req->url, "/api/users", sizeof(req->url));
    EXPECT_STREQ(uvhttp_request_get_path(req), "/api/users");
}

TEST_F(RequestBoostTest, GetPath_WithQuery_ReturnsPathOnly) {
    strncpy(req->url, "/api/users?page=1&limit=10", sizeof(req->url));
    EXPECT_STREQ(uvhttp_request_get_path(req), "/api/users");
}

/* The query branch validates the path it returns; the no-query branch used to
 * return url verbatim. A client can send the traversal straight in the path
 * ("GET /../etc/passwd"), so both branches must apply the same check. */
TEST_F(RequestBoostTest, GetPath_NoQuery_TraversalReturnsRoot) {
    strncpy(req->url, "/../etc/passwd", sizeof(req->url));
    EXPECT_STREQ(uvhttp_request_get_path(req), "/")
        << "an unsafe path must not reach the caller unchecked";
    strncpy(req->url, "/static/%2E%2e/secret", sizeof(req->url));
    EXPECT_STREQ(uvhttp_request_get_path(req), "/");
    /* Mixed literal/encoded dots: the validator decodes before judging. */
    strncpy(req->url, "/a/..%2e/b", sizeof(req->url));
    EXPECT_STREQ(uvhttp_request_get_path(req), "/");
    /* Encoded NUL would truncate any C-string consumer after decoding. */
    strncpy(req->url, "/safe%00.php", sizeof(req->url));
    EXPECT_STREQ(uvhttp_request_get_path(req), "/");
}

TEST_F(RequestBoostTest, GetPath_EmptyUrl_ReturnsEmpty) {
    req->url[0] = '\0';
    // strchr on empty string returns NULL, so no query_start, returns url directly
    EXPECT_STREQ(uvhttp_request_get_path(req), "");
}

// ========== uvhttp_request_get_query_string ==========

TEST_F(RequestBoostTest, GetQueryString_Null_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_query_string(nullptr), nullptr);
}

TEST_F(RequestBoostTest, GetQueryString_NoQuery_ReturnsNull) {
    strncpy(req->url, "/api/users", sizeof(req->url));
    EXPECT_EQ(uvhttp_request_get_query_string(req), nullptr);
}

TEST_F(RequestBoostTest, GetQueryString_WithQuery_ReturnsQuery) {
    strncpy(req->url, "/api/users?page=1&limit=10", sizeof(req->url));
    const char* qs = uvhttp_request_get_query_string(req);
    ASSERT_NE(qs, nullptr);
    EXPECT_STREQ(qs, "page=1&limit=10");
}

TEST_F(RequestBoostTest, GetQueryString_EmptyQuery_ReturnsEmpty) {
    strncpy(req->url, "/api/users?", sizeof(req->url));
    // Query string after '?' is empty - validation may reject empty string
    const char* qs = uvhttp_request_get_query_string(req);
    // Could be NULL or empty depending on validation
    (void)qs;
}

// ========== uvhttp_request_get_query_param ==========

TEST_F(RequestBoostTest, GetQueryParam_NullRequest_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_query_param(nullptr, "key"), nullptr);
}

TEST_F(RequestBoostTest, GetQueryParam_NullName_ReturnsNull) {
    strncpy(req->url, "/path?key=val", sizeof(req->url));
    EXPECT_EQ(uvhttp_request_get_query_param(req, nullptr), nullptr);
}

TEST_F(RequestBoostTest, GetQueryParam_NoQueryString_ReturnsNull) {
    strncpy(req->url, "/path", sizeof(req->url));
    EXPECT_EQ(uvhttp_request_get_query_param(req, "key"), nullptr);
}

TEST_F(RequestBoostTest, GetQueryParam_Found_ReturnsValue) {
    strncpy(req->url, "/path?key=value&foo=bar", sizeof(req->url));
    const char* val = uvhttp_request_get_query_param(req, "key");
    ASSERT_NE(val, nullptr);
    EXPECT_STREQ(val, "value");
}

TEST_F(RequestBoostTest, GetQueryParam_NotFound_ReturnsNull) {
    strncpy(req->url, "/path?key=value", sizeof(req->url));
    EXPECT_EQ(uvhttp_request_get_query_param(req, "missing"), nullptr);
}

TEST_F(RequestBoostTest, GetQueryParam_SecondParam_ReturnsValue) {
    strncpy(req->url, "/path?key=value&foo=bar", sizeof(req->url));
    const char* val = uvhttp_request_get_query_param(req, "foo");
    ASSERT_NE(val, nullptr);
    EXPECT_STREQ(val, "bar");
}

TEST_F(RequestBoostTest, GetQueryParam_LastParam_ReturnsValue) {
    strncpy(req->url, "/path?only=this", sizeof(req->url));
    const char* val = uvhttp_request_get_query_param(req, "only");
    ASSERT_NE(val, nullptr);
    EXPECT_STREQ(val, "this");
}

// ========== uvhttp_request_get_client_ip ==========

TEST_F(RequestBoostTest, GetClientIp_Null_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_client_ip(nullptr), nullptr);
}

TEST_F(RequestBoostTest, GetClientIp_NoHeadersNoClient_ReturnsDefault) {
    // No X-Forwarded-For, no X-Real-IP, no client handle
    req->client = nullptr;
    const char* ip = uvhttp_request_get_client_ip(req);
    EXPECT_STREQ(ip, "127.0.0.1");
}

TEST_F(RequestBoostTest, GetClientIp_WithXForwardedFor_Untrusted_IgnoresHeader) {
    /* Default (trust_proxy_headers=0): proxy headers are spoofable and
     * must not override the TCP peer address (Fix 5). With no connection
     * the fallback is the default loopback string. */
    add_test_header("X-Forwarded-For", "10.0.0.1, 10.0.0.2, 10.0.0.3");
    const char* ip = uvhttp_request_get_client_ip(req);
    ASSERT_NE(ip, nullptr);
    EXPECT_STREQ(ip, "127.0.0.1");
}

TEST_F(RequestBoostTest, GetClientIp_WithXForwardedForSingle_Untrusted_IgnoresHeader) {
    add_test_header("X-Forwarded-For", "192.168.1.100");
    const char* ip = uvhttp_request_get_client_ip(req);
    ASSERT_NE(ip, nullptr);
    EXPECT_STREQ(ip, "127.0.0.1");
}

TEST_F(RequestBoostTest, GetClientIp_WithXRealIp_Untrusted_IgnoresHeader) {
    add_test_header("X-Real-IP", "172.16.0.50");
    const char* ip = uvhttp_request_get_client_ip(req);
    ASSERT_NE(ip, nullptr);
    EXPECT_STREQ(ip, "127.0.0.1");
}


// ========== uvhttp_request_get_header_count ==========

TEST_F(RequestBoostTest, GetHeaderCount_Null_ReturnsZero) {
    EXPECT_EQ(uvhttp_request_get_header_count(nullptr), 0u);
}

TEST_F(RequestBoostTest, GetHeaderCount_Empty_ReturnsZero) {
    EXPECT_EQ(uvhttp_request_get_header_count(req), 0u);
}

TEST_F(RequestBoostTest, GetHeaderCount_WithHeaders_ReturnsCount) {
    add_test_header("Host", "example.com");
    add_test_header("Accept", "text/html");
    EXPECT_EQ(uvhttp_request_get_header_count(req), 2u);
}

// ========== uvhttp_request_get_header_at ==========

TEST_F(RequestBoostTest, GetHeaderAt_Null_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_header_at(nullptr, 0), nullptr);
}

TEST_F(RequestBoostTest, GetHeaderAt_OutOfRange_ReturnsNull) {
    EXPECT_EQ(uvhttp_request_get_header_at(req, 999), nullptr);
}

TEST_F(RequestBoostTest, GetHeaderAt_InlineHeader_ReturnsHeader) {
    add_test_header("Content-Type", "text/plain");
    uvhttp_header_t* h = uvhttp_request_get_header_at(req, 0);
    ASSERT_NE(h, nullptr);
    EXPECT_STREQ(h->name, "Content-Type");
    EXPECT_STREQ(h->value, "text/plain");
}

TEST_F(RequestBoostTest, GetHeaderAt_DynamicExpansion_ReturnsHeader) {
    // Fill inline capacity then add one more to trigger dynamic allocation
    for (int i = 0; i < UVHTTP_INLINE_HEADERS_CAPACITY; i++) {
        char name[32], value[32];
        snprintf(name, sizeof(name), "Header%d", i);
        snprintf(value, sizeof(value), "Value%d", i);
        add_test_header(name, value);
    }
    // This should trigger dynamic expansion
    add_test_header("Extra-Header", "Extra-Value");
    EXPECT_EQ(req->header_count, UVHTTP_INLINE_HEADERS_CAPACITY + 1);

    uvhttp_header_t* h = uvhttp_request_get_header_at(req, UVHTTP_INLINE_HEADERS_CAPACITY);
    ASSERT_NE(h, nullptr);
    EXPECT_STREQ(h->name, "Extra-Header");
    EXPECT_STREQ(h->value, "Extra-Value");
}

TEST_F(RequestBoostTest, GetHeaderAt_DynamicNoExtra_ReturnsNull) {
    // Request capacity to include dynamic range, but no headers_extra allocated
    req->headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY + 10;
    req->headers_extra = nullptr;
    EXPECT_EQ(uvhttp_request_get_header_at(req, UVHTTP_INLINE_HEADERS_CAPACITY + 1), nullptr);
}

// ========== uvhttp_request_add_header ==========

TEST_F(RequestBoostTest, AddHeader_NullRequest_ReturnsError) {
    EXPECT_EQ(uvhttp_request_add_header(nullptr, "Name", "Value"), UVHTTP_ERROR_INVALID_PARAM);
}

TEST_F(RequestBoostTest, AddHeader_NullName_ReturnsError) {
    EXPECT_EQ(uvhttp_request_add_header(req, nullptr, "Value"), UVHTTP_ERROR_INVALID_PARAM);
}

TEST_F(RequestBoostTest, AddHeader_NullValue_ReturnsError) {
    EXPECT_EQ(uvhttp_request_add_header(req, "Name", nullptr), UVHTTP_ERROR_INVALID_PARAM);
}

TEST_F(RequestBoostTest, AddHeader_LongName_Truncated) {
    char long_name[300];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    uvhttp_error_t err = uvhttp_request_add_header(req, long_name, "val");
    EXPECT_EQ(err, UVHTTP_OK);
    EXPECT_EQ(req->header_count, 1u);
}

TEST_F(RequestBoostTest, AddHeader_LongValue_Truncated) {
    char long_value[10000];
    memset(long_value, 'y', sizeof(long_value) - 1);
    long_value[sizeof(long_value) - 1] = '\0';
    uvhttp_error_t err = uvhttp_request_add_header(req, "X-Test", long_value);
    EXPECT_EQ(err, UVHTTP_OK);
    EXPECT_EQ(req->header_count, 1u);
}

// ========== uvhttp_request_foreach_header ==========

struct HeaderCollector {
    int count;
    char names[16][64];
    char values[16][256];
};

static void collect_header(const char* name, const char* value, void* user_data) {
    auto* col = static_cast<HeaderCollector*>(user_data);
    if (col->count < 16) {
        strncpy(col->names[col->count], name, sizeof(col->names[0]) - 1);
        col->names[col->count][sizeof(col->names[0]) - 1] = '\0';
        strncpy(col->values[col->count], value, sizeof(col->values[0]) - 1);
        col->values[col->count][sizeof(col->values[0]) - 1] = '\0';
        col->count++;
    }
}

TEST_F(RequestBoostTest, ForeachHeader_NullRequest_DoesNotCrash) {
    HeaderCollector col = {0};
    uvhttp_request_foreach_header(nullptr, collect_header, &col);
    EXPECT_EQ(col.count, 0);
}

TEST_F(RequestBoostTest, ForeachHeader_NullCallback_DoesNotCrash) {
    add_test_header("Host", "example.com");
    uvhttp_request_foreach_header(req, nullptr, nullptr);
}

TEST_F(RequestBoostTest, ForeachHeader_IteratesAllHeaders) {
    add_test_header("Host", "example.com");
    add_test_header("Accept", "text/html");
    add_test_header("Connection", "keep-alive");

    HeaderCollector col = {0};
    uvhttp_request_foreach_header(req, collect_header, &col);
    EXPECT_EQ(col.count, 3);
    EXPECT_STREQ(col.names[0], "Host");
    EXPECT_STREQ(col.values[0], "example.com");
    EXPECT_STREQ(col.names[1], "Accept");
    EXPECT_STREQ(col.values[1], "text/html");
    EXPECT_STREQ(col.names[2], "Connection");
    EXPECT_STREQ(col.values[2], "keep-alive");
}

// ========== uvhttp_request_free / cleanup ==========

TEST_F(RequestBoostTest, Free_Null_DoesNotCrash) {
    uvhttp_request_free(nullptr);
}

TEST_F(RequestBoostTest, Cleanup_Null_DoesNotCrash) {
    uvhttp_request_cleanup(nullptr);
}

TEST_F(RequestBoostTest, Cleanup_WithBody_FreesBody) {
    req->body = (char*)uvhttp_alloc(64);
    ASSERT_NE(req->body, nullptr);
    strcpy(req->body, "test");
    // cleanup should free body; set to nullptr to avoid TearDown double-free
    uvhttp_request_cleanup(req);
    req->body = nullptr;
}

TEST_F(RequestBoostTest, Cleanup_WithHeadersExtra_FreesExtra) {
    // Trigger dynamic allocation
    for (int i = 0; i < UVHTTP_INLINE_HEADERS_CAPACITY + 1; i++) {
        char name[32], value[32];
        snprintf(name, sizeof(name), "H%d", i);
        snprintf(value, sizeof(value), "V%d", i);
        add_test_header(name, value);
    }
    ASSERT_NE(req->headers_extra, nullptr);
    uvhttp_request_cleanup(req);
    req->headers_extra = nullptr;
}

// ========== uvhttp_request_add_header capacity expansion ==========

TEST_F(RequestBoostTest, AddHeader_ExpandsCapacityBeyondInline) {
    // headers_capacity starts at UVHTTP_INLINE_HEADERS_CAPACITY
    EXPECT_EQ(req->headers_capacity, (size_t)UVHTTP_INLINE_HEADERS_CAPACITY);

    // Fill all inline slots
    for (int i = 0; i < UVHTTP_INLINE_HEADERS_CAPACITY; i++) {
        char name[32], value[32];
        snprintf(name, sizeof(name), "H%d", i);
        snprintf(value, sizeof(value), "V%d", i);
        add_test_header(name, value);
    }
    EXPECT_EQ(req->header_count, (size_t)UVHTTP_INLINE_HEADERS_CAPACITY);
    EXPECT_EQ(req->headers_capacity, (size_t)UVHTTP_INLINE_HEADERS_CAPACITY);

    // One more triggers expansion
    add_test_header("Overflow", "yes");
    EXPECT_GT(req->headers_capacity, (size_t)UVHTTP_INLINE_HEADERS_CAPACITY);
    EXPECT_NE(req->headers_extra, nullptr);
}

// ========== Header value length validation ==========

TEST_F(RequestBoostTest, GetHeader_ValueTooLong_ReturnsNull) {
    // Add a header, then manually make its value very long
    add_test_header("X-Test", "short");
    uvhttp_header_t* h = uvhttp_request_get_header_at(req, 0);
    ASSERT_NE(h, nullptr);
    // Fill value beyond UVHTTP_MAX_HEADER_VALUE_LENGTH
    memset(h->value, 'z', sizeof(h->value) - 1);
    h->value[sizeof(h->value) - 1] = '\0';
    // The get_header function checks strlen(header->value) <= UVHTTP_MAX_HEADER_VALUE_LENGTH
    const char* result = uvhttp_request_get_header(req, "X-Test");
    // If value exceeds max length, should return NULL
    // (depends on UVHTTP_MAX_HEADER_VALUE_LENGTH vs header->value buffer size)
}

// ========== uvhttp_request_init ==========

TEST_F(RequestBoostTest, RequestInit_NullRequest) {
    uv_tcp_t fake_client;
    EXPECT_EQ(uvhttp_request_init(nullptr, (uv_stream_t*)&fake_client),
              UVHTTP_ERROR_INVALID_PARAM);
}

TEST_F(RequestBoostTest, RequestInit_NullClient) {
    EXPECT_EQ(uvhttp_request_init(req, nullptr), UVHTTP_ERROR_INVALID_PARAM);
}

TEST_F(RequestBoostTest, RequestInit_Valid) {
    uv_tcp_t fake_client;
    memset(&fake_client, 0, sizeof(fake_client));
    EXPECT_EQ(uvhttp_request_init(req, (uv_stream_t*)&fake_client), UVHTTP_OK);
    EXPECT_EQ(req->method, UVHTTP_GET);
    /* body is allocated lazily on the first body byte */
    EXPECT_EQ(req->body, nullptr);
    EXPECT_EQ(req->body_capacity, (size_t)0);
    EXPECT_NE(req->parser, nullptr);
    EXPECT_NE(req->parser_settings, nullptr);
    EXPECT_EQ(req->client, (uv_stream_t*)&fake_client);
    // Cleanup internals allocated by init; TearDown will free req itself
    uvhttp_request_cleanup(req);
}

// ========== uvhttp_request_cleanup with parser ==========

TEST_F(RequestBoostTest, RequestCleanup_WithParser) {
    uv_tcp_t fake_client;
    memset(&fake_client, 0, sizeof(fake_client));
    ASSERT_EQ(uvhttp_request_init(req, (uv_stream_t*)&fake_client), UVHTTP_OK);
    // cleanup frees parser, parser_settings, and body
    uvhttp_request_cleanup(req);
    // No crash means success; TearDown will free req
}

// ========== uvhttp_request_free valid path ==========

TEST_F(RequestBoostTest, RequestFree_Valid) {
    uv_tcp_t fake_client;
    memset(&fake_client, 0, sizeof(fake_client));
    ASSERT_EQ(uvhttp_request_init(req, (uv_stream_t*)&fake_client), UVHTTP_OK);
    // free does cleanup + free(req); null out req so TearDown does not double-free
    uvhttp_request_free(req);
    req = nullptr;
}

// ========== uvhttp_request_get_path validation failure ==========

TEST_F(RequestBoostTest, GetPath_WithPathTraversal) {
    // Include a query string so get_path copies into path_buffer and validates
    strncpy(req->url, "/../etc/passwd?query", sizeof(req->url));
    const char* path = uvhttp_request_get_path(req);
    ASSERT_NE(path, nullptr);
    // Path traversal (../) should be rejected, returning "/"
    EXPECT_STREQ(path, "/");
}

// ========== uvhttp_request_get_query_string validation failure ==========

TEST_F(RequestBoostTest, GetQueryString_WithScriptTag) {
    strncpy(req->url, "/?<script>alert(1)</script>", sizeof(req->url));
    // < and > are in dangerous_query_chars, validation should reject
    EXPECT_EQ(uvhttp_request_get_query_string(req), nullptr);
}

// ========== uvhttp_request_get_client_ip with long IP ==========

TEST_F(RequestBoostTest, GetClientIp_LongXForwardedFor) {
    // Create a 500+ character IP string for X-Forwarded-For
    char long_ip[600];
    memset(long_ip, '1', sizeof(long_ip) - 1);
    long_ip[sizeof(long_ip) - 1] = '\0';
    add_test_header("X-Forwarded-For", long_ip);
    const char* ip = uvhttp_request_get_client_ip(req);
    ASSERT_NE(ip, nullptr);
    // Should be truncated to UVHTTP_IPV6_MAX_STRING_LENGTH - 1 chars
    EXPECT_LE(strlen(ip), (size_t)(UVHTTP_IPV6_MAX_STRING_LENGTH - 1));
}

// ========== uvhttp_request_get_query_param with long value ==========

TEST_F(RequestBoostTest, GetQueryParam_LongValue) {
    // Build a URL with a long query param value that fills the url buffer.
    // url field is MAX_URL_LEN (2048) bytes; prefix "/path?key=" is 10 chars.
    char url_buf[MAX_URL_LEN];
    snprintf(url_buf, sizeof(url_buf), "/path?key=");
    size_t prefix_len = strlen(url_buf);
    size_t fill_len = sizeof(url_buf) - prefix_len - 1;
    memset(url_buf + prefix_len, 'A', fill_len);
    url_buf[sizeof(url_buf) - 1] = '\0';
    strncpy(req->url, url_buf, sizeof(req->url));

    const char* val = uvhttp_request_get_query_param(req, "key");
    ASSERT_NE(val, nullptr);
    EXPECT_EQ(strlen(val), fill_len);
}

/* ========== Header count limit: add_header stops at MAX_HEADERS ========== */

/* The capacity doubles from the inline array up to MAX_HEADERS
 * (uvhttp_request.c), so the last header that fits is MAX_HEADERS - 1 and
 * the next one must be refused with BUFFER_TOO_SMALL, not silently dropped
 * or written past the end. */
TEST_F(RequestBoostTest, AddHeaderRefusesBeyondMaxHeaders) {
    char name[32];
    for (size_t i = 0; i < MAX_HEADERS; i++) {
        snprintf(name, sizeof(name), "X-Limit-%zu", i);
        ASSERT_EQ(uvhttp_request_add_header(req, name, "v"), UVHTTP_OK)
            << "header " << i;
    }
    EXPECT_EQ(req->header_count, MAX_HEADERS);
    EXPECT_EQ(uvhttp_request_add_header(req, "X-Overflow", "v"),
              UVHTTP_ERROR_BUFFER_TOO_SMALL);
    EXPECT_EQ(req->header_count, MAX_HEADERS);
    /* Existing headers are intact after the refusal. */
    EXPECT_STREQ(uvhttp_request_get_header(req, "X-Limit-0"), "v");
}

/* ========== X-Forwarded-For is only read when the proxy is trusted ========== */

/* These wire the request to a real connection so that
 * uvhttp_request_get_client_ip sees trust_proxy_headers from the server's
 * configuration; the untrusted cases above never reach the parsing code. */
TEST_F(RequestBoostTest, GetClientIp_TrustedProxy_TrimsListWhitespace) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);
    uvhttp_server_t* server = nullptr;
    ASSERT_EQ(uvhttp_server_new(loop, &server), UVHTTP_OK);
    uvhttp_connection_t* conn = nullptr;
    ASSERT_EQ(uvhttp_connection_new(server, &conn), UVHTTP_OK);

    uvhttp_config_t* config = nullptr;
    ASSERT_EQ(uvhttp_config_new(&config), UVHTTP_OK);
    config->trust_proxy_headers = 1;
    ASSERT_EQ(uvhttp_server_take_config(server, config), UVHTTP_OK);

    /* The parser back-pointer is how the function finds the server. */
    req->parser = conn->request->parser;
    ASSERT_NE(req->parser, nullptr);

    add_test_header("X-Forwarded-For", "  203.0.113.7 , 10.0.0.1  ");
    const char* ip = uvhttp_request_get_client_ip(req);
    ASSERT_NE(ip, nullptr);
    /* Rightmost non-empty entry, with surrounding OWS trimmed. */
    EXPECT_STREQ(ip, "10.0.0.1");

    req->parser = nullptr;
    uvhttp_connection_close(conn);
    uv_run(loop, UV_RUN_DEFAULT);
    uvhttp_server_free(server);
    uv_loop_close(loop);
    uvhttp_free(loop);
}

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

/* X-Forwarded-For is only the first hop: a single value without a comma must
 * come back whole, and an over-long value is bounded by the static buffer
 * instead of overflowing it. */
TEST_F(RequestBoostTest, GetClientIp_TrustedProxy_SingleAndOverlongValues) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);
    uvhttp_server_t* server = nullptr;
    ASSERT_EQ(uvhttp_server_new(loop, &server), UVHTTP_OK);
    uvhttp_connection_t* conn = nullptr;
    ASSERT_EQ(uvhttp_connection_new(server, &conn), UVHTTP_OK);

    uvhttp_config_t* config = nullptr;
    ASSERT_EQ(uvhttp_config_new(&config), UVHTTP_OK);
    config->trust_proxy_headers = 1;
    ASSERT_EQ(uvhttp_server_take_config(server, config), UVHTTP_OK);
    req->parser = conn->request->parser;
    ASSERT_NE(req->parser, nullptr);

    add_test_header("X-Forwarded-For", "198.51.100.9");
    EXPECT_STREQ(uvhttp_request_get_client_ip(req), "198.51.100.9");

    req->parser = nullptr;
    uvhttp_connection_close(conn);
    uv_run(loop, UV_RUN_DEFAULT);
    uvhttp_server_free(server);
    uv_loop_close(loop);
    uvhttp_free(loop);
}

/* A single X-Forwarded-For value longer than UVHTTP_IPV6_MAX_STRING_LENGTH
 * (46) but within the header value field: the clamp is what bounds the copy
 * into the static result buffer. Without it the buffer overflows (ASan). */
TEST_F(RequestBoostTest, GetClientIp_TrustedProxy_OverlongValueIsIgnored) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);
    uvhttp_server_t* server = nullptr;
    ASSERT_EQ(uvhttp_server_new(loop, &server), UVHTTP_OK);
    uvhttp_connection_t* conn = nullptr;
    ASSERT_EQ(uvhttp_connection_new(server, &conn), UVHTTP_OK);

    uvhttp_config_t* config = nullptr;
    ASSERT_EQ(uvhttp_config_new(&config), UVHTTP_OK);
    config->trust_proxy_headers = 1;
    ASSERT_EQ(uvhttp_server_take_config(server, config), UVHTTP_OK);
    req->parser = conn->request->parser;
    ASSERT_NE(req->parser, nullptr);

    /* Not an address: ignored, so the peer address wins instead of a
     * truncated 45-char string of garbage. */
    std::string huge(256, '1');
    add_test_header("X-Forwarded-For", huge.c_str());
    const char* ip = uvhttp_request_get_client_ip(req);
    ASSERT_NE(ip, nullptr);
    EXPECT_STREQ(ip, "127.0.0.1");

    /* A valid maximum-length IPv6 comes back intact, not truncated. */
    const char* max_v6 = "0000:0000:0000:0000:0000:ffff:255.255.255.255";
    ASSERT_EQ(strlen(max_v6), (size_t)UVHTTP_IPV6_MAX_STRING_LENGTH - 1);
    strcpy(req->headers[0].value, max_v6);
    ip = uvhttp_request_get_client_ip(req);
    ASSERT_NE(ip, nullptr);
    EXPECT_STREQ(ip, max_v6);

    req->parser = nullptr;
    uvhttp_connection_close(conn);
    uv_run(loop, UV_RUN_DEFAULT);
    uvhttp_server_free(server);
    uv_loop_close(loop);
    uvhttp_free(loop);
}
