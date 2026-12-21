#include "test_loop_helper.h"

#include <gtest/gtest.h>
#include <string.h>
#include <uv.h>
#include <uvhttp_allocator.h>
#include <uvhttp_constants.h>
#include <uvhttp_request.h>
#include <uvhttp_server.h>

/* 测试请求初始化 NULL 客户端 */
TEST(UvhttpRequestTest, InitNullClient) {
    uvhttp_request_t request;
    int result = uvhttp_request_init(&request, (uv_stream_t*)NULL);
    EXPECT_EQ(result, -1);
}

/* 测试请求初始化 NULL 请求 */
TEST(UvhttpRequestTest, InitNullRequest) {
    TestLoop loop;
    ASSERT_TRUE(loop.is_valid());

    uv_tcp_t client;
    uv_tcp_init(loop.get(), &client);

    int result = uvhttp_request_init(NULL, (uv_stream_t*)&client);
    EXPECT_EQ(result, -1);
}

/* 测试请求初始化 */
TEST(UvhttpRequestTest, Init) {
    TestLoop loop;
    ASSERT_TRUE(loop.is_valid());

    uv_tcp_t client;
    uv_tcp_init(loop.get(), &client);

    uvhttp_request_t request;
    int result = uvhttp_request_init(&request, (uv_stream_t*)&client);
    EXPECT_EQ(result, 0);
    EXPECT_NE(request.parser, nullptr);
    EXPECT_NE(request.parser_settings, nullptr);
    /* body is allocated lazily on the first body byte */
    EXPECT_EQ(request.body, nullptr);
    EXPECT_EQ(request.body_capacity, (size_t)0);
    EXPECT_EQ(request.method, UVHTTP_GET);
    EXPECT_EQ(request.body_length, 0);
    EXPECT_EQ(request.header_count, 0);

    uvhttp_request_cleanup(&request);
}

/* 测试请求清理 NULL 请求 */
TEST(UvhttpRequestTest, CleanupNull) {
    uvhttp_request_cleanup(NULL);
    /* 不应该崩溃 */
}

/* 测试请求清理 */
TEST(UvhttpRequestTest, Cleanup) {
    TestLoop loop;
    ASSERT_TRUE(loop.is_valid());

    uv_tcp_t client;
    uv_tcp_init(loop.get(), &client);

    uvhttp_request_t request;
    uvhttp_request_init(&request, (uv_stream_t*)&client);

    uvhttp_request_cleanup(&request);
    /* 不应该崩溃 */
}

/* 测试请求释放 NULL 请求 */
TEST(UvhttpRequestTest, FreeNull) {
    uvhttp_request_free(NULL);
    /* 不应该崩溃 */
}

/* 测试请求释放 */
TEST(UvhttpRequestTest, Free) {
    uvhttp_request_t* request =
        (uvhttp_request_t*)uvhttp_alloc(sizeof(uvhttp_request_t));
    ASSERT_NE(request, nullptr);

    TestLoop loop;
    ASSERT_TRUE(loop.is_valid());

    uv_tcp_t client;
    uv_tcp_init(loop.get(), &client);

    uvhttp_request_init(request, (uv_stream_t*)&client);

    uvhttp_request_free(request);
    /* 不应该崩溃 */
}

/* 测试获取方法 NULL 请求 */
TEST(UvhttpRequestTest, GetMethodNull) {
    const char* method = uvhttp_request_get_method(NULL);
    EXPECT_EQ(method, nullptr);
}

/* 测试获取方法 GET */
TEST(UvhttpRequestTest, GetMethodGET) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.method = UVHTTP_GET;

    const char* method = uvhttp_request_get_method(&request);
    EXPECT_STREQ(method, "GET");
}

/* 测试获取方法 POST */
TEST(UvhttpRequestTest, GetMethodPOST) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.method = UVHTTP_POST;

    const char* method = uvhttp_request_get_method(&request);
    EXPECT_STREQ(method, "POST");
}

/* 测试获取方法 PUT */
TEST(UvhttpRequestTest, GetMethodPUT) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.method = UVHTTP_PUT;

    const char* method = uvhttp_request_get_method(&request);
    EXPECT_STREQ(method, "PUT");
}

