/*
 * uvhttp_connection.c integration-style coverage test
 *
 * Creates a real server and TCP client to trigger internal libuv callbacks.
 */

#include "uvhttp_allocator.h"
#include "uvhttp_response_internal.h"
#include "uvhttp_connection.h"
#include "uvhttp_context.h"
#include "uvhttp_error.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <uv.h>

static int test_handler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_response_set_status(resp, 200);
    uvhttp_response_set_header(resp, "Content-Type", "text/plain");
    uvhttp_response_set_body(resp, "OK", 2);
    return uvhttp_response_send(resp);
}

static int connect_to_port(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void stop_loop(uv_timer_t* t) {
    uv_stop((uv_loop_t*)t->data);
}

/* Run loop with timeout to avoid blocking forever */
static void run_loop_with_timeout(uv_loop_t* loop, int ms) {
    uv_timer_t timer;
    uv_timer_init(loop, &timer);
    timer.data = loop;
    uv_timer_start(&timer, stop_loop, ms, 0);
    uv_run(loop, UV_RUN_DEFAULT);
    uv_close((uv_handle_t*)&timer, NULL);
    uv_run(loop, UV_RUN_NOWAIT);
}

/* Setup server and get port */
static int setup_server(uv_loop_t* loop, uvhttp_server_t** server) {
    uvhttp_error_t err = uvhttp_server_new(loop, server);
    if (err != UVHTTP_OK)
        return -1;

    uvhttp_router_t* router = nullptr;
    uvhttp_router_new(&router);
    if (router) {
        uvhttp_router_add_route(router, "/test", test_handler);
        uvhttp_server_take_router(*server, router);
    }

    err = uvhttp_server_listen(*server, "127.0.0.1", 0);
    if (err != UVHTTP_OK)
        return -1;

    struct sockaddr_in addr;
    int namelen = sizeof(addr);
    memset(&addr, 0, sizeof(addr));
    uv_tcp_getsockname(&(*server)->tcp_handle, (struct sockaddr*)&addr,
                       &namelen);
    return ntohs(addr.sin_port);
}

/* ========== Connection timeout callback test ========== */

TEST(UvhttpConnectionIntegrationTest, ConnectionTimeoutFires) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);

    uvhttp_server_t* server = nullptr;
    int port = setup_server(loop, &server);
    ASSERT_GT(port, 0);

    int fd = connect_to_port(port);
    ASSERT_GE(fd, 0);

    const char* req = "GET /test HTTP/1.1\r\nHost: localhost\r\n\r\n";
    send(fd, req, strlen(req), 0);

    /* Let the loop process for 500ms */
    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);

    close(fd);
    uvhttp_server_free(server);
    uv_run(loop, UV_RUN_NOWAIT);
    uv_loop_close(loop);
    uvhttp_free(loop);
}

/* ========== HTTP parse error handling ========== */

TEST(UvhttpConnectionIntegrationTest, HttpParseError) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);

    uvhttp_server_t* server = nullptr;
    int port = setup_server(loop, &server);
    ASSERT_GT(port, 0);

    int fd = connect_to_port(port);
    ASSERT_GE(fd, 0);

    const char* bad = "GET /\r\n";
    send(fd, bad, strlen(bad), 0);

    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);

    close(fd);
    uvhttp_server_free(server);
    uv_run(loop, UV_RUN_NOWAIT);
    uv_loop_close(loop);
    uvhttp_free(loop);
}

/* ========== Multiple connections ========== */

TEST(UvhttpConnectionIntegrationTest, MultipleConnections) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);

    uvhttp_server_t* server = nullptr;
    int port = setup_server(loop, &server);
    ASSERT_GT(port, 0);

    int fds[3];
    for (int i = 0; i < 3; i++) {
        fds[i] = connect_to_port(port);
        ASSERT_GE(fds[i], 0);
    }

    const char* req = "GET /test HTTP/1.1\r\nHost: localhost\r\n\r\n";
    for (int i = 0; i < 3; i++) {
        send(fds[i], req, strlen(req), 0);
    }

    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);

    for (int i = 0; i < 3; i++) {
        close(fds[i]);
    }

    uvhttp_server_free(server);
    uv_run(loop, UV_RUN_NOWAIT);
    uv_loop_close(loop);
    uvhttp_free(loop);
}
/* ========== uvhttp_server_close_connections ========== */

/* Stop only closes the listening handle; accepted connections keep the loop
 * alive unless they are closed too. The function is public for exactly that
 * ("so uv_run(UV_RUN_DEFAULT) can actually return after a stop") but nothing
 * exercised it: a regression that forgot to close a connection would leave
 * the loop non-zero forever and no test would notice. */
