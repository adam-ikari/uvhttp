/*
 * sendfile failure handoff.
 *
 * When sendfile cannot make progress (socket send buffer full and the client
 * never reads), the retry budget is exhausted. The response body is then
 * shorter than the Content-Length already on the wire, so the connection must
 * be closed, not handed back to the HTTP read state machine. The old code
 * restarted reads for every terminal path, including failures, and the client
 * was left waiting for the rest of a body that would never come.
 *
 * This drives a real socket: request a large file, never read, wait for the
 * failure, then assert the server closed the connection and still serves a
 * later request.
 */

#include "uvhttp_features.h"

#if UVHTTP_FEATURE_STATIC_FILES

#    include "uvhttp_error.h"
#    include "uvhttp_request.h"
#    include "uvhttp_response.h"
#    include "uvhttp_router.h"
#    include "uvhttp_server.h"
#    include "uvhttp_static.h"

#    include "test_loop_drain.h"

#    include <arpa/inet.h>
#    include <errno.h>
#    include <gtest/gtest.h>
#    include <netinet/in.h>
#    include <poll.h>
#    include <stdio.h>
#    include <stdlib.h>
#    include <string.h>
#    include <string>
#    include <sys/socket.h>
#    include <unistd.h>
#    include <uv.h>

namespace {

/* Big enough to overrun any auto-tuned socket buffer pair. */
const size_t kBigFileSize = 16 * 1024 * 1024;
const size_t kSmallFileSize = 1024;
/* Big chunks: the send buffer fills after a handful of thread-pool round
 * trips instead of thousands, so the stall is quick and deterministic. */
const size_t kChunkSize = 1024 * 1024;

uvhttp_static_context_t* g_static_ctx = nullptr;

int StaticHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    return uvhttp_static_handle_request(g_static_ctx, req, resp) == UVHTTP_OK
               ? 0
               : -1;
}

std::string TempDir() {
    char tmpl[] = "/tmp/uvhttp_sf_timeout_XXXXXX";
    char* dir = mkdtemp(tmpl);
    return dir ? std::string(dir) : std::string();
}

bool WriteFile(const std::string& path, size_t size, char fill) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    char buf[65536];
    memset(buf, fill, sizeof(buf));
    size_t remaining = size;
    while (remaining > 0) {
        size_t n = remaining > sizeof(buf) ? sizeof(buf) : remaining;
        if (fwrite(buf, 1, n, f) != n) {
            fclose(f);
            return false;
        }
        remaining -= n;
    }
    fclose(f);
    return true;
}

int ConnectTo(int port, int rcvbuf) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (rcvbuf > 0) {
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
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

void StopLoop(uv_timer_t* t) {
    uv_stop((uv_loop_t*)t->data);
}

/* Run the loop for roughly `ms` milliseconds so the server can make
 * progress. */
void PumpFor(uv_loop_t* loop, int ms) {
    for (int elapsed = 0; elapsed < ms; elapsed += 5) {
        uv_timer_t timer;
        uv_timer_init(loop, &timer);
        timer.data = loop;
        uv_timer_start(&timer, StopLoop, 5, 0);
        uv_run(loop, UV_RUN_DEFAULT);
        uv_close((uv_handle_t*)&timer, NULL);
        uv_run(loop, UV_RUN_NOWAIT);
    }
}

/* Drain whatever the kernel buffered and report whether the peer closed.
 * A reset also counts as closed. The loop keeps running because the server
 * needs it to finish the cancelled sendfile and release the connection. */
bool DrainUntilEof(uv_loop_t* loop, int fd, int ms) {
    char buf[65536];
    for (int waited = 0; waited < ms; waited += 10) {
        ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n > 0) {
            continue;
        }
        if (n == 0) {
            return true;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            PumpFor(loop, 5);
            struct pollfd pfd = {fd, POLLIN, 0};
            poll(&pfd, 1, 5);
            continue;
        }
        return true; /* ECONNRESET and friends: peer is gone */
    }
    return false;
}

std::string ReadAll(uv_loop_t* loop, int fd, int ms) {
    std::string out;
    char buf[8192];
    for (int waited = 0; waited < ms; waited += 10) {
        PumpFor(loop, 5);
        struct pollfd pfd = {fd, POLLIN, 0};
        if (poll(&pfd, 1, 5) <= 0) {
            continue;
        }
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        out.append(buf, (size_t)n);
    }
    return out;
}

}  // namespace