/* 测试获取方法 DELETE */
TEST(UvhttpRequestTest, GetMethodDELETE) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.method = UVHTTP_DELETE;

    const char* method = uvhttp_request_get_method(&request);
    EXPECT_STREQ(method, "DELETE");
}

/* 测试获取方法 HEAD */
TEST(UvhttpRequestTest, GetMethodHEAD) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.method = UVHTTP_HEAD;

    const char* method = uvhttp_request_get_method(&request);
    EXPECT_STREQ(method, "HEAD");
}

/* 测试获取方法 OPTIONS */
TEST(UvhttpRequestTest, GetMethodOPTIONS) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.method = UVHTTP_OPTIONS;

    const char* method = uvhttp_request_get_method(&request);
    EXPECT_STREQ(method, "OPTIONS");
}

/* 测试获取方法 PATCH */
TEST(UvhttpRequestTest, GetMethodPATCH) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.method = UVHTTP_PATCH;

    const char* method = uvhttp_request_get_method(&request);
    EXPECT_STREQ(method, "PATCH");
}

/* 测试获取方法 UNKNOWN */
TEST(UvhttpRequestTest, GetMethodUNKNOWN) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.method = (uvhttp_method_t)999;

    const char* method = uvhttp_request_get_method(&request);
    EXPECT_STREQ(method, "UNKNOWN");
}

/* 测试获取 URL NULL 请求 */
TEST(UvhttpRequestTest, GetUrlNull) {
    const char* url = uvhttp_request_get_url(NULL);
    EXPECT_EQ(url, nullptr);
}

/* 测试获取 URL */
TEST(UvhttpRequestTest, GetUrl) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path");

    const char* url = uvhttp_request_get_url(&request);
    EXPECT_STREQ(url, "/test/path");
}

/* 测试获取 URL 空字符串 */
TEST(UvhttpRequestTest, GetUrlEmpty) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.url[0] = '\0';

    const char* url = uvhttp_request_get_url(&request);
    EXPECT_STREQ(url, "");
}

/* 测试获取头部 NULL 请求 */
TEST(UvhttpRequestTest, GetHeaderNullRequest) {
    const char* header = uvhttp_request_get_header(NULL, "Content-Type");
    EXPECT_EQ(header, nullptr);
}

/* 测试获取头部 NULL 名称 */
TEST(UvhttpRequestTest, GetHeaderNullName) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* header = uvhttp_request_get_header(&request, NULL);
    EXPECT_EQ(header, nullptr);
}

/* 测试获取头部空名称 */
TEST(UvhttpRequestTest, GetHeaderEmptyName) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* header = uvhttp_request_get_header(&request, "");
    EXPECT_EQ(header, nullptr);
}

/* 测试获取头部名称过长 */
TEST(UvhttpRequestTest, GetHeaderNameTooLong) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    char long_name[UVHTTP_MAX_HEADER_NAME_LENGTH + 10];
    memset(long_name, 'a', sizeof(long_name));
    long_name[sizeof(long_name) - 1] = '\0';

    const char* header = uvhttp_request_get_header(&request, long_name);
    EXPECT_EQ(header, nullptr);
}

/* 测试获取头部非法字符 */
TEST(UvhttpRequestTest, GetHeaderInvalidChars) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* header = uvhttp_request_get_header(&request, "Content-Type@");
    EXPECT_EQ(header, nullptr);
}

/* 测试获取头部未初始化 */
TEST(UvhttpRequestTest, GetHeaderUninitialized) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* header = uvhttp_request_get_header(&request, "Content-Type");
    EXPECT_EQ(header, nullptr);
}

/* 测试获取头部不存在的头部 */
TEST(UvhttpRequestTest, GetHeaderNotFound) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.header_count = 0;

    const char* header = uvhttp_request_get_header(&request, "Content-Type");
    EXPECT_EQ(header, nullptr);
}

/* 测试获取头部 */
TEST(UvhttpRequestTest, GetHeader) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    strcpy(request.headers[0].name, "Content-Type");
    strcpy(request.headers[0].value, "application/json");
    request.header_count = 1;

    const char* header = uvhttp_request_get_header(&request, "Content-Type");
    EXPECT_STREQ(header, "application/json");
}

