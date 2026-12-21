/*
 * Expect: 100-continue (RFC 7231 §5.1.1).
 *
 * An HTTP/1.1 request carrying "Expect: 100-continue" gets the interim
 * "HTTP/1.1 100 Continue" response before the client uploads the body.
 * HTTP/1.0 requests and requests without Expect get no interim response.
 *
 * Raw sockets are used on purpose: a client library (curl) sends the body
 * after its own timeout even when no 100 arrived, so it cannot distinguish
 * "server sent 100" from "server stayed silent".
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

int EchoHandler(uvhttp_request_t* req, uvhttp_response_t* res) {
    char body[64];
    int n = snprintf(body, sizeof(body), "got %zu",
                     uvhttp_request_get_body_length(req));
    return uvhttp_respond(res, 200, "text/plain", body, (size_t)n);
}

class ExpectContinueTest : public ::testing::Test {
   protected:
    void SetUp() override {
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/echo", EchoHandler),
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

    int Connect() {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            return -1;
        }
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port_);
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            close(fd);
            return -1;
        }
        return fd;
    }

    /* Drive the server loop and the socket until `needle` shows up in out. */
    bool ReadUntil(int fd, const char* needle, std::string& out) {
        char buf[4096];
        for (int i = 0; i < 200; ++i) {
            Pump(loop_, 5);
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            if (poll(&pfd, 1, 10) <= 0) {
                continue;
            }
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                return false;
            }
            out.append(buf, (size_t)n);
            if (out.find(needle) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

}  // namespace

TEST_F(ExpectContinueTest, InterimResponsePrecedesBodyUpload) {
    int fd = Connect();
    ASSERT_GE(fd, 0);
    const char headers[] =
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n"
        "Expect: 100-continue\r\n\r\n";
    ASSERT_EQ(send(fd, headers, strlen(headers), 0), (ssize_t)strlen(headers));

    std::string interim;
    ASSERT_TRUE(ReadUntil(fd, "\r\n\r\n", interim));
    EXPECT_EQ(interim.find("HTTP/1.1 100 Continue"), 0u) << interim;

    ASSERT_EQ(send(fd, "hello", 5, 0), 5);
    std::string final_resp;
    ASSERT_TRUE(ReadUntil(fd, "got 5", final_resp));
    EXPECT_NE(final_resp.find("HTTP/1.1 200"), std::string::npos) << final_resp;
    close(fd);
}

TEST_F(ExpectContinueTest, NoExpectSendsNoInterimResponse) {
    int fd = Connect();
    ASSERT_GE(fd, 0);
    const char req[] =
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\nhello";
    ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));
    std::string out;
    ASSERT_TRUE(ReadUntil(fd, "got 5", out));
    EXPECT_EQ(out.find("100 Continue"), std::string::npos) << out;
    close(fd);
}

/* Interim 响应是裸写的，handler 的最终响应随后才发。两者共用一条连接与
 * 同一写队列：若 interim 的完成回调动了最终响应状态，或两次写顺序颠倒，
 * 客户端会看到 100 在 200 之后、或 200 丢失。顺序与内容一起钉住。 */
TEST_F(ExpectContinueTest, FinalResponseFollowsInterimInOrder) {
    int fd = Connect();
    ASSERT_GE(fd, 0);
    const char headers[] =
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n"
        "Expect: 100-continue\r\n\r\n";
    ASSERT_EQ(send(fd, headers, strlen(headers), 0), (ssize_t)strlen(headers));

    std::string interim;
    ASSERT_TRUE(ReadUntil(fd, "\r\n\r\n", interim));
    ASSERT_EQ(interim.find("HTTP/1.1 100 Continue"), 0u) << interim;

    ASSERT_EQ(send(fd, "hello", 5, 0), 5);
    std::string rest;
    ASSERT_TRUE(ReadUntil(fd, "got 5", rest));

    std::string all = interim + rest;
    size_t at100 = all.find("HTTP/1.1 100 Continue");
    size_t at200 = all.find("HTTP/1.1 200");
    ASSERT_NE(at100, std::string::npos) << all;
    ASSERT_NE(at200, std::string::npos) << all;
    EXPECT_LT(at100, at200) << "100 必须先于 200：" << all;
    EXPECT_EQ(all.find("HTTP/1.1 100 Continue", at100 + 1), std::string::npos)
        << "100 只应出现一次：" << all;
    close(fd);
}

TEST_F(ExpectContinueTest, Http10DoesNotGetInterimResponse) {
    int fd = Connect();
    ASSERT_GE(fd, 0);
    const char req[] =
        "POST /echo HTTP/1.0\r\nHost: x\r\nContent-Length: 5\r\n"
        "Expect: 100-continue\r\n\r\nhello";
    ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));
    std::string out;
    ASSERT_TRUE(ReadUntil(fd, "got 5", out));
    EXPECT_EQ(out.find("100 Continue"), std::string::npos) << out;
    close(fd);
}
