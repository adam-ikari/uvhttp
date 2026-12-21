/* UVHTTP 路由器模块增强覆盖率测试 - 目标提升至 50%+ */

#include "uvhttp_constants.h"
#include "uvhttp_router.h"

#include "uvhttp.h"

#include <gtest/gtest.h>
#include <string.h>

/* ========== 测试创建和释放 ========== */

TEST(UvhttpRouterEnhancedCoverageTest, RouterNewNull) {
    uvhttp_error_t result = uvhttp_router_new(NULL);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpRouterEnhancedCoverageTest, RouterFreeNull) {
    /* Must not crash */
    uvhttp_router_free(NULL);
}

/* ========== 测试方法转换 ========== */

TEST(UvhttpRouterEnhancedCoverageTest, MethodFromStringCaseInsensitive) {
    /* 注意：uvhttp_method_from_string 可能不支持大小写不敏感，
     * 这里只测试标准大写形式 */
    EXPECT_EQ(uvhttp_method_from_string("GET"), UVHTTP_GET);
    EXPECT_EQ(uvhttp_method_from_string("POST"), UVHTTP_POST);
    EXPECT_EQ(uvhttp_method_from_string("PUT"), UVHTTP_PUT);
    EXPECT_EQ(uvhttp_method_from_string("DELETE"), UVHTTP_DELETE);
    EXPECT_EQ(uvhttp_method_from_string("HEAD"), UVHTTP_HEAD);
    EXPECT_EQ(uvhttp_method_from_string("OPTIONS"), UVHTTP_OPTIONS);
    EXPECT_EQ(uvhttp_method_from_string("PATCH"), UVHTTP_PATCH);
}

TEST(UvhttpRouterEnhancedCoverageTest, MethodFromStringSpecialCases) {
    /* Test NULL */
    EXPECT_EQ(uvhttp_method_from_string(NULL), UVHTTP_ANY);

    /* 测试空字符串 */
    EXPECT_EQ(uvhttp_method_from_string(""), UVHTTP_ANY);

    /* Test an invalid method */
    EXPECT_EQ(uvhttp_method_from_string("INVALID"), UVHTTP_ANY);
    EXPECT_EQ(uvhttp_method_from_string("NOTAREALMETHOD"), UVHTTP_ANY);

    /* 测试带空格的方法 */
    EXPECT_EQ(uvhttp_method_from_string(" GET "), UVHTTP_ANY);
}

TEST(UvhttpRouterEnhancedCoverageTest, MethodToStringUnknown) {
    /* 测试未知方法 */
    EXPECT_STREQ(uvhttp_method_to_string((uvhttp_method_t)999), "UNKNOWN");
    EXPECT_STREQ(uvhttp_method_to_string((uvhttp_method_t)-1), "UNKNOWN");
    EXPECT_STREQ(uvhttp_method_to_string((uvhttp_method_t)100), "UNKNOWN");
}

/* ========== 测试路由添加 ========== */

TEST(UvhttpRouterEnhancedCoverageTest, AddRouteNullRouter) {
    uvhttp_error_t result = uvhttp_router_add_route(NULL, "/api", NULL);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpRouterEnhancedCoverageTest, AddRouteNullPath) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    result = uvhttp_router_add_route(router, NULL, NULL);
    EXPECT_NE(result, UVHTTP_OK);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, AddRouteEmptyPath) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    result = uvhttp_router_add_route(router, "", NULL);
    /* 空路径可能被接受或拒绝 */

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, AddRouteLongPath) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    /* 测试超长路径 */
    char long_path[1000];
    memset(long_path, 'a', sizeof(long_path) - 1);
    long_path[sizeof(long_path) - 1] = '\0';

    result = uvhttp_router_add_route(router, long_path, NULL);
    /* 超长路径可能被拒绝 */

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, AddRouteSpecialCharacters) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    /* Test a path with special characters */
    uvhttp_router_add_route(router, "/api/v1/users", NULL);
    uvhttp_router_add_route(router, "/api/v1/posts", NULL);
    uvhttp_router_add_route(router, "/api/v2/users", NULL);
    uvhttp_router_add_route(router, "/api/v2/posts", NULL);
    uvhttp_router_add_route(router, "/health-check", NULL);
    uvhttp_router_add_route(router, "/api/test_value", NULL);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, AddRouteMethodNullRouter) {
    uvhttp_error_t result =
        uvhttp_router_add_route_method(NULL, "/api", UVHTTP_GET, NULL);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpRouterEnhancedCoverageTest, AddRouteMethodNullPath) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    result = uvhttp_router_add_route_method(router, NULL, UVHTTP_GET, NULL);
    EXPECT_NE(result, UVHTTP_OK);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, AddRouteMethodAllMethods) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    /* Test every HTTP method */
    uvhttp_router_add_route_method(router, "/api", UVHTTP_GET, NULL);
    uvhttp_router_add_route_method(router, "/api", UVHTTP_POST, NULL);
    uvhttp_router_add_route_method(router, "/api", UVHTTP_PUT, NULL);
    uvhttp_router_add_route_method(router, "/api", UVHTTP_DELETE, NULL);
    uvhttp_router_add_route_method(router, "/api", UVHTTP_HEAD, NULL);
    uvhttp_router_add_route_method(router, "/api", UVHTTP_OPTIONS, NULL);
    uvhttp_router_add_route_method(router, "/api", UVHTTP_PATCH, NULL);
    uvhttp_router_add_route_method(router, "/api", UVHTTP_ANY, NULL);

    uvhttp_router_free(router);
}

