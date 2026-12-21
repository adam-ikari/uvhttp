/*
 * Handler error contract: a handler that returns negative without sending
 * anything must not leave the client with an empty response on a closed
 * connection. The framework answers 500.
 *
 * Driven over a real socket so the whole dispatch path is exercised, not just
 * dispatch_handler in isolation.
 */

#include <gtest/gtest.h>

#include "uvhttp_allocator.h"
#include "uvhttp_error.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_response_internal.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <uv.h>

namespace {

int g_handler_calls = 0;

/* Fails without writing anything: the case the framework must cover. */
int SilentFailureHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    (void)resp;
    ++g_handler_calls;
    return -1;
}

/* Sends its own 418, then reports an error: the sent response must stand. */
int SendThenFailHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    ++g_handler_calls;
    uvhttp_respond(resp, 418, "text/plain", "teapot", 6);
    return -1;
}

int ConnectTo(int port) {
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

void Pump(uv_loop_t* loop) {
    uv_timer_t timer;
    uv_timer_init(loop, &timer);
    timer.data = loop;
    uv_timer_start(&timer, [](uv_timer_t* t) { uv_stop((uv_loop_t*)t->data); },
                   5, 0);
    uv_run(loop, UV_RUN_DEFAULT);
    uv_close((uv_handle_t*)&timer, NULL);
    uv_run(loop, UV_RUN_NOWAIT);
}

class HandlerErrorContractTest : public ::testing::Test {
   protected:
    void SetUp() override {
        g_handler_calls = 0;
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/silent-fail",
                                          SilentFailureHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/send-then-fail",
                                          SendThenFailHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_server_take_router(server_, router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_server_listen(server_, "127.0.0.1", 0), UVHTTP_OK);
        struct sockaddr_in addr;
        int namelen = sizeof(addr);
        memset(&addr, 0, sizeof(addr));
        ASSERT_EQ(uv_tcp_getsockname(&server_->tcp_handle,
                                     (struct sockaddr*)&addr, &namelen),
                  0);
        port_ = ntohs(addr.sin_port);
    }
    void TearDown() override {
        if (server_) {
            uvhttp_server_free(server_);
            server_ = nullptr;
        }
        if (loop_) {
            uv_run(loop_, UV_RUN_NOWAIT);
            uv_loop_close(loop_);
            uvhttp_free(loop_);
            loop_ = nullptr;
        }
    }

    /* Sends one GET and reads until the connection closes or goes idle. */
    std::string Exchange(const char* path) {
        int fd = ConnectTo(port_);
        EXPECT_GE(fd, 0);
        if (fd < 0) {
            return "";
        }
        std::string req = std::string("GET ") + path +
                          " HTTP/1.1\r\nHost: localhost\r\n"
                          "Connection: close\r\n\r\n";
        EXPECT_EQ(send(fd, req.data(), req.size(), 0), (ssize_t)req.size());

        std::string raw;
        char buf[4096];
        for (int i = 0; i < 200; ++i) {
            Pump(loop_);
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            if (poll(&pfd, 1, 5) <= 0) {
                continue;
            }
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                break;
            }
            raw.append(buf, (size_t)n);
        }
        close(fd);
        return raw;
    }

    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

}  // namespace

TEST_F(HandlerErrorContractTest, SilentFailureGets500) {
    std::string raw = Exchange("/silent-fail");
    EXPECT_EQ(g_handler_calls, 1);
    EXPECT_NE(raw.find("HTTP/1.1 500"), std::string::npos) << raw;
    EXPECT_NE(raw.find("Internal server error"), std::string::npos) << raw;
}

TEST_F(HandlerErrorContractTest, SentResponseIsNotOverwrittenByError) {
    std::string raw = Exchange("/send-then-fail");
    EXPECT_EQ(g_handler_calls, 1);
    EXPECT_NE(raw.find("HTTP/1.1 418"), std::string::npos) << raw;
    EXPECT_NE(raw.find("teapot"), std::string::npos) << raw;
    /* No second response appended after the handler's own. */
    EXPECT_EQ(raw.find("HTTP/1.1", raw.find("HTTP/1.1") + 1),
              std::string::npos)
        << raw;
}
