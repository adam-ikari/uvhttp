/*
 * HTTP trailers: a chunked request's trailer fields are parsed into the
 * request header list, so uvhttp_request_get_header sees them after the body.
 *
 * This pins the existing behaviour (documented on uvhttp_request_get_header)
 * so a parser change cannot silently drop trailers.
 */

#include <gtest/gtest.h>

#include "uvhttp_allocator.h"
#include "uvhttp_error.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <uv.h>

namespace {

void Pump(uv_loop_t* loop, int ms) {
    uv_timer_t timer;
    uv_timer_init(loop, &timer);
    timer.data = loop;
    uv_timer_start(&timer, [](uv_timer_t* t) { uv_stop((uv_loop_t*)t->data); },
                   ms, 0);
    uv_run(loop, UV_RUN_DEFAULT);
    uv_close((uv_handle_t*)&timer, NULL);
    uv_run(loop, UV_RUN_NOWAIT);
}

std::string g_checksum;
std::string g_duplicate;

int TrailerHandler(uvhttp_request_t* req, uvhttp_response_t* res) {
    const char* v = uvhttp_request_get_header(req, "X-Checksum");
    g_checksum = v ? v : "(null)";
    /* Same-name trailer: get_header returns the first match (the real
     * header), which is what the documentation promises. */
    const char* d = uvhttp_request_get_header(req, "X-Duplicate");
    g_duplicate = d ? d : "(null)";
    return uvhttp_respond(res, 200, "text/plain", "ok", 2);
}

class TrailersTest : public ::testing::Test {
   protected:
    void SetUp() override {
        g_checksum.clear();
        g_duplicate.clear();
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/t", TrailerHandler),
                  UVHTTP_OK);
        uvhttp_server_take_router(server_, router);
        ASSERT_EQ(uvhttp_server_listen(server_, "127.0.0.1", 0), UVHTTP_OK);
        struct sockaddr_in addr;
        int len = sizeof(addr);
        memset(&addr, 0, sizeof(addr));
        ASSERT_EQ(uv_tcp_getsockname(&server_->tcp_handle,
                                     (struct sockaddr*)&addr, &len),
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
    void SendAndDrain(const char* request) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        ASSERT_GE(fd, 0);
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port_);
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        ASSERT_EQ(connect(fd, (struct sockaddr*)&addr, sizeof(addr)), 0);
        ASSERT_EQ(send(fd, request, strlen(request), 0),
                  (ssize_t)strlen(request));
        char buf[4096];
        for (int i = 0; i < 200; ++i) {
            Pump(loop_, 5);
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            if (poll(&pfd, 1, 10) <= 0) {
                continue;
            }
            if (recv(fd, buf, sizeof(buf), 0) > 0) {
                break;
            }
        }
        close(fd);
    }
    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

}  // namespace

TEST_F(TrailersTest, ChunkedTrailerIsVisibleAsHeader) {
    SendAndDrain(
        "POST /t HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n0\r\nX-Checksum: abc123\r\n\r\n");
    EXPECT_EQ(g_checksum, "abc123");
}

TEST_F(TrailersTest, DuplicateNameKeepsFirstHeader) {
    SendAndDrain(
        "POST /t HTTP/1.1\r\nHost: x\r\nX-Duplicate: header-value\r\n"
        "Transfer-Encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n0\r\nX-Duplicate: trailer-value\r\n\r\n");
    EXPECT_EQ(g_duplicate, "header-value");
}
