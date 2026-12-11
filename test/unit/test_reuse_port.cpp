/*
 * SO_REUSEPORT listening: several servers can share one port when every
 * socket enables it; without it the second bind fails.
 */

#include <gtest/gtest.h>

#include "uvhttp_allocator.h"
#include "uvhttp_error.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <uv.h>

namespace {

int BoundPort(uvhttp_server_t* server) {
    struct sockaddr_in addr;
    int len = sizeof(addr);
    memset(&addr, 0, sizeof(addr));
    if (uv_tcp_getsockname(&server->tcp_handle, (struct sockaddr*)&addr,
                          &len) != 0) {
        return -1;
    }
    return ntohs(addr.sin_port);
}

}  // namespace

TEST(ReusePortTest, SetterValidatesInput) {
    EXPECT_EQ(uvhttp_server_set_reuse_port(nullptr, 1),
              UVHTTP_ERROR_INVALID_PARAM);
}

TEST(ReusePortTest, TwoServersSharePortWhenEnabled) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);

    uvhttp_server_t* first = nullptr;
    uvhttp_server_t* second = nullptr;
    ASSERT_EQ(uvhttp_server_new(loop, &first), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_new(loop, &second), UVHTTP_OK);

#ifdef SO_REUSEPORT
    ASSERT_EQ(uvhttp_server_set_reuse_port(first, 1), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_set_reuse_port(second, 1), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_listen(first, "127.0.0.1", 0), UVHTTP_OK);
    int port = BoundPort(first);
    ASSERT_GT(port, 0);
    EXPECT_EQ(uvhttp_server_listen(second, "127.0.0.1", port), UVHTTP_OK);
    EXPECT_EQ(BoundPort(second), port);
#else
    GTEST_SKIP() << "SO_REUSEPORT not available on this platform";
#endif

    uvhttp_server_free(first);
    uvhttp_server_free(second);
    uv_run(loop, UV_RUN_NOWAIT);
    uv_loop_close(loop);
    uvhttp_free(loop);
}

TEST(ReusePortTest, SecondBindFailsWithoutReusePort) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);

    uvhttp_server_t* first = nullptr;
    uvhttp_server_t* second = nullptr;
    ASSERT_EQ(uvhttp_server_new(loop, &first), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_new(loop, &second), UVHTTP_OK);

    ASSERT_EQ(uvhttp_server_listen(first, "127.0.0.1", 0), UVHTTP_OK);
    int port = BoundPort(first);
    ASSERT_GT(port, 0);
    EXPECT_NE(uvhttp_server_listen(second, "127.0.0.1", port), UVHTTP_OK);

    uvhttp_server_free(first);
    uvhttp_server_free(second);
    uv_run(loop, UV_RUN_NOWAIT);
    uv_loop_close(loop);
    uvhttp_free(loop);
}
