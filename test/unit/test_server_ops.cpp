/*
 * Production-operation primitives: readable stats and a stop that actually
 * quiets the loop it owns.
 *
 * Before this, the server maintained counters that no public API could read,
 * and uvhttp_server_stop closed only the listening handle. Enabling WS
 * keepalive left two timers on the loop, so a stopped server kept
 * uv_run(UV_RUN_DEFAULT) alive forever.
 */

#include <gtest/gtest.h>

#include "uvhttp_allocator.h"
#include "uvhttp_connection.h"
#include "uvhttp_context.h"
#include "uvhttp_error.h"
#include "uvhttp_features.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include "test_loop_drain.h"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <thread>
#include <uv.h>

namespace {

class ServerOpsTest : public ::testing::Test {
   protected:
    void SetUp() override {
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
    }
    void TearDown() override {
        if (server_) {
            uvhttp_server_free(server_);
            server_ = nullptr;
        }
        if (loop_) {
            ASSERT_EQ(uvhttp_test_drain_and_close(loop_), 0);
            uvhttp_free(loop_);
        }
    }
    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
};

}  // namespace

TEST_F(ServerOpsTest, GetStatsRejectsNullArguments) {
    uvhttp_server_stats_t stats;
    EXPECT_EQ(uvhttp_server_get_stats(nullptr, &stats),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_server_get_stats(server_, nullptr),
              UVHTTP_ERROR_INVALID_PARAM);
}

TEST_F(ServerOpsTest, GetStatsReadsCountersAlreadyMaintained) {
    uvhttp_context_t* context = nullptr;
    ASSERT_EQ(uvhttp_context_create(loop_, &context), UVHTTP_OK);
    context->total_requests = 17;
    context->total_connections = 5;
    context->active_connections = 2;
    ASSERT_EQ(uvhttp_server_take_context(server_, context), UVHTTP_OK);
    server_->active_connections = 3; /* authoritative for the limit */

    uvhttp_server_stats_t stats;
    ASSERT_EQ(uvhttp_server_get_stats(server_, &stats), UVHTTP_OK);
    EXPECT_EQ(stats.active_connections, 3u);
    EXPECT_EQ(stats.total_requests, 17u);
    EXPECT_EQ(stats.total_connections, 5u);
}

#if UVHTTP_FEATURE_ASYNC_STOP
TEST_F(ServerOpsTest, AsyncStopFromForeignThreadStopsOnLoopThread) {
    ASSERT_EQ(uvhttp_server_listen(server_, "127.0.0.1", 0), UVHTTP_OK);
    ASSERT_EQ(server_->is_listening, 1);

    std::atomic<bool> posted{false};
    std::thread stopper([this, &posted]() {
        posted.store(true);
        EXPECT_EQ(uvhttp_server_async_stop(server_), UVHTTP_OK);
    });

    /* Pump until the post is visible and the async callback has run; never
     * rely on a fixed sleep that can be delayed under ASan/load. */
    for (int i = 0; i < 100 && !posted.load(); ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
        std::this_thread::yield();
    }
    for (int i = 0; i < 20; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
    }

    stopper.join();

    EXPECT_EQ(server_->is_listening, 0);
}

TEST_F(ServerOpsTest, AsyncStopRejectsNullServer) {
    EXPECT_EQ(uvhttp_server_async_stop(nullptr), UVHTTP_ERROR_INVALID_PARAM);
}
#endif

#if UVHTTP_FEATURE_WEBSOCKET
TEST_F(ServerOpsTest, StopQuietsWebsocketKeepaliveTimers) {
    ASSERT_EQ(uvhttp_server_ws_enable_connection_management(server_, 10, 5),
              UVHTTP_OK);
    EXPECT_EQ(uv_loop_alive(loop_), 1);

    ASSERT_EQ(uvhttp_server_stop(server_), UVHTTP_OK);
    for (int i = 0; i < 10; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
    }
    EXPECT_EQ(uv_loop_alive(loop_), 0);

    /* idempotent, including after the timers are gone */
    EXPECT_EQ(uvhttp_server_stop(server_), UVHTTP_OK);
}
#endif