/* ========== 测试路由查找 ========== */

TEST(UvhttpRouterEnhancedCoverageTest, FindHandlerNullRouter) {
    uvhttp_request_handler_t handler =
        uvhttp_router_find_handler(NULL, "/api", "GET");
    EXPECT_EQ(handler, nullptr);
}

TEST(UvhttpRouterEnhancedCoverageTest, FindHandlerNullPath) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_request_handler_t handler =
        uvhttp_router_find_handler(router, NULL, "GET");
    EXPECT_EQ(handler, nullptr);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, FindHandlerNullMethod) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_router_add_route(router, "/api", NULL);

    uvhttp_request_handler_t handler =
        uvhttp_router_find_handler(router, "/api", NULL);
    /* 可能返回 handler 或 nullptr */

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, FindHandlerNonexistentRoute) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_request_handler_t handler =
        uvhttp_router_find_handler(router, "/nonexistent", "GET");
    EXPECT_EQ(handler, nullptr);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, FindHandlerRootPath) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_router_add_route(router, "/", NULL);

    uvhttp_request_handler_t handler =
        uvhttp_router_find_handler(router, "/", "GET");
    /* 应该找到路由 */

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, FindHandlerWithTrailingSlash) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_router_add_route(router, "/api", NULL);

    /* 测试带和不带尾部斜杠 */
    uvhttp_request_handler_t handler1 =
        uvhttp_router_find_handler(router, "/api", "GET");
    uvhttp_request_handler_t handler2 =
        uvhttp_router_find_handler(router, "/api/", "GET");

    uvhttp_router_free(router);
}

/* 同一 path+method 注册两次：路由器明确拒绝（ALREADY_EXISTS），而不是
 * 静默让后注册的覆盖或失效。 */
TEST(UvhttpRouterEnhancedCoverageTest, DuplicateRouteIsRejected) {
    uvhttp_router_t* router = NULL;
    ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_request_handler_t first = (uvhttp_request_handler_t)0x1;
    uvhttp_request_handler_t second = (uvhttp_request_handler_t)0x2;
    ASSERT_EQ(uvhttp_router_add_route_method(router, "/dup", UVHTTP_GET, first),
              UVHTTP_OK);
    EXPECT_EQ(uvhttp_router_add_route_method(router, "/dup", UVHTTP_GET, second),
              UVHTTP_ERROR_ALREADY_EXISTS)
        << "重复注册必须报错，而不是静默忽略";
    EXPECT_EQ(uvhttp_router_find_handler(router, "/dup", "GET"), first);

    /* 同一路径的另一个方法不算重复 */
    EXPECT_EQ(uvhttp_router_add_route_method(router, "/dup", UVHTTP_POST, second),
              UVHTTP_OK);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/dup", "POST"), second);

    uvhttp_router_free(router);
}

/* ========== 测试路由匹配 ========== */

