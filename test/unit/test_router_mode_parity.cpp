/*
 * Differential test: uvhttp_router has two storage modes - the array table
 * below HYBRID_THRESHOLD (100 routes, no params) and the trie above it or as
 * soon as a parameter route is added. Both are supposed to be the same
 * router. Register the same static route table in both modes and compare the
 * handler and match result for the same queries.
 *
 * Parameter routes always force the trie, so they cannot be compared across
 * modes; their extraction is asserted directly in trie mode.
 *
 * 变异负控（已执行）：把 trie 分支的 path_has_empty_segment 检查改成
 * if (0) → FindHandlerAgrees 在 "/a/" 与 "/a//b" 上报告 modes disagree。
 */

#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_router.h"

#include <gtest/gtest.h>

#include <string>

namespace {

int h_root(uvhttp_request_t*, uvhttp_response_t*) {
    return 0;
}
int h_a(uvhttp_request_t*, uvhttp_response_t*) {
    return 1;
}
int h_ab(uvhttp_request_t*, uvhttp_response_t*) {
    return 2;
}
int h_item(uvhttp_request_t*, uvhttp_response_t*) {
    return 3;
}
int h_item_detail(uvhttp_request_t*, uvhttp_response_t*) {
    return 4;
}
int h_apc(uvhttp_request_t*, uvhttp_response_t*) {
    return 5;
}
int h_wild(uvhttp_request_t*, uvhttp_response_t*) {
    return 6;
}
int h_filler(uvhttp_request_t*, uvhttp_response_t*) {
    return 7;
}

struct Route {
    const char* path;
    uvhttp_request_handler_t handler;
};

/* Shared table: static only, so the array router stays in array mode. */
const Route kStaticRoutes[] = {
    {"/", h_root},
    {"/a", h_a},
    {"/a/b", h_ab},
    {"/files/*", h_wild},
};

const Route kParamRoutes[] = {
    {"/items/:id", h_item},
    {"/items/:id/detail", h_item_detail},
    {"/a/:p/c", h_apc},
};

/* Same path, different methods: both must stay routable. */
struct MethodRoute {
    const char* path;
    uvhttp_method_t method;
    uvhttp_request_handler_t handler;
};

const MethodRoute kMethodRoutes[] = {
    {"/multi", UVHTTP_GET, h_apc},
    {"/multi", UVHTTP_POST, h_item},
};

struct MethodQuery {
    const char* path;
    const char* method;
    uvhttp_request_handler_t expected;
};

const MethodQuery kMethodQueries[] = {
    {"/multi", "GET", h_apc},
    {"/multi", "POST", h_item},
};

struct Query {
    const char* path;
    uvhttp_request_handler_t expected;
};

const Query kStaticQueries[] = {
    {"/", h_root},
    {"/a", h_a},
    {"/a/b", h_ab},
    {"/a/x", nullptr},
    {"/files/x/y", h_wild},
    {"/nope", nullptr},
    /* Empty segments: the trie splits on '/', which would collapse these
     * onto the "/a" route; both modes must agree on rejecting them. */
    {"/a/", nullptr},
    {"/a//b", nullptr},
};

std::string ParamSignature(const uvhttp_route_match_t& m) {
    std::string sig;
    for (size_t i = 0; i < m.param_count; ++i) {
        sig += m.params[i].name;
        sig += "=";
        sig += m.params[i].value;
        sig += ";";
    }
    return sig;
}

}  // namespace

class RouterModeParityTest : public ::testing::Test {
   protected:
    uvhttp_router_t* array_router_ = nullptr;
    uvhttp_router_t* trie_router_ = nullptr;