/* 测试获取头部不区分大小写 */
TEST(UvhttpRequestTest, GetHeaderCaseInsensitive) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    strcpy(request.headers[0].name, "Content-Type");
    strcpy(request.headers[0].value, "application/json");
    request.header_count = 1;

    const char* header = uvhttp_request_get_header(&request, "content-type");
    EXPECT_STREQ(header, "application/json");

    header = uvhttp_request_get_header(&request, "CONTENT-TYPE");
    EXPECT_STREQ(header, "application/json");
}

/* 测试获取头部多个头部 */
TEST(UvhttpRequestTest, GetHeaderMultiple) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    strcpy(request.headers[0].name, "Content-Type");
    strcpy(request.headers[0].value, "application/json");
    strcpy(request.headers[1].name, "Authorization");
    strcpy(request.headers[1].value, "Bearer token");
    strcpy(request.headers[2].name, "User-Agent");
    strcpy(request.headers[2].value, "TestClient");
    request.header_count = 3;

    const char* header = uvhttp_request_get_header(&request, "Content-Type");
    EXPECT_STREQ(header, "application/json");

    header = uvhttp_request_get_header(&request, "Authorization");
    EXPECT_STREQ(header, "Bearer token");

    header = uvhttp_request_get_header(&request, "User-Agent");
    EXPECT_STREQ(header, "TestClient");
}

/* 测试获取 Body NULL 请求 */
TEST(UvhttpRequestTest, GetBodyNull) {
    const char* body = uvhttp_request_get_body(NULL);
    EXPECT_EQ(body, nullptr);
}

/* 测试获取 Body */
TEST(UvhttpRequestTest, GetBody) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.body = (char*)uvhttp_alloc(100);
    strcpy(request.body, "test body");
    request.body_length = 9;

    const char* body = uvhttp_request_get_body(&request);
    EXPECT_STREQ(body, "test body");

    uvhttp_free(request.body);
}

/* 测试获取 Body 空字符串 */
TEST(UvhttpRequestTest, GetBodyEmpty) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.body = (char*)uvhttp_alloc(100);
    request.body[0] = '\0';
    request.body_length = 0;

    const char* body = uvhttp_request_get_body(&request);
    EXPECT_STREQ(body, "");

    uvhttp_free(request.body);
}

/* 测试获取 Body 长度 NULL 请求 */
TEST(UvhttpRequestTest, GetBodyLengthNull) {
    size_t length = uvhttp_request_get_body_length(NULL);
    EXPECT_EQ(length, 0);
}

/* 测试获取 Body 长度 */
TEST(UvhttpRequestTest, GetBodyLength) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.body = (char*)uvhttp_alloc(100);
    strcpy(request.body, "test body");
    request.body_length = 9;

    size_t length = uvhttp_request_get_body_length(&request);
    EXPECT_EQ(length, 9);

    uvhttp_free(request.body);
}

/* 测试获取 Body 长度为 0 */
TEST(UvhttpRequestTest, GetBodyLengthZero) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.body = (char*)uvhttp_alloc(100);
    request.body[0] = '\0';
    request.body_length = 0;

    size_t length = uvhttp_request_get_body_length(&request);
    EXPECT_EQ(length, 0);

    uvhttp_free(request.body);
}

/* 测试获取路径 NULL 请求 */
TEST(UvhttpRequestTest, GetPathNull) {
    const char* path = uvhttp_request_get_path(NULL);
    EXPECT_EQ(path, nullptr);
}

/* 测试获取路径 NULL URL */
TEST(UvhttpRequestTest, GetPathNullUrl) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.url[0] = '\0';

    const char* path = uvhttp_request_get_path(&request);
    /* 实测：空 URL 返回空字符串（非 "/"）。原 if/else 两分支都为绿——
     * 返回空串走 printf 警告、返回 "/" 走断言，等价于从不验证。 */
    ASSERT_NE(path, nullptr) << "空 URL 也应返回路径（空串）";
    EXPECT_STREQ(path, "");
}

/* 测试获取路径简单路径 */
TEST(UvhttpRequestTest, GetPathSimple) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path");

    const char* path = uvhttp_request_get_path(&request);
    EXPECT_STREQ(path, "/test/path");
}

