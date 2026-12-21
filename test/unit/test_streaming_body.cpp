/*
 * Streaming request body (uvhttp_server_set_body_consumer).
 *
 * With a consumer installed the body is delivered chunk by chunk instead of
 * being buffered, so it is no longer capped by UVHTTP_MAX_BODY_SIZE. The
 * consumer owns size limits: a non-zero return aborts the request.
 */

#include <gtest/gtest.h>

#include "uvhttp_allocator.h"
#include "uvhttp_error.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <uv.h>

namespace {

std::string g_stream;
size_t g_limit = 0;

int CollectBody(uvhttp_request_t* req, const char* data, size_t length,
                void* user_data) {
    (void)req;
    (void)user_data;
    g_stream.append(data, length);
    if (g_limit != 0 && g_stream.size() > g_limit) {
        return 1; /* abort */
    }
    return 0;
}

int UploadHandler(uvhttp_request_t* req, uvhttp_response_t* res) {
    char buf[160];
    size_t len = uvhttp_request_get_body_length(req);
    int n;
    if (!g_stream.empty()) {
        /* The consumer saw data: the body was streamed, so the request body
         * buffer holds nothing meaningful (do not read it). */
        n = snprintf(buf, sizeof(buf), "got %zu streamed", len);
    } else {
        const char* body = uvhttp_request_get_body(req);
        n = snprintf(buf, sizeof(buf), "got %zu body=%.*s", len,
                     (int)(len < 64 ? len : 64), body ? body : "");
    }
    return uvhttp_respond(res, 200, "text/plain", buf, (size_t)n);
}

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

class StreamingBodyTest : public ::testing::Test {
   protected:
    void SetUp() override {
        g_stream.clear();
        g_limit = 0;
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/upload", UploadHandler),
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

    /* Send the whole payload while driving the server loop, so the server
     * drains the socket and a blocking send cannot deadlock. */
    bool SendAll(int fd, const std::string& payload) {
        size_t off = 0;
        while (off < payload.size()) {
            ssize_t n = send(fd, payload.data() + off, payload.size() - off,
                             MSG_DONTWAIT);
            if (n > 0) {
                off += (size_t)n;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                /* socket full: let the server read */
            } else {
                return false; /* EPIPE etc: the server already replied */
            }
            Pump(loop_, 1);
        }
        return true;
    }

    /* Reads a complete response: headers plus Content-Length bytes. Waiting
     * for a marker like "got " is not enough - the body can arrive split and
     * a slow (sanitizer) run would stop at a partial body. */
    std::string ReadResponse(int fd) {
        std::string out;
        char buf[4096];
        size_t want = 0;
        bool have_header = false;
        for (int i = 0; i < 400; ++i) {
            Pump(loop_, 5);
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            if (poll(&pfd, 1, 10) <= 0) {
                continue;
            }
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                break;
            }
            out.append(buf, (size_t)n);
            size_t header_end = out.find("\r\n\r\n");
            if (header_end == std::string::npos) {
                continue;
            }
            if (!have_header) {
                have_header = true;
                want = header_end + 4;
                size_t at = out.find("Content-Length: ");
                if (at != std::string::npos && at < header_end) {
                    want += (size_t)atol(out.c_str() + at + 16);
                }
            }
            if (out.size() >= want) {
                break;
            }
        }
        return out;
    }

    static std::string Headers(size_t content_length) {
        char h[256];
        snprintf(h, sizeof(h),
                 "POST /upload HTTP/1.1\r\nHost: x\r\nContent-Length: %zu\r\n\r\n",
                 content_length);
        return h;
    }

    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

}  // namespace

TEST_F(StreamingBodyTest, LargeBodyExceedsBufferLimitWhenStreamed) {
    ASSERT_EQ(uvhttp_server_set_body_consumer(server_, CollectBody, nullptr),
              UVHTTP_OK);

    /* 2 MiB > UVHTTP_MAX_BODY_SIZE (1 MiB): buffering would answer 413. */
    const size_t kSize = 2 * 1024 * 1024;
    std::string payload(kSize, '\0');
    for (size_t i = 0; i < kSize; ++i) {
        payload[i] = (char)('a' + (i % 26));
    }

    int fd = Connect();
    ASSERT_GE(fd, 0);
    ASSERT_TRUE(SendAll(fd, Headers(kSize)));
    ASSERT_TRUE(SendAll(fd, payload));

    std::string resp = ReadResponse(fd);
    EXPECT_NE(resp.find("HTTP/1.1 200"), std::string::npos) << resp;
    EXPECT_NE(resp.find("got 2097152 streamed"), std::string::npos) << resp;

    /* The consumer saw every byte, in order. */
    EXPECT_EQ(g_stream.size(), kSize);
    EXPECT_EQ(g_stream, payload);
    close(fd);
}

TEST_F(StreamingBodyTest, ConsumerCanAbort) {
    ASSERT_EQ(uvhttp_server_set_body_consumer(server_, CollectBody, nullptr),
              UVHTTP_OK);
    g_limit = 100 * 1024;

    const size_t kSize = 200 * 1024;
    std::string payload(kSize, 'x');

    int fd = Connect();
    ASSERT_GE(fd, 0);
    ASSERT_TRUE(SendAll(fd, Headers(kSize)));
    SendAll(fd, payload); /* may fail with EPIPE after the 500 is sent */

    std::string resp = ReadResponse(fd);
    EXPECT_NE(resp.find("HTTP/1.1 500"), std::string::npos) << resp;
    /* Aborted soon after the limit, not after the whole body. */
    EXPECT_GT(g_stream.size(), g_limit);
    EXPECT_LT(g_stream.size(), kSize);
    close(fd);
}

TEST_F(StreamingBodyTest, DefaultBufferingStillWorks) {
    /* No consumer: the body is buffered as before. */
    const char payload[] = "hello";
    int fd = Connect();
    ASSERT_GE(fd, 0);
    std::string req = Headers(strlen(payload)) + payload;
    ASSERT_TRUE(SendAll(fd, req));

    std::string resp = ReadResponse(fd);
    EXPECT_NE(resp.find("HTTP/1.1 200"), std::string::npos) << resp;
    EXPECT_NE(resp.find("got 5 body=hello"), std::string::npos) << resp;
    close(fd);
}

TEST_F(StreamingBodyTest, ChunkedBodyReachesConsumer) {
    /* Streamed bodies arrive as data callbacks, so a chunked upload (no
     * Content-Length) must reach the consumer decoded, without the
     * chunk-size lines. */
    ASSERT_EQ(uvhttp_server_set_body_consumer(server_, CollectBody, nullptr),
              UVHTTP_OK);

    int fd = Connect();
    ASSERT_GE(fd, 0);
    std::string req =
        "POST /upload HTTP/1.1\r\nHost: x\r\n"
        "Transfer-Encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n"
        "6\r\n world\r\n"
        "0\r\n\r\n";
    ASSERT_TRUE(SendAll(fd, req));

    std::string resp = ReadResponse(fd);
    EXPECT_NE(resp.find("HTTP/1.1 200"), std::string::npos) << resp;
    EXPECT_EQ(g_stream, "hello world");
    close(fd);
}