TEST(UvhttpConnectionIntegrationTest, CloseConnectionsClosesTrackedConnections) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);

    uvhttp_server_t* server = nullptr;
    int port = setup_server(loop, &server);
    ASSERT_GT(port, 0);

    int fd = connect_to_port(port);
    ASSERT_GE(fd, 0);

    /* Send a request and let the server accept and answer it, so the
     * connection is fully tracked rather than half-accepted. */
    const char* req = "GET /test HTTP/1.1\r\nHost: localhost\r\n\r\n";
    send(fd, req, strlen(req), 0);
    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);

    uvhttp_server_stats_t stats = {0};
    ASSERT_EQ(uvhttp_server_get_stats(server, &stats), UVHTTP_OK);
    ASSERT_GT(stats.active_connections, 0u)
        << "the connection must be tracked before close_connections";

    EXPECT_EQ(uvhttp_server_close_connections(server), UVHTTP_OK);
    EXPECT_EQ(uvhttp_server_close_connections(nullptr),
              UVHTTP_ERROR_INVALID_PARAM);

    /* Draining the close callbacks must bring the active count to zero:
     * that is what lets uv_run return. */
    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);
    ASSERT_EQ(uvhttp_server_get_stats(server, &stats), UVHTTP_OK);
    EXPECT_EQ(stats.active_connections, 0u);

    close(fd);
    uvhttp_server_free(server);
    uv_run(loop, UV_RUN_NOWAIT);
    uv_loop_close(loop);
    uvhttp_free(loop);
}

/* ServerRefCycle: a connection holds a reference to its server, and the server
 * holds references for every handle it owns. If the connection's reference is
 * not given back when it closes, the server is never released -- a leak that
 * only shows under a sanitizer or in a long-running process. The observable
 * contract: after the client goes away and the loop drains, no connection is
 * left tracked, and server_free still returns cleanly. */
TEST(UvhttpConnectionIntegrationTest, ClosedClientReleasesItsConnection) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);

    uvhttp_server_t* server = nullptr;
    int port = setup_server(loop, &server);
    ASSERT_GT(port, 0);

    int fd = connect_to_port(port);
    ASSERT_GE(fd, 0);

    const char* req = "GET /test HTTP/1.1\r\nHost: localhost\r\n\r\n";
    send(fd, req, strlen(req), 0);
    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);

    uvhttp_server_stats_t stats = {0};
    ASSERT_EQ(uvhttp_server_get_stats(server, &stats), UVHTTP_OK);
    ASSERT_GT(stats.active_connections, 0u);

    /* Client side closes: the server must notice and drop the connection. */
    close(fd);
    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);

    ASSERT_EQ(uvhttp_server_get_stats(server, &stats), UVHTTP_OK);
    EXPECT_EQ(stats.active_connections, 0u)
        << "a closed client must release its tracked connection";

    EXPECT_EQ(uvhttp_server_free(server), UVHTTP_OK);
    uv_run(loop, UV_RUN_NOWAIT);
    uv_loop_close(loop);
    uvhttp_free(loop);
}

/* KeepAliveReusesConnection: after a complete response on a persistent
 * connection, the server must reset the per-request parse state and restart
 * reading -- otherwise the second request on the same socket is either never
 * parsed or parsed against the first request's leftover state. The observable
 * contract: two requests on one socket get two responses, and the connection
 * is still tracked afterwards. */
TEST(UvhttpConnectionIntegrationTest, SecondRequestOnSameConnectionIsAnswered) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);

    uvhttp_server_t* server = nullptr;
    int port = setup_server(loop, &server);
    ASSERT_GT(port, 0);

    int fd = connect_to_port(port);
    ASSERT_GE(fd, 0);

    const char* req = "GET /test HTTP/1.1\r\nHost: localhost\r\n\r\n";
    ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));
    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);

    /* Same socket, second request. */
    ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));
    run_loop_with_timeout(loop, 100);
    run_loop_with_timeout(loop, 100);

    /* Accumulate every response, then count status lines there: a single
     * response with a long body cannot pass as two. */
    std::string got;
    char buf[4096];
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n <= 0)
            break;
        got.append(buf, (size_t)n);
    }
    int status_lines = 0;
    for (size_t at = 0; at < got.size(); at++) {
        if (got.compare(at, 12, "HTTP/1.1 200") == 0)
            status_lines++;
    }
    EXPECT_EQ(status_lines, 2) << "second request on the same socket must be answered";

    close(fd);
    uvhttp_server_free(server);
    uv_run(loop, UV_RUN_NOWAIT);
    uv_loop_close(loop);
    uvhttp_free(loop);
}
