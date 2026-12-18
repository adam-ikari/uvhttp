/* Full coverage tests for the UVHTTP router module */

#include <gtest/gtest.h>
#include <string.h>
#include "uvhttp.h"
#include "uvhttp_router.h"
#include "uvhttp_constants.h"

TEST(UvhttpRouterFullCoverageTest, RouterNew) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        ASSERT_NE(router, nullptr);
        uvhttp_router_free(router);
    }
}

TEST(UvhttpRouterFullCoverageTest, RouterFree) {
    uvhttp_router_free(NULL);
    
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        uvhttp_router_free(router);
    }
}

TEST(UvhttpRouterFullCoverageTest, MethodFromString) {
    EXPECT_EQ(uvhttp_method_from_string("GET"), UVHTTP_GET);
    EXPECT_EQ(uvhttp_method_from_string("POST"), UVHTTP_POST);
    EXPECT_EQ(uvhttp_method_from_string("PUT"), UVHTTP_PUT);
    EXPECT_EQ(uvhttp_method_from_string("DELETE"), UVHTTP_DELETE);
    EXPECT_EQ(uvhttp_method_from_string("HEAD"), UVHTTP_HEAD);
    EXPECT_EQ(uvhttp_method_from_string("OPTIONS"), UVHTTP_OPTIONS);
    EXPECT_EQ(uvhttp_method_from_string("PATCH"), UVHTTP_PATCH);
    
    EXPECT_EQ(uvhttp_method_from_string(NULL), UVHTTP_ANY);
    EXPECT_EQ(uvhttp_method_from_string(""), UVHTTP_ANY);
    EXPECT_EQ(uvhttp_method_from_string("INVALID"), UVHTTP_ANY);
}

TEST(UvhttpRouterFullCoverageTest, MethodToString) {
    EXPECT_STREQ(uvhttp_method_to_string(UVHTTP_GET), "GET");
    EXPECT_STREQ(uvhttp_method_to_string(UVHTTP_POST), "POST");
    EXPECT_STREQ(uvhttp_method_to_string(UVHTTP_PUT), "PUT");
    EXPECT_STREQ(uvhttp_method_to_string(UVHTTP_DELETE), "DELETE");
    EXPECT_STREQ(uvhttp_method_to_string(UVHTTP_HEAD), "HEAD");
    EXPECT_STREQ(uvhttp_method_to_string(UVHTTP_OPTIONS), "OPTIONS");
    EXPECT_STREQ(uvhttp_method_to_string(UVHTTP_PATCH), "PATCH");
    EXPECT_STREQ(uvhttp_method_to_string(UVHTTP_ANY), "ANY");
    
    EXPECT_STREQ(uvhttp_method_to_string((uvhttp_method_t)999), "UNKNOWN");
}

TEST(UvhttpRouterFullCoverageTest, RouterAddRoute) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        uvhttp_error_t result = uvhttp_router_add_route(router, "/api", NULL);
        
        uvhttp_router_add_route(router, "/api/users", NULL);
        uvhttp_router_add_route(router, "/api/posts", NULL);
        uvhttp_router_add_route(router, "/health", NULL);
        
        uvhttp_router_free(router);
    }
}

TEST(UvhttpRouterFullCoverageTest, RouterAddRouteMethod) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        uvhttp_error_t result = uvhttp_router_add_route_method(router, "/api", UVHTTP_GET, NULL);
        
        uvhttp_router_add_route_method(router, "/api/users", UVHTTP_GET, NULL);
        uvhttp_router_add_route_method(router, "/api/users", UVHTTP_POST, NULL);
        uvhttp_router_add_route_method(router, "/api/posts", UVHTTP_GET, NULL);
        
        uvhttp_router_free(router);
    }
}

TEST(UvhttpRouterFullCoverageTest, RouterFindHandler) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        uvhttp_router_add_route(router, "/api", NULL);
        uvhttp_router_add_route(router, "/api/users", NULL);
        
        uvhttp_request_handler_t handler = uvhttp_router_find_handler(router, "/api", "GET");
        handler = uvhttp_router_find_handler(router, "/api/users", "GET");
        handler = uvhttp_router_find_handler(router, "/nonexistent", "GET");
        
        uvhttp_router_free(router);
    }
}