class StaticSendfileTimeoutTest : public ::testing::Test {
   protected:
    void SetUp() override {
        dir_ = TempDir();
        ASSERT_FALSE(dir_.empty());
        ASSERT_TRUE(WriteFile(dir_ + "/big.bin", kBigFileSize, 'A'));
        ASSERT_TRUE(WriteFile(dir_ + "/small.bin", kSmallFileSize, 'S'));

        uvhttp_static_config_t config;
        memset(&config, 0, sizeof(config));
        strncpy(config.root_directory, dir_.c_str(),
                sizeof(config.root_directory) - 1);
        config.max_cache_size = 1024 * 1024;
        config.cache_ttl = 3600;
        config.max_cache_entries = 100;
        ASSERT_EQ(uvhttp_static_create(&config, &g_static_ctx), UVHTTP_OK);
        /* Short timeout, one retry: a client that never reads exhausts the
         * budget quickly and deterministically. */
        ASSERT_EQ(
            uvhttp_static_set_sendfile_config(g_static_ctx, 200, 1, kChunkSize),
            UVHTTP_OK);

        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/big.bin", StaticHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/small.bin", StaticHandler),
                  UVHTTP_OK);
        uvhttp_server_take_router(server_, router);
        ASSERT_EQ(uvhttp_server_listen(server_, "127.0.0.1", 0), UVHTTP_OK);
        /* Small send buffer, inherited by accepted sockets: the transfer
         * stalls after a few chunks instead of after megabytes. */
        uv_os_fd_t listen_fd = -1;
        ASSERT_EQ(uv_fileno((uv_handle_t*)&server_->tcp_handle, &listen_fd), 0);
        int sndbuf = 4096;
        setsockopt(listen_fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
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
            ASSERT_EQ(uvhttp_test_drain_and_close(loop_), 0);
            uvhttp_free(loop_);
        }
        if (g_static_ctx) {
            uvhttp_static_free(g_static_ctx);
            g_static_ctx = nullptr;
        }
        unlink((dir_ + "/big.bin").c_str());
        unlink((dir_ + "/small.bin").c_str());
        if (!dir_.empty()) {
            rmdir(dir_.c_str());
        }
    }

    std::string dir_;
    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

TEST_F(StaticSendfileTimeoutTest, FailedTransferClosesConnection) {
    /* Tiny receive window: the server fills the socket buffers fast. */
    int fd = ConnectTo(port_, 4096);
    ASSERT_GE(fd, 0);

    const char req[] = "GET /big.bin HTTP/1.1\r\nHost: "
                       "localhost\r\nConnection: keep-alive\r\n\r\n";
    ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));

    /* Never read while the transfer runs: sendfile stalls and the retry
     * budget is exhausted. */
    PumpFor(loop_, 1000);

    bool closed = DrainUntilEof(loop_, fd, 3000);
    EXPECT_TRUE(closed) << "connection stayed open after a failed sendfile; "
                           "the client would wait forever for the rest of "
                           "the body";

    /* A shutdown() would also make the client see EOF while the server still
     * holds the connection. The server-side count must reach zero while the
     * client socket is still open. */
    PumpFor(loop_, 500);
    uvhttp_server_stats_t stats;
    ASSERT_EQ(uvhttp_server_get_stats(server_, &stats), UVHTTP_OK);
    EXPECT_EQ(stats.active_connections, 0u)
        << "server still tracks the failed connection";
    close(fd);
}

TEST_F(StaticSendfileTimeoutTest, ServerStillServesAfterFailedTransfer) {
    int stalled = ConnectTo(port_, 4096);
    ASSERT_GE(stalled, 0);
    const char big_req[] = "GET /big.bin HTTP/1.1\r\nHost: "
                           "localhost\r\nConnection: keep-alive\r\n\r\n";
    ASSERT_EQ(send(stalled, big_req, strlen(big_req), 0),
              (ssize_t)strlen(big_req));
    PumpFor(loop_, 1000);
    DrainUntilEof(loop_, stalled, 3000);
    close(stalled);

    int fd = ConnectTo(port_, 0);
    ASSERT_GE(fd, 0);
    const char req[] = "GET /small.bin HTTP/1.1\r\nHost: "
                       "localhost\r\nConnection: close\r\n\r\n";
    ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));
    std::string raw = ReadAll(loop_, fd, 3000);
    close(fd);

    EXPECT_NE(raw.find("200 OK"), std::string::npos) << raw.substr(0, 200);
    EXPECT_NE(raw.find("Content-Length: 1024"), std::string::npos);
}

#endif /* UVHTTP_FEATURE_STATIC_FILES */