namespace {

int ConnectPort(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

}  // namespace

TEST_F(ServerOpsTest, StopClosesAcceptedConnections) {
    ASSERT_EQ(uvhttp_server_listen(server_, "127.0.0.1", 0), UVHTTP_OK);
    struct sockaddr_in addr;
    int namelen = sizeof(addr);
    memset(&addr, 0, sizeof(addr));
    ASSERT_EQ(uv_tcp_getsockname(&server_->tcp_handle,
                                 (struct sockaddr*)&addr, &namelen),
              0);
    int port = ntohs(addr.sin_port);

    int a = ConnectPort(port);
    int b = ConnectPort(port);
    ASSERT_GE(a, 0);
    ASSERT_GE(b, 0);
    /* Let accept() complete and register both connections. */
    for (int i = 0; i < 10; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
    }
    ASSERT_NE(server_->connections, nullptr);

    ASSERT_EQ(uvhttp_server_stop(server_), UVHTTP_OK);
    for (int i = 0; i < 30; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
    }

    for (int fd : {a, b}) {
        char buf[16];
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        bool eof = false;
        for (int i = 0; i < 20 && !eof; ++i) {
            uv_run(loop_, UV_RUN_NOWAIT);
            if (poll(&pfd, 1, 5) > 0 && recv(fd, buf, sizeof(buf), 0) == 0) {
                eof = true;
            }
        }
        EXPECT_TRUE(eof) << "accepted connection survived server_stop";
        close(fd);
    }
}

TEST_F(ServerOpsTest, FreeWithoutStopClosesAcceptedConnections) {
    /* Regression: server_free used to release the server while keep-alive
     * connections still held conn->server, so their callbacks (or the next
     * request on the socket) dereferenced freed memory. */
    ASSERT_EQ(uvhttp_server_listen(server_, "127.0.0.1", 0), UVHTTP_OK);
    struct sockaddr_in addr;
    int namelen = sizeof(addr);
    memset(&addr, 0, sizeof(addr));
    ASSERT_EQ(uv_tcp_getsockname(&server_->tcp_handle,
                                 (struct sockaddr*)&addr, &namelen),
              0);
    int port = ntohs(addr.sin_port);
    int fd = ConnectPort(port);
    ASSERT_GE(fd, 0);
    for (int i = 0; i < 10; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
    }
    ASSERT_NE(server_->connections, nullptr);
    ASSERT_EQ(server_->active_connections, 1u);

    /* Free without stop: the server itself must close tracked connections. */
    uvhttp_server_free(server_);
    server_ = nullptr;
    for (int i = 0; i < 20; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
    }

    char buf[16];
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    bool eof = false;
    for (int i = 0; i < 20 && !eof; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
        if (poll(&pfd, 1, 5) > 0 && recv(fd, buf, sizeof(buf), 0) == 0) {
            eof = true;
        }
    }
    EXPECT_TRUE(eof) << "connection survived server_free without stop";
    close(fd);
}

TEST_F(ServerOpsTest, DirectConnectionNewDoesNotUndercountActive) {
    /* uvhttp_connection_new is a public API; connections created through it
     * never incremented active_connections, so their close callback must not
     * decrement it either. */
    uvhttp_connection_t* conn = nullptr;
    ASSERT_EQ(uvhttp_connection_new(server_, &conn), UVHTTP_OK);
    ASSERT_EQ(server_->active_connections, 0u);

    uvhttp_connection_close(conn);
    /* All three handles must fire on_handle_close before the counter is
     * touched; pump until the connection is actually freed. */
    for (int i = 0; i < 50; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
    }
    EXPECT_EQ(server_->active_connections, 0u);
}

/* Ownership transfer is total and cannot be double-applied: handing over a
 * second router/context used to be accepted, silently leaking the first one
 * (the server releases only what it holds). Re-passing the same object is
 * idempotent; a different one is refused. */
TEST_F(ServerOpsTest, TakeRouterRejectsASecondDifferentRouter) {
    uvhttp_router_t* first = nullptr;
    ASSERT_EQ(uvhttp_router_new(&first), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_take_router(server_, first), UVHTTP_OK);
    EXPECT_EQ(uvhttp_server_take_router(server_, first), UVHTTP_OK)
        << "re-passing the same router is idempotent";

    uvhttp_router_t* second = nullptr;
    ASSERT_EQ(uvhttp_router_new(&second), UVHTTP_OK);
    EXPECT_EQ(uvhttp_server_take_router(server_, second),
              UVHTTP_ERROR_INVALID_PARAM)
        << "a second router would leak the first";
    /* The server does not own `second`: the caller must free it. */
    uvhttp_router_free(second);
}

TEST_F(ServerOpsTest, TakeContextRejectsASecondDifferentContext) {
    uvhttp_context_t* first = nullptr;
    ASSERT_EQ(uvhttp_context_create(loop_, &first), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_take_context(server_, first), UVHTTP_OK);
    EXPECT_EQ(uvhttp_server_take_context(server_, first), UVHTTP_OK);

    uvhttp_context_t* second = nullptr;
    ASSERT_EQ(uvhttp_context_create(loop_, &second), UVHTTP_OK);
    EXPECT_EQ(uvhttp_server_take_context(server_, second),
              UVHTTP_ERROR_INVALID_PARAM);
    uvhttp_context_destroy(second);
}

/* The connection limit is a live count: after over-limit clients got their
 * 503 and closed, the slots must come back. A decrement that only ran on one
 * of the handle-close paths would leave active_connections inflated and every
 * later client refused. */
TEST_F(ServerOpsTest, ActiveConnectionsReturnsToZeroAfterStop) {
    uvhttp_config_t* config = nullptr;
    ASSERT_EQ(uvhttp_config_new(&config), UVHTTP_OK);
    config->max_connections = 2;
    ASSERT_EQ(uvhttp_server_take_config(server_, config), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_listen(server_, "127.0.0.1", 0), UVHTTP_OK);

    struct sockaddr_in addr;
    int namelen = sizeof(addr);
    memset(&addr, 0, sizeof(addr));
    ASSERT_EQ(uv_tcp_getsockname(&server_->tcp_handle,
                                 (struct sockaddr*)&addr, &namelen),
              0);
    int port = ntohs(addr.sin_port);

    /* Three clients against a limit of two: the third must be refused. */
    int fds[3];
    for (int i = 0; i < 3; ++i) {
        fds[i] = ConnectPort(port);
        ASSERT_GE(fds[i], 0);
        for (int k = 0; k < 10; ++k) {
            uv_run(loop_, UV_RUN_NOWAIT);
        }
    }
    EXPECT_EQ(server_->active_connections, 2u)
        << "the over-limit client must not be counted";
    for (int fd : fds) {
        close(fd);
    }

    ASSERT_EQ(uvhttp_server_stop(server_), UVHTTP_OK);
    for (int i = 0; i < 50; ++i) {
        uv_run(loop_, UV_RUN_NOWAIT);
    }
    EXPECT_EQ(server_->active_connections, 0u)
        << "closed connections must release their slots";
}

/* uv_loop_close() must be retried, not ignored: while threadpool work is
 * pending it returns UV_EBUSY, and freeing the loop then races the worker
 * that posts the completion. The work callback sleeps so the first close
 * attempt always sees an active request; the helper must drain it and run
 * the completion before reporting the loop closed. */
TEST(LoopDrainTest, ClosesOnlyAfterPendingThreadpoolWorkCompletes) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);
    std::atomic<int> completion_calls{0};
    uv_work_t req;
    req.data = &completion_calls;
    ASSERT_EQ(uv_queue_work(
                  loop, &req, [](uv_work_t*) { usleep(5000); },
                  [](uv_work_t* r, int) {
                      ((std::atomic<int>*)r->data)->fetch_add(1);
                  }),
              0);

    /* A busy loop must not be freed (the worker would touch freed memory):
     * fail here and leak it instead. */
    ASSERT_EQ(uvhttp_test_drain_and_close(loop), 0);
    EXPECT_EQ(completion_calls.load(), 1);
    uvhttp_free(loop);
}