TEST(UvhttpRouterFullCoverageTest, RouterMatch) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        uvhttp_router_add_route(router, "/api", NULL);
        
        uvhttp_route_match_t match;
        uvhttp_error_t result = uvhttp_router_match(router, "/api", "GET", &match);
        result = uvhttp_router_match(router, "/nonexistent", "GET", &match);
        
        uvhttp_router_free(router);
    }
}

TEST(UvhttpRouterFullCoverageTest, RouterNullParams) {
    EXPECT_EQ(uvhttp_router_find_handler(NULL, "/api", "GET"), nullptr);
    EXPECT_EQ(uvhttp_router_find_handler(NULL, NULL, "GET"), nullptr);
    EXPECT_EQ(uvhttp_router_find_handler(NULL, "/api", NULL), nullptr);

    EXPECT_EQ(uvhttp_router_add_route(NULL, "/api", NULL),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_router_add_route(NULL, NULL, NULL),
              UVHTTP_ERROR_INVALID_PARAM);

    EXPECT_EQ(uvhttp_router_add_route_method(NULL, "/api", UVHTTP_GET, NULL),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_router_add_route_method(NULL, NULL, UVHTTP_GET, NULL),
              UVHTTP_ERROR_INVALID_PARAM);

    uvhttp_route_match_t match;
    EXPECT_EQ(uvhttp_router_match(NULL, "/api", "GET", &match),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_router_match(NULL, NULL, "GET", &match),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_router_match(NULL, "/api", NULL, &match),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_router_match(NULL, "/api", "GET", NULL),
              UVHTTP_ERROR_INVALID_PARAM);
}

TEST(UvhttpRouterFullCoverageTest, RouterMultipleCycles) {
    for (int i = 0; i < 5; i++) {
        uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
        if (router != NULL) {
            uvhttp_router_add_route(router, "/api", NULL);
            uvhttp_router_free(router);
        }
    }
}

TEST(UvhttpRouterFullCoverageTest, RouterCount) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        uvhttp_router_add_route(router, "/api", NULL);
        uvhttp_router_add_route(router, "/api/users", NULL);
        uvhttp_router_add_route(router, "/api/posts", NULL);
        uvhttp_router_add_route(router, "/health", NULL);
        
        uvhttp_router_free(router);
    }
}

TEST(UvhttpRouterFullCoverageTest, RouterDifferentMethods) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        uvhttp_router_add_route_method(router, "/api", UVHTTP_GET, NULL);
        uvhttp_router_add_route_method(router, "/api", UVHTTP_POST, NULL);
        uvhttp_router_add_route_method(router, "/api", UVHTTP_PUT, NULL);
        uvhttp_router_add_route_method(router, "/api", UVHTTP_DELETE, NULL);
        uvhttp_router_add_route_method(router, "/api", UVHTTP_HEAD, NULL);
        uvhttp_router_add_route_method(router, "/api", UVHTTP_OPTIONS, NULL);
        uvhttp_router_add_route_method(router, "/api", UVHTTP_PATCH, NULL);
        
        uvhttp_router_free(router);
    }
}

TEST(UvhttpRouterFullCoverageTest, RouterComplexPaths) {
    uvhttp_router_t* router = NULL;
    uvhttp_error_t result = uvhttp_router_new(&router);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(router, nullptr);
    if (router != NULL) {
        uvhttp_router_add_route(router, "/api/v1/users", NULL);
        uvhttp_router_add_route(router, "/api/v1/posts", NULL);
        uvhttp_router_add_route(router, "/api/v2/users", NULL);
        uvhttp_router_add_route(router, "/api/v2/posts", NULL);
        uvhttp_router_add_route(router, "/admin/dashboard", NULL);
        uvhttp_router_add_route(router, "/admin/settings", NULL);
        
        uvhttp_router_free(router);
    }
}
/* ========== Wildcard (trailing '*') routes ========== */

static int wildcard_any_handler(uvhttp_request_t*, uvhttp_response_t*) {
    return 0;
}
static int wildcard_get_handler(uvhttp_request_t*, uvhttp_response_t*) {
    return 0;
}
static int wildcard_exact_handler(uvhttp_request_t*, uvhttp_response_t*) {
    return 0;
}
static int wildcard_param_handler(uvhttp_request_t*, uvhttp_response_t*) {
    return 0;
}