    void SetUp() override {
        ASSERT_EQ(uvhttp_router_new(&array_router_), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_new(&trie_router_), UVHTTP_OK);

        for (const Route& r : kStaticRoutes) {
            ASSERT_EQ(uvhttp_router_add_route_method(array_router_, r.path,
                                                    UVHTTP_GET, r.handler),
                      UVHTTP_OK);
        }

        /* Trie mode: nested fillers cross the hybrid threshold without ever
         * putting more than 12 children on one trie node (a flat table would
         * hit the compact child limit and the atomic migration would refuse).
         * Then the same static table, then the parameter routes. */
        char filler[64];
        for (int i = 0; i < 120 && trie_router_->use_trie == 0; ++i) {
            snprintf(filler, sizeof(filler), "/filler/%d/%d/%d", i % 10,
                     (i / 10) % 10, i / 100);
            ASSERT_EQ(uvhttp_router_add_route_method(
                          trie_router_, filler, UVHTTP_GET, h_filler),
                      UVHTTP_OK);
        }
        ASSERT_EQ(trie_router_->use_trie, 1) << "threshold did not migrate";
        for (const Route& r : kStaticRoutes) {
            ASSERT_EQ(uvhttp_router_add_route_method(trie_router_, r.path,
                                                    UVHTTP_GET, r.handler),
                      UVHTTP_OK);
        }
        for (const Route& r : kParamRoutes) {
            ASSERT_EQ(uvhttp_router_add_route_method(trie_router_, r.path,
                                                    UVHTTP_GET, r.handler),
                      UVHTTP_OK);
        }

        for (const MethodRoute& r : kMethodRoutes) {
            ASSERT_EQ(uvhttp_router_add_route_method(array_router_, r.path,
                                                    r.method, r.handler),
                      UVHTTP_OK);
            ASSERT_EQ(uvhttp_router_add_route_method(trie_router_, r.path,
                                                    r.method, r.handler),
                      UVHTTP_OK);
        }
    }

    void TearDown() override {
        if (array_router_) {
            uvhttp_router_free(array_router_);
        }
        if (trie_router_) {
            uvhttp_router_free(trie_router_);
        }
    }
};

TEST_F(RouterModeParityTest, FindHandlerAgrees) {
    ASSERT_EQ(array_router_->use_trie, 0);
    for (const Query& q : kStaticQueries) {
        uvhttp_request_handler_t a =
            uvhttp_router_find_handler(array_router_, q.path, "GET");
        uvhttp_request_handler_t b =
            uvhttp_router_find_handler(trie_router_, q.path, "GET");
        EXPECT_EQ(a, b) << "modes disagree on " << q.path;
        EXPECT_EQ(a, q.expected) << "unexpected handler for " << q.path;
    }
}

TEST_F(RouterModeParityTest, MatchAgreesOnHandlerAndParams) {
    for (const Query& q : kStaticQueries) {
        uvhttp_route_match_t ma{};
        uvhttp_route_match_t mb{};
        uvhttp_error_t ra =
            uvhttp_router_match(array_router_, q.path, "GET", &ma);
        uvhttp_error_t rb =
            uvhttp_router_match(trie_router_, q.path, "GET", &mb);
        EXPECT_EQ(ra, rb) << "modes disagree on " << q.path;
        if (ra != UVHTTP_OK) {
            continue;
        }
        EXPECT_EQ(ma.handler, mb.handler) << q.path;
        EXPECT_EQ(ParamSignature(ma), ParamSignature(mb)) << q.path;
    }
}

TEST_F(RouterModeParityTest, ParamValuesAreExtractedInTrieMode) {
    uvhttp_route_match_t m{};
    ASSERT_EQ(uvhttp_router_match(trie_router_, "/items/42/detail", "GET",
                                  &m),
              UVHTTP_OK);
    EXPECT_EQ(m.handler, h_item_detail);
    ASSERT_EQ(m.param_count, 1u);
    EXPECT_STREQ(m.params[0].name, "id");
    EXPECT_STREQ(m.params[0].value, "42");
}

/* Two methods on one path: the later registration must not overwrite the
 * earlier leaf, in either storage mode. */
TEST_F(RouterModeParityTest, SamePathDifferentMethodsStayRoutable) {
    for (const MethodQuery& q : kMethodQueries) {
        uvhttp_request_handler_t a =
            uvhttp_router_find_handler(array_router_, q.path, q.method);
        uvhttp_request_handler_t b =
            uvhttp_router_find_handler(trie_router_, q.path, q.method);
        EXPECT_EQ(a, b) << q.path << " " << q.method;
        EXPECT_EQ(a, q.expected) << q.path << " " << q.method;

        uvhttp_route_match_t ma{};
        uvhttp_route_match_t mb{};
        EXPECT_EQ(uvhttp_router_match(array_router_, q.path, q.method, &ma),
                  uvhttp_router_match(trie_router_, q.path, q.method, &mb))
            << q.path << " " << q.method;
        EXPECT_EQ(ma.handler, q.expected) << q.path << " " << q.method;
    }
}
