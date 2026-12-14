/* UVHTTP Request Extended Coverage Test - Target: 60%+ */

#include "uvhttp_allocator.h"
#include "uvhttp_request.h"

#include <gtest/gtest.h>
#include <string.h>

/* ========== Test Request Get Functions ========== */

TEST(UvhttpRequestExtendedTest, GetMethodNullRequest) {
    const char* method = uvhttp_request_get_method(NULL);
    EXPECT_EQ(method, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetUrlNullRequest) {
    const char* url = uvhttp_request_get_url(NULL);
    EXPECT_EQ(url, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetPathNullRequest) {
    const char* path = uvhttp_request_get_path(NULL);
    EXPECT_EQ(path, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetQueryStringNullRequest) {
    const char* query = uvhttp_request_get_query_string(NULL);
    EXPECT_EQ(query, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetQueryParamNullRequest) {
    const char* param = uvhttp_request_get_query_param(NULL, "key");
    EXPECT_EQ(param, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetClientIpNullRequest) {
    const char* ip = uvhttp_request_get_client_ip(NULL);
    EXPECT_EQ(ip, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetBodyNullRequest) {
    const char* body = uvhttp_request_get_body(NULL);
    EXPECT_EQ(body, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetBodyLengthNullRequest) {
    size_t length = uvhttp_request_get_body_length(NULL);
    EXPECT_EQ(length, (size_t)0);
}

/* ========== Test Request Header Functions ========== */

TEST(UvhttpRequestExtendedTest, GetHeaderNullRequest) {
    const char* value = uvhttp_request_get_header(NULL, "Content-Type");
    EXPECT_EQ(value, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetHeaderNullName) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* value = uvhttp_request_get_header(&request, NULL);
    EXPECT_EQ(value, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetHeaderNonExistent) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* value =
        uvhttp_request_get_header(&request, "NonExistent-Header");
    EXPECT_EQ(value, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetHeaderAtNullRequest) {
    uvhttp_header_t* header = uvhttp_request_get_header_at(NULL, 0);
    EXPECT_EQ(header, (uvhttp_header_t*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetHeaderAtOutOfRange) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    uvhttp_header_t* header = uvhttp_request_get_header_at(&request, 999);
    EXPECT_EQ(header, (uvhttp_header_t*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetHeaderCountNullRequest) {
    size_t count = uvhttp_request_get_header_count(NULL);
    EXPECT_EQ(count, (size_t)0);
}

/* ========== Test Request Cleanup ========== */

TEST(UvhttpRequestExtendedTest, CleanupNullRequest) {
    /* Should not crash */
    uvhttp_request_cleanup(NULL);
}

TEST(UvhttpRequestExtendedTest, FreeNullRequest) {
    /* Should not crash */
    uvhttp_request_free(NULL);
}

/* ========== Test Request Foreach Header ========== */

TEST(UvhttpRequestExtendedTest, ForeachHeaderNullRequest) {
    /* Should not crash */
    uvhttp_request_foreach_header(NULL, NULL, NULL);
}

static void test_header_callback(const char* name, const char* value,
                                 void* user_data) {
    int* count = (int*)user_data;
    if (count) {
        (*count)++;
    }
}

TEST(UvhttpRequestExtendedTest, ForeachHeaderEmpty) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    int count = 0;
    uvhttp_request_foreach_header(&request, test_header_callback, &count);
    EXPECT_EQ(count, 0);
}

/* ========== Test Request Field Initialization ========== */

TEST(UvhttpRequestExtendedTest, RequestFieldsInitialization) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    /* Verify all important fields are initialized to zero */
    EXPECT_EQ(request.method, (uvhttp_method_t)0);
    EXPECT_EQ(request.parsing_complete, 0);
    EXPECT_EQ(request.header_count, (size_t)0);
    EXPECT_EQ(request.body_length, (size_t)0);
    EXPECT_EQ(request.body_capacity, (size_t)0);
    EXPECT_EQ(request.client, (uv_stream_t*)NULL);
    EXPECT_EQ(request.parser, (llhttp_t*)NULL);
    EXPECT_EQ(request.parser_settings, (llhttp_settings_t*)NULL);
    EXPECT_EQ(request.path, (char*)NULL);
    EXPECT_EQ(request.query, (char*)NULL);
    EXPECT_EQ(request.body, (char*)NULL);
    EXPECT_EQ(request.user_data, (void*)NULL);
    EXPECT_EQ(request.headers_extra, (uvhttp_header_t*)NULL);
}

/* ========== Test Request Add Header Edge Cases ========== */

TEST(UvhttpRequestExtendedTest, AddHeaderEmptyName) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    uvhttp_error_t result = uvhttp_request_add_header(&request, "", "value");
    /* 空 header 名按 RFC 7230 §3.2 非法（token 至少 1 字符），add_header
     * 应当拒绝。原测试 if/else 两分支都绿（失败→SUCCEED，成功→断言），
     * 等于从不验证。 */
    EXPECT_EQ(result, UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(request.header_count, 0u) << "被拒的空名不应留下条目";

    /* memset 将 headers_capacity 置零，首次 add_header 会分配 headers_extra；
     * 释放该动态扩展数组，避免内存泄漏。*/
    uvhttp_request_cleanup(&request);
}

TEST(UvhttpRequestExtendedTest, AddHeaderEmptyValue) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    /* 空 header VALUE 是合法的（RFC 7230: field-value 可为空），与空名不同。 */
    uvhttp_error_t result = uvhttp_request_add_header(&request, "name", "");
    EXPECT_EQ(result, UVHTTP_OK);
    EXPECT_EQ(request.header_count, 1u);

    /* 释放 add_header 分配的 headers_extra，避免内存泄漏。*/
    uvhttp_request_cleanup(&request);
}

TEST(UvhttpRequestExtendedTest, AddHeaderLongName) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    /* Test with very long header name */
    char long_name[1000];
    memset(long_name, 'a', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';

    uvhttp_error_t result =
        uvhttp_request_add_header(&request, long_name, "value");
    /* Long name might be rejected or truncated */

    /* 释放 add_header 分配的 headers_extra，避免内存泄漏。*/
    uvhttp_request_cleanup(&request);
}

TEST(UvhttpRequestExtendedTest, AddHeaderLongValue) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    /* Test with very long header value */
    char long_value[10000];
    memset(long_value, 'b', sizeof(long_value) - 1);
    long_value[sizeof(long_value) - 1] = '\0';

    uvhttp_error_t result =
        uvhttp_request_add_header(&request, "name", long_value);
    /* Long value might be rejected or truncated */

    /* 释放 add_header 分配的 headers_extra，避免内存泄漏。*/
    uvhttp_request_cleanup(&request);
}

/* ========== Test Request Get Query Param ========== */

TEST(UvhttpRequestExtendedTest, GetQueryParamNullName) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* param = uvhttp_request_get_query_param(&request, NULL);
    EXPECT_EQ(param, (const char*)NULL);
}

TEST(UvhttpRequestExtendedTest, GetQueryParamEmptyName) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* param = uvhttp_request_get_query_param(&request, "");
    EXPECT_EQ(param, (const char*)NULL);
}