TEST(UvhttpRouterFullCoverageTest, WildcardMatchesEveryAbsolutePath) {
    uvhttp_router_t* router = NULL;
    ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route(router, "/*", wildcard_any_handler),
              UVHTTP_OK);

    EXPECT_EQ(uvhttp_router_find_handler(router, "/", "GET"),
              wildcard_any_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/foo", "POST"),
              wildcard_any_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/foo/bar.txt", "DELETE"),
              wildcard_any_handler);

    uvhttp_route_match_t match;
    ASSERT_EQ(uvhttp_router_match(router, "/anything", "GET", &match),
              UVHTTP_OK);
    EXPECT_EQ(match.handler, wildcard_any_handler);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterFullCoverageTest, WildcardPrefixIsLiteralAndLongestWins) {
    uvhttp_router_t* router = NULL;
    ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route(router, "/*", wildcard_any_handler),
              UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route(router, "/api/*", wildcard_get_handler),
              UVHTTP_OK);

    /* "/api/" is the prefix: "/api/users" and "/api/" match, "/apix" does
     * not (the wildcard is not a glob). */
    EXPECT_EQ(uvhttp_router_find_handler(router, "/api/users", "GET"),
              wildcard_get_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/api/", "GET"),
              wildcard_get_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/apix", "GET"),
              wildcard_any_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/", "GET"),
              wildcard_any_handler);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterFullCoverageTest, ExactRouteBeatsWildcard) {
    uvhttp_router_t* router = NULL;
    ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route(router, "/*", wildcard_any_handler),
              UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route(router, "/foo", wildcard_exact_handler),
              UVHTTP_OK);

    EXPECT_EQ(uvhttp_router_find_handler(router, "/foo", "GET"),
              wildcard_exact_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/bar", "GET"),
              wildcard_any_handler);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterFullCoverageTest, MethodSpecificWildcardBeatsAny) {
    uvhttp_router_t* router = NULL;
    ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route(router, "/*", wildcard_any_handler),
              UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route_method(router, "/*", UVHTTP_GET,
                                             wildcard_get_handler),
              UVHTTP_OK);

    EXPECT_EQ(uvhttp_router_find_handler(router, "/x", "GET"),
              wildcard_get_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/x", "POST"),
              wildcard_any_handler);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterFullCoverageTest, WildcardSurvivesTrieMigration) {
    uvhttp_router_t* router = NULL;
    ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route(router, "/*", wildcard_any_handler),
              UVHTTP_OK);
    /* A parameterized route forces the array -> trie migration; the wildcard
     * list is separate and must still match afterwards. */
    ASSERT_EQ(uvhttp_router_add_route(router, "/users/:id",
                                      wildcard_param_handler),
              UVHTTP_OK);
    EXPECT_EQ(router->use_trie, 1);

    EXPECT_EQ(uvhttp_router_find_handler(router, "/other", "GET"),
              wildcard_any_handler);
    EXPECT_EQ(uvhttp_router_find_handler(router, "/users/42", "GET"),
              wildcard_param_handler);

    uvhttp_route_match_t match;
    ASSERT_EQ(uvhttp_router_match(router, "/other", "GET", &match),
              UVHTTP_OK);
    EXPECT_EQ(match.handler, wildcard_any_handler);

    uvhttp_router_free(router);
}

TEST(UvhttpRouterFullCoverageTest, WildcardRejectsUnsupportedForms) {
    uvhttp_router_t* router = NULL;
    ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);

    /* '*' must be the last character and cannot combine with ':' segments:
     * the prefix matcher has no parameter extraction. */
    EXPECT_EQ(uvhttp_router_add_route(router, "/a*/b", wildcard_any_handler),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_router_add_route(router, "/users/:id/*",
                                      wildcard_any_handler),
              UVHTTP_ERROR_INVALID_PARAM);

    ASSERT_EQ(uvhttp_router_add_route(router, "/*", wildcard_any_handler),
              UVHTTP_OK);
    EXPECT_EQ(uvhttp_router_add_route(router, "/*", wildcard_any_handler),
              UVHTTP_ERROR_ALREADY_EXISTS);

    uvhttp_router_free(router);
}