/* 测试获取路径带查询参数 */
TEST(UvhttpRequestTest, GetPathWithQuery) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path?key=value");

    const char* path = uvhttp_request_get_path(&request);
    EXPECT_STREQ(path, "/test/path");
}

/* 测试获取路径多个查询参数 */
TEST(UvhttpRequestTest, GetPathMultipleQuery) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path?key1=value1&key2=value2");

    const char* path = uvhttp_request_get_path(&request);
    EXPECT_STREQ(path, "/test/path");
}

/* 测试获取路径根路径 */
TEST(UvhttpRequestTest, GetPathRoot) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/");

    const char* path = uvhttp_request_get_path(&request);
    EXPECT_STREQ(path, "/");
}

/* 测试获取查询字符串 NULL 请求 */
TEST(UvhttpRequestTest, GetQueryStringNull) {
    const char* query = uvhttp_request_get_query_string(NULL);
    EXPECT_EQ(query, nullptr);
}

/* 测试获取查询字符串 NULL URL */
TEST(UvhttpRequestTest, GetQueryStringNullUrl) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.url[0] = '\0';

    const char* query = uvhttp_request_get_query_string(&request);
    EXPECT_EQ(query, nullptr);
}

/* 测试获取查询字符串无查询参数 */
TEST(UvhttpRequestTest, GetQueryStringNoQuery) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path");

    const char* query = uvhttp_request_get_query_string(&request);
    EXPECT_EQ(query, nullptr);
}

/* 测试获取查询字符串 */
TEST(UvhttpRequestTest, GetQueryString) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path?key=value");

    const char* query = uvhttp_request_get_query_string(&request);
    /* 实测：普通 key=value 查询串正常返回，不存在「验证可能失败」的情形。
     * 原实现把断言包在 if(query) 里并在 else 分支 printf 警告，等于恒绿
     * 零验证——改为直接断言。 */
    ASSERT_NE(query, nullptr) << "含 ? 的 URL 应返回查询字符串";
    EXPECT_STREQ(query, "key=value");
}

/* 测试获取查询字符串多个参数 */
TEST(UvhttpRequestTest, GetQueryStringMultiple) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path?key1=value1&key2=value2");

    const char* query = uvhttp_request_get_query_string(&request);
    /* 同上：多参数查询串实测正常返回，去掉恒绿的 if/printf 分支 */
    ASSERT_NE(query, nullptr) << "多参数查询串应返回";
    EXPECT_STREQ(query, "key1=value1&key2=value2");
}

/* 测试获取查询参数 NULL 请求 */
TEST(UvhttpRequestTest, GetQueryParamNullRequest) {
    const char* param = uvhttp_request_get_query_param(NULL, "key");
    EXPECT_EQ(param, nullptr);
}

/* 测试获取查询参数 NULL 名称 */
TEST(UvhttpRequestTest, GetQueryParamNullName) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    const char* param = uvhttp_request_get_query_param(&request, NULL);
    EXPECT_EQ(param, nullptr);
}

/* 测试获取查询参数无查询字符串 */
TEST(UvhttpRequestTest, GetQueryParamNoQueryString) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path");

    const char* param = uvhttp_request_get_query_param(&request, "key");
    EXPECT_EQ(param, nullptr);
}

/* 测试获取查询参数 */
TEST(UvhttpRequestTest, GetQueryParam) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path?key=value");

    const char* param = uvhttp_request_get_query_param(&request, "key");
    /* 实测：正常 query 串提取成功（同 #441）。去掉恒绿的 if/else。 */
    ASSERT_NE(param, nullptr) << "key=value 应能提取";
    EXPECT_STREQ(param, "value");
}

/* 测试获取查询参数多个参数 */
TEST(UvhttpRequestTest, GetQueryParamMultiple) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path?key1=value1&key2=value2");

    const char* param = uvhttp_request_get_query_param(&request, "key1");
    /* 实测：多参数 query 串逐 key 提取成功。去掉恒绿的 if/else。 */
    ASSERT_NE(param, nullptr);
    EXPECT_STREQ(param, "value1");

    param = uvhttp_request_get_query_param(&request, "key2");
    ASSERT_NE(param, nullptr);
    EXPECT_STREQ(param, "value2");
}