TEST(UvhttpRouterEnhancedCoverageTest, MatchNullRouter) {
    uvhttp_route_match_t match;
    uvhttp_error_t result = uvhttp_router_match(NULL, "/api", "GET", &match);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpRouterEnhancedCoverageTest, MatchNullPath) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_route_match_t match;
    result = uvhttp_router_match(router, NULL, "GET", &match);
    EXPECT_NE(result, UVHTTP_OK);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, MatchNullMatch) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    result = uvhttp_router_match(router, "/api", "GET", NULL);
    EXPECT_NE(result, UVHTTP_OK);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, MatchNonexistentRoute) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    uvhttp_route_match_t match;
    result = uvhttp_router_match(router, "/nonexistent", "GET", &match);
    EXPECT_NE(result, UVHTTP_OK);

    uvhttp_router_free(router);
}

/* ========== 测试参数解析 ========== */

TEST(UvhttpRouterEnhancedCoverageTest, ParsePathParamsNullPath) {
    uvhttp_param_t params[16];
    size_t param_count = 0;
    uvhttp_error_t result =
        uvhttp_parse_path_params(NULL, params, &param_count);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpRouterEnhancedCoverageTest, ParsePathParamsNullParams) {
    size_t param_count = 0;
    uvhttp_error_t result =
        uvhttp_parse_path_params("/api/users/123", NULL, &param_count);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpRouterEnhancedCoverageTest, ParsePathParamsNullCount) {
    uvhttp_param_t params[16];
    uvhttp_error_t result =
        uvhttp_parse_path_params("/api/users/123", params, NULL);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpRouterEnhancedCoverageTest, ParsePathParamsEmptyPath) {
    uvhttp_param_t params[16];
    size_t param_count = 0;
    uvhttp_error_t result = uvhttp_parse_path_params("", params, &param_count);
    /* 空路径没有段可解析：确定返回 OK + 0 个参数。 */
    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_EQ(param_count, 0u);
}

TEST(UvhttpRouterEnhancedCoverageTest, ParsePathParamsNoParams) {
    uvhttp_param_t params[16];
    size_t param_count = 0;
    uvhttp_error_t result =
        uvhttp_parse_path_params("/api/users", params, &param_count);
    /* probe 实测：无参路径恒返回 OK + param_count 0。守卫让它在回归时
     * 静默跳过——改为显式断言（无参解析是确定行为）。 */
    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_EQ(param_count, 0u);
}

TEST(UvhttpRouterEnhancedCoverageTest, ParsePathParamsSingleParam) {
    uvhttp_param_t params[16];
    size_t param_count = 0;
    /* uvhttp_parse_path_params 解析的是模板段 ":name:value"，不解析 query
     * string："/api/users?id=123" 没有以 ':' 开头的段，恒为 0 个参数。 */
    uvhttp_error_t result =
        uvhttp_parse_path_params("/api/users?id=123", params, &param_count);
    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_EQ(param_count, 0u);
}

TEST(UvhttpRouterEnhancedCoverageTest, ParsePathParamsMultipleParams) {
    uvhttp_param_t params[16];
    size_t param_count = 0;
    /* 同 ParsePathParamsSingleParam：query string 不产生参数。 */
    uvhttp_error_t result = uvhttp_parse_path_params(
        "/api/users?id=123&name=test", params, &param_count);
    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_EQ(param_count, 0u);
}

TEST(UvhttpRouterEnhancedCoverageTest, ParsePathParamsTemplate) {
    uvhttp_param_t params[16];
    size_t param_count = 0;
    /* 这个解析器的输入是路由模板，不是请求路径：":name" 段里的冒号把名字
     * 与值分开（"/users/:id" -> name="id", value 为空；":id:42" -> value
     * "42"）。之前的用例用请求路径，等于没测到它。 */
    /* 单独的 ":id" 段（没有第二个冒号）不会被记录：实现只在段内还有
     * 冒号时才切分名字与值。钉住现状，改行为时这里会红。 */
    ASSERT_EQ(uvhttp_parse_path_params("/users/:id", params, &param_count),
              UVHTTP_OK);
    EXPECT_EQ(param_count, 0u);

    ASSERT_EQ(uvhttp_parse_path_params("/users/:id:42/posts/:post", params,
                                       &param_count),
              UVHTTP_OK);
    /* ":post" 同样没有第二个冒号，所以不被记录；只有 ":id:42" 算一个。 */
    ASSERT_EQ(param_count, 1u);
    EXPECT_STREQ(params[0].name, "id");
    EXPECT_STREQ(params[0].value, "42");

    /* 请求里的普通段不是参数。 */
    ASSERT_EQ(uvhttp_parse_path_params("/api/users/123", params, &param_count),
              UVHTTP_OK);
    EXPECT_EQ(param_count, 0u);
}

