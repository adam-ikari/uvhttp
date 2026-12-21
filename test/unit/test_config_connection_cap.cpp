/*
 * The connection cap is read from the config installed on the server's
 * context, so uvhttp_config_update_max_connections() must be able to change
 * it at runtime -- that is the documented replacement for the removed
 * builder's uvhttp_set_max_connections(b, n).
 *
 * Two properties are pinned here:
 *   1. the setter reaches a config that the server can actually see (through
 *      uvhttp_server_take_config, the supported path);
 *   2. the value it sets is the one enforced at accept time, read back through
 *      uvhttp_server_get_config() the same way uvhttp_server.c reads it.
 *
 * Why a separate file: test_config_enhanced_coverage.cpp only calls the
 * setter with a NULL context and an uninitialized one, so a setter that wrote
 * to a config nobody serves would still pass there.
 */

#include <gtest/gtest.h>

extern "C" {
#include "uvhttp_config.h"
#include "uvhttp_context.h"
#include "uvhttp_server.h"
}

#include <uv.h>

namespace {

struct LoopFixture {
    uv_loop_t loop;
    LoopFixture() { uv_loop_init(&loop); }
    ~LoopFixture() { uv_loop_close(&loop); }
};

}  // namespace

TEST(ConfigConnectionCap, UpdateReachesTheConfigTheServerServes) {
    LoopFixture lf;
    uvhttp_server_t* server = nullptr;
    ASSERT_EQ(uvhttp_server_new(&lf.loop, &server), UVHTTP_OK);
    ASSERT_NE(server, nullptr);

    uvhttp_context_t* context = nullptr;
    ASSERT_EQ(uvhttp_context_create(&lf.loop, &context), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_take_context(server, context), UVHTTP_OK);

    uvhttp_config_t* config = nullptr;
    ASSERT_EQ(uvhttp_config_new(&config), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_take_config(server, config), UVHTTP_OK);

    const int new_cap = 17;
    ASSERT_EQ(uvhttp_config_update_max_connections(context, new_cap),
              UVHTTP_OK);

    const uvhttp_config_t* served = uvhttp_server_get_config(server);
    ASSERT_NE(served, nullptr);
    EXPECT_EQ(served->max_connections, new_cap)
        << "the cap enforced at accept time must follow the setter";

    uvhttp_server_free(server);
}

TEST(ConfigConnectionCap, OutOfRangeIsRejectedAndKeepsTheOldValue) {
    LoopFixture lf;
    uvhttp_server_t* server = nullptr;
    ASSERT_EQ(uvhttp_server_new(&lf.loop, &server), UVHTTP_OK);

    uvhttp_context_t* context = nullptr;
    ASSERT_EQ(uvhttp_context_create(&lf.loop, &context), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_take_context(server, context), UVHTTP_OK);

    uvhttp_config_t* config = nullptr;
    ASSERT_EQ(uvhttp_config_new(&config), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_take_config(server, config), UVHTTP_OK);
    const int before = uvhttp_server_get_config(server)->max_connections;

    EXPECT_NE(uvhttp_config_update_max_connections(context, 0),
              UVHTTP_OK);
    EXPECT_NE(uvhttp_config_update_max_connections(context, 70000),
              UVHTTP_OK);
    EXPECT_EQ(uvhttp_server_get_config(server)->max_connections, before);

    uvhttp_server_free(server);
}
