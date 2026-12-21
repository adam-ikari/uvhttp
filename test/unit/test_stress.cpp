/**
 * @file test_stress.cpp
 * @brief UVHTTP stress test: many real HTTP requests against one live server
 *
 * The server runs on its own loop in a background thread; each request is a
 * fresh TCP connection over plain POSIX sockets (no curl subprocess), so the
 * whole file finishes in seconds and is safe to register with CTest.
 *
 * What a stress test can actually assert deterministically (no performance
 * numbers, see brain: benchmark-thermal-throttling):
 *   - every request gets a well-formed HTTP/1.1 200 with the expected body
 *   - the handler saw exactly as many requests as were sent
 *   - the server survives sequential, concurrent and keep-alive load
 *   - after stop(), the port is released and further connects fail
 */

#include "uvhttp_allocator.h"
#include "uvhttp_error.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <uv.h>
#include <vector>

#define STRESS_TEST_HOST "127.0.0.1"

/* One listening server on a background loop thread. */
class StressServer {
   public:
    StressServer() : loop_(nullptr), server_(nullptr), port_(0) {}

    ~StressServer() {
        stop();
    }

    /* Returns the port, or 0 when the server could not start. */
    int start() {
        loop_ = uv_loop_new();
        if (!loop_) {
            return 0;
        }
        if (uvhttp_server_new(loop_, &server_) != UVHTTP_OK) {
            return 0;
        }

        uvhttp_router_t* router = nullptr;
        if (uvhttp_router_new(&router) != UVHTTP_OK) {
            return 0;
        }
        if (uvhttp_router_add_route(router, "/", handler_) != UVHTTP_OK) {
            uvhttp_router_free(router);
            return 0;
        }
        /* From here on the server owns the router, whatever listen returns. */
        if (uvhttp_server_take_router(server_, router) != UVHTTP_OK) {
            return 0;
        }

        port_ = pick_port();
        if (uvhttp_server_listen(server_, STRESS_TEST_HOST, port_) !=
            UVHTTP_OK) {
            port_ = 0;
            return 0;
        }

        running_ = true;
        thread_ = std::thread([this]() {
            while (running_) {
                uv_run(loop_, UV_RUN_NOWAIT);
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
            /* Drain close handles so the loop can be closed cleanly. */
            uv_run(loop_, UV_RUN_NOWAIT);
        });
        return port_;
    }

    void stop() {
        running_ = false;
        if (thread_.joinable()) {
            thread_.join();
        }
        if (server_) {
            uvhttp_server_free(server_);
            server_ = nullptr;
        }
        if (loop_) {
            uv_loop_close(loop_);
            uvhttp_free(loop_);
            loop_ = nullptr;
        }
        port_ = 0;
    }

    int port() const {
        return port_;
    }

    static std::atomic<int> handled;

   private:
    static int pick_port() {
        /* Ask the kernel for a free port, then release it. Racy in theory,
         * acceptable in practice and far better than a fixed port that
         * collides with whatever else the machine runs. */
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        socklen_t len = sizeof(addr);
        bind(fd, (sockaddr*)&addr, sizeof(addr));
        getsockname(fd, (sockaddr*)&addr, &len);
        int port = ntohs(addr.sin_port);
        close(fd);
        return port;
    }

    static int handler_(uvhttp_request_t* request,
                        uvhttp_response_t* response) {
        (void)request;
        handled.fetch_add(1, std::memory_order_relaxed);
        static const char body[] = "OK";
        return uvhttp_respond(response, 200, "text/plain", body,
                              sizeof(body) - 1) == UVHTTP_OK
                   ? 0
                   : -1;
    }

    uv_loop_t* loop_;
    uvhttp_server_t* server_;
    int port_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

std::atomic<int> StressServer::handled{0};

static void wait_until_listening(int port) {
    for (int i = 0; i < 200; i++) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons((uint16_t)port);
        int rc = connect(fd, (sockaddr*)&addr, sizeof(addr));
        close(fd);
        if (rc == 0) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

/* One request. Returns false on any socket or protocol error. */
static bool http_get(int port, std::string* out) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (connect(fd, (sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }
    static const char req[] = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                              "Connection: close\r\n\r\n";
    if (write(fd, req, sizeof(req) - 1) != (ssize_t)(sizeof(req) - 1)) {
        close(fd);
        return false;
    }
    char buf[1024];
    ssize_t n;
    out->clear();
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        out->append(buf, (size_t)n);
    }
    close(fd);
    return n == 0;
}

static bool is_200_ok(const std::string& response) {
    return response.rfind("HTTP/1.1 200", 0) == 0 &&
           response.find("\r\n\r\nOK") != std::string::npos;
}

/* ========== Sequential load ========== */

TEST(StressTest, SequentialRequestsAllSucceed) {
    constexpr int kRequests = 200;
    StressServer server;
    ASSERT_NE(server.start(), 0);
    wait_until_listening(server.port());
    StressServer::handled = 0;

    for (int i = 0; i < kRequests; i++) {
        std::string response;
        ASSERT_TRUE(http_get(server.port(), &response)) << "request " << i;
        ASSERT_TRUE(is_200_ok(response)) << "request " << i << ": "
                                         << response.substr(0, 64);
    }
    EXPECT_EQ(StressServer::handled.load(), kRequests);
}

/* ========== Concurrent load ========== */

TEST(StressTest, ConcurrentRequestsAllSucceed) {
    constexpr int kThreads = 8;
    constexpr int kPerThread = 50;
    StressServer server;
    ASSERT_NE(server.start(), 0);
    wait_until_listening(server.port());
    StressServer::handled = 0;

    std::atomic<int> ok{0};
    std::atomic<int> failed{0};
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; t++) {
        workers.emplace_back([&, port = server.port()]() {
            for (int i = 0; i < kPerThread; i++) {
                std::string response;
                if (http_get(port, &response) && is_200_ok(response)) {
                    ok.fetch_add(1);
                } else {
                    failed.fetch_add(1);
                }
            }
        });
    }
    for (auto& w : workers) {
        w.join();
    }
    EXPECT_EQ(failed.load(), 0);
    EXPECT_EQ(ok.load(), kThreads * kPerThread);
    EXPECT_EQ(StressServer::handled.load(), kThreads * kPerThread);
}

/* ========== Keep-alive: several requests over one connection ========== */

TEST(StressTest, KeepAliveRequestsShareConnection) {
    constexpr int kRequests = 20;
    StressServer server;
    ASSERT_NE(server.start(), 0);
    wait_until_listening(server.port());
    StressServer::handled = 0;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(fd, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)server.port());
    ASSERT_EQ(connect(fd, (sockaddr*)&addr, sizeof(addr)), 0);

    static const char req[] = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    std::string buffer;
    int completed = 0;
    for (int i = 0; i < kRequests && completed < kRequests; i++) {
        ASSERT_EQ(write(fd, req, sizeof(req) - 1), (ssize_t)(sizeof(req) - 1));
        /* Read until a complete response (headers + 2-byte body) arrived. */
        char chunk[1024];
        struct timeval tv{2, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        while (buffer.find("\r\n\r\nOK") == std::string::npos) {
            ssize_t n = read(fd, chunk, sizeof(chunk));
            if (n < 0 && errno == EINTR) {
                continue; /* a signal must not abort the response read */
            }
            if (n <= 0) {
                if (n == 0) {
                    fprintf(stderr, "request %d: server closed the connection\n",
                            i);
                } else {
                    fprintf(stderr, "request %d: read error errno=%d\n", i,
                            errno);
                }
                break;
            }
            buffer.append(chunk, (size_t)n);
        }
        ASSERT_NE(buffer.find("\r\n\r\nOK"), std::string::npos)
            << "response " << i << " incomplete";
        buffer.erase(0, buffer.find("\r\n\r\nOK") + 6);
        completed++;
    }
    close(fd);
    EXPECT_EQ(completed, kRequests);
    EXPECT_EQ(StressServer::handled.load(), kRequests);
}

/* All requests written at once: the server serializes them through the one
 * request/response pair, preserving the unparsed bytes across each restart.
 * Every request must be answered, in order. */
TEST(StressTest, PipelinedRequestsAllAnswered) {
    constexpr int kRequests = 20;
    StressServer server;
    ASSERT_NE(server.start(), 0);
    wait_until_listening(server.port());
    StressServer::handled = 0;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(fd, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)server.port());
    ASSERT_EQ(connect(fd, (sockaddr*)&addr, sizeof(addr)), 0);

    static const char req[] = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    std::string all;
    for (int i = 0; i < kRequests; i++) {
        all.append(req, sizeof(req) - 1);
    }
    ASSERT_EQ(write(fd, all.data(), all.size()), (ssize_t)all.size());

    struct timeval tv{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    std::string buffer;
    int responses = 0;
    char chunk[4096];
    while (responses < kRequests) {
        ssize_t n = read(fd, chunk, sizeof(chunk));
        if (n < 0 && errno == EINTR) {
            continue; /* a signal must not abort the response read */
        }
        if (n <= 0) {
            if (n == 0) {
                fprintf(stderr, "pipelined: server closed after %d responses\n",
                        responses);
            } else {
                fprintf(stderr,
                        "pipelined: read error errno=%d after %d responses\n",
                        errno, responses);
            }
            break;
        }
        buffer.append(chunk, (size_t)n);
        size_t pos;
        while (responses < kRequests &&
               (pos = buffer.find("\r\n\r\nOK")) != std::string::npos) {
            buffer.erase(0, pos + 6);
            responses++;
        }
    }
    close(fd);
    EXPECT_EQ(responses, kRequests);
    EXPECT_EQ(StressServer::handled.load(), kRequests);
}

/* ========== Shutdown: the port is released after stop() ========== */

TEST(StressTest, StopReleasesPort) {
    StressServer server;
    int port = server.start();
    ASSERT_NE(port, 0);
    wait_until_listening(port);
    server.stop();

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(fd, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    EXPECT_NE(connect(fd, (sockaddr*)&addr, sizeof(addr)), 0);
    close(fd);
}