/* ========== 测试复杂场景 ========== */

TEST(UvhttpRouterEnhancedCoverageTest, MultipleRoutesSamePathDifferentMethods) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    /* 同一路径，不同方法 */
    uvhttp_router_add_route_method(router, "/api/users", UVHTTP_GET, NULL);
    uvhttp_router_add_route_method(router, "/api/users", UVHTTP_POST, NULL);
    uvhttp_router_add_route_method(router, "/api/users", UVHTTP_PUT, NULL);
    uvhttp_router_add_route_method(router, "/api/users", UVHTTP_DELETE, NULL);

    /* 查找不同方法 */
    uvhttp_request_handler_t handler_get =
        uvhttp_router_find_handler(router, "/api/users", "GET");
    uvhttp_request_handler_t handler_post =
        uvhttp_router_find_handler(router, "/api/users", "POST");

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, NestedRoutes) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    /* 嵌套路由 */
    uvhttp_router_add_route(router, "/api", NULL);
    uvhttp_router_add_route(router, "/api/v1", NULL);
    uvhttp_router_add_route(router, "/api/v1/users", NULL);
    uvhttp_router_add_route(router, "/api/v1/users/123", NULL);
    uvhttp_router_add_route(router, "/api/v1/posts", NULL);
    uvhttp_router_add_route(router, "/api/v2", NULL);
    uvhttp_router_add_route(router, "/api/v2/users", NULL);

    /* 查找嵌套路由 */
    uvhttp_request_handler_t handler =
        uvhttp_router_find_handler(router, "/api/v1/users/123", "GET");

    uvhttp_router_free(router);
}

TEST(UvhttpRouterEnhancedCoverageTest, LargeNumberOfRoutes) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);

    /* 添加大量路由 */
    for (int i = 0; i < 50; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/api/endpoint%d", i);
        uvhttp_router_add_route(router, path, NULL);
    }

    /* 查找路由 */
    uvhttp_request_handler_t handler =
        uvhttp_router_find_handler(router, "/api/endpoint25", "GET");

    uvhttp_router_free(router);
}
/* ========== HEAD 回退到 GET ========== */

static int head_get_handler(uvhttp_request_t*, uvhttp_response_t*) {
    return 0;
}
static int head_explicit_handler(uvhttp_request_t*, uvhttp_response_t*) {
    return 0;
}
static int head_post_handler(uvhttp_request_t*, uvhttp_response_t*) {
    return 0;
}

/* RFC 9110 §9.1: a server that supports GET must support HEAD. HEAD uses
 * the GET route when no HEAD route exists; an explicit HEAD route wins. */
TEST(UvhttpRouterEnhancedCoverageTest, HeadFallsBackToGetRoute) {
    uvhttp_router_t* router = NULL;
    ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route_method(router, "/get-only", UVHTTP_GET,
                                             head_get_handler),
              UVHTTP_OK);

    EXPECT_EQ(uvhttp_router_find_handler(router, "/get-only", "GET"),
              head_get_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/get-only", "HEAD"),
              head_get_handler);

    uvhttp_route_match_t match{};
    EXPECT_EQ(uvhttp_router_match(router, "/get-only", "HEAD", &match),
              UVHTTP_OK);
    EXPECT_EQ(match.handler, head_get_handler);

    /* An explicit HEAD route wins over the GET fallback. */
    ASSERT_EQ(uvhttp_router_add_route_method(router, "/explicit", UVHTTP_HEAD,
                                             head_explicit_handler),
              UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route_method(router, "/explicit", UVHTTP_GET,
                                             head_get_handler),
              UVHTTP_OK);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/explicit", "HEAD"),
              head_explicit_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/explicit", "GET"),
              head_get_handler);

    /* POST-only: HEAD is not implied. */
    ASSERT_EQ(uvhttp_router_add_route_method(router, "/post-only", UVHTTP_POST,
                                             head_post_handler),
              UVHTTP_OK);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/post-only", "HEAD"),
              nullptr);

    uvhttp_router_free(router);
}