/* 测试获取查询参数不存在的参数 */
TEST(UvhttpRequestTest, GetQueryParamNotFound) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path?key=value");

    const char* param = uvhttp_request_get_query_param(&request, "notfound");
    EXPECT_EQ(param, nullptr);
}

/* 测试获取查询参数空值 */
TEST(UvhttpRequestTest, GetQueryParamEmptyValue) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strcpy(request.url, "/test/path?key=");

    const char* param = uvhttp_request_get_query_param(&request, "key");
    /* 实测：空值 key= 返回空串（同 #441 EmptyValueReturnsEmptyString）。
     * 去掉恒绿的 if/else。 */
    ASSERT_NE(param, nullptr);
    EXPECT_STREQ(param, "");
}

/* 测试获取客户端 IP NULL 请求 */
TEST(UvhttpRequestTest, GetClientIpNull) {
    const char* ip = uvhttp_request_get_client_ip(NULL);
    EXPECT_EQ(ip, nullptr);
}

/* 测试获取客户端 IP 无 X-Forwarded-For */
TEST(UvhttpRequestTest, GetClientIpNoForwarded) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    request.client = NULL;

    const char* ip = uvhttp_request_get_client_ip(&request);
    EXPECT_STREQ(ip, "127.0.0.1");
}

/* 测试获取客户端 IP：默认不信任 X-Forwarded-For (Fix 5) */
TEST(UvhttpRequestTest, GetClientIpForwarded) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    strcpy(request.headers[0].name, "X-Forwarded-For");
    strcpy(request.headers[0].value, "192.168.1.1");
    request.header_count = 1;

    const char* ip = uvhttp_request_get_client_ip(&request);
    EXPECT_STREQ(ip, "127.0.0.1");
}

/* 测试获取客户端 IP：多个 IP 的 X-Forwarded-For 同样被忽略 */
TEST(UvhttpRequestTest, GetClientIpForwardedMultiple) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    strcpy(request.headers[0].name, "X-Forwarded-For");
    strcpy(request.headers[0].value, "192.168.1.1, 10.0.0.1");
    request.header_count = 1;

    const char* ip = uvhttp_request_get_client_ip(&request);
    EXPECT_STREQ(ip, "127.0.0.1");
}

/* 测试获取客户端 IP：默认不信任 X-Real-IP */
TEST(UvhttpRequestTest, GetClientIpRealIp) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    strcpy(request.headers[0].name, "X-Real-IP");
    strcpy(request.headers[0].value, "192.168.1.2");
    request.header_count = 1;

    const char* ip = uvhttp_request_get_client_ip(&request);
    EXPECT_STREQ(ip, "127.0.0.1");
}

/* 测试获取客户端 IP：X-Forwarded-For 优先级仅在信任代理时生效 */
TEST(UvhttpRequestTest, GetClientIpForwardedPriority) {
    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));

    request.headers_capacity = UVHTTP_INLINE_HEADERS_CAPACITY;
    strcpy(request.headers[0].name, "X-Forwarded-For");
    strcpy(request.headers[0].value, "192.168.1.1");
    strcpy(request.headers[1].name, "X-Real-IP");
    strcpy(request.headers[1].value, "192.168.1.2");
    request.header_count = 2;

    const char* ip = uvhttp_request_get_client_ip(&request);
    EXPECT_STREQ(ip, "127.0.0.1");
}
/* init 失败也必须留下可安全 cleanup 的对象：先填脏值，失败后 cleanup
 * 不能去 free 栈上的垃圾指针（LTO 下曾 double free）。 */
TEST(UvhttpRequestTest, InitNullClientLeavesCleanableObject) {
    uvhttp_request_t request;
    memset(&request, 0xA5, sizeof(request));
    EXPECT_EQ(uvhttp_request_init(&request, (uv_stream_t*)NULL), -1);
    ASSERT_EQ(request.parser, nullptr);
    ASSERT_EQ(request.parser_settings, nullptr);
    ASSERT_EQ(request.body, nullptr);
    ASSERT_EQ(request.headers_extra, nullptr);
    uvhttp_request_cleanup(&request);
}
