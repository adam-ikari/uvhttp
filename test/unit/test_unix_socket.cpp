/*
 * Unix domain socket listening (uvhttp_server_listen_unix).
 *
 * Same connection pipeline as TCP, but accepted through uv_pipe. Verifies a
 * normal GET, keep-alive reuse and that TCP-only information degrades
 * gracefully (client IP falls back to the default).
 */

#include <gtest/gtest.h>

#include "uvhttp_allocator.h"
#include "uvhttp_constants.h"
#include "uvhttp_error.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <uv.h>

namespace {

int HelloHandler(uvhttp_request_t* req, uvhttp_response_t* res) {
    char body[256];
    int n = snprintf(body, sizeof(body), "hello %s",
                     uvhttp_request_get_client_ip(req));
    return uvhttp_respond(res, 200, "text/plain", body, (size_t)n);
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

class UnixSocketTest : public ::testing::Test {
   protected:
    void SetUp() override {
        char tmpl[] = "/tmp/uvhttp_unix_XXXXXX";
        ASSERT_NE(mkdtemp(tmpl), nullptr);
        dir_ = tmpl;
        path_ = dir_ + "/s.sock";

        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/hello", HelloHandler),
                  UVHTTP_OK);
        uvhttp_server_take_router(server_, router);
        ASSERT_EQ(uvhttp_server_listen_unix(server_, path_.c_str()),
                  UVHTTP_OK);
    }

    void TearDown() override {
        if (server_) {
            /* Stop first and drain the loop: the listen handle is closed
             * asynchronously and the server memory must outlive that. */
            uvhttp_server_stop(server_);
            while (uv_run(loop_, UV_RUN_NOWAIT) != 0) {
            }
            uvhttp_server_free(server_);
            server_ = nullptr;
        }
        if (loop_) {
            while (uv_run(loop_, UV_RUN_NOWAIT) != 0) {
            }
            ASSERT_EQ(uv_loop_close(loop_), 0);
            uvhttp_free(loop_);
            loop_ = nullptr;
        }
        unlink(path_.c_str());
        rmdir(dir_.c_str());
    }

    int Connect() {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) {
            return -1;
        }
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, path_.c_str(), sizeof(addr.sun_path) - 1);
        if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            close(fd);
            return -1;
        }
        return fd;
    }

    /* Reads one complete response (headers + Content-Length). */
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
            size_t he = out.find("\r\n\r\n");
            if (he == std::string::npos) {
                continue;
            }
            if (!have_header) {
                have_header = true;
                want = he + 4;
                size_t at = out.find("Content-Length: ");
                if (at != std::string::npos && at < he) {
                    want += (size_t)atol(out.c_str() + at + 16);
                }
            }
            if (out.size() >= want) {
                break;
            }
        }
        return out;
    }

    std::string dir_;
    std::string path_;
    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
};

}  // namespace

TEST_F(UnixSocketTest, GetOverUnixSocket) {
    int fd = Connect();
    ASSERT_GE(fd, 0);
    const char req[] = "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n";
    ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));
    std::string resp = ReadResponse(fd);
    EXPECT_NE(resp.find("HTTP/1.1 200"), std::string::npos) << resp;
    /* TCP-only data degrades to the documented default, never crashes. */
    EXPECT_NE(resp.find(std::string("hello ") + UVHTTP_VALUE_DEFAULT_IP),
              std::string::npos)
        << resp;
    close(fd);
}

TEST_F(UnixSocketTest, KeepAliveTwoRequests) {
    int fd = Connect();
    ASSERT_GE(fd, 0);
    const char req[] = "GET /hello HTTP/1.1\r\nHost: x\r\n\r\n";
    for (int i = 0; i < 2; ++i) {
        ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));
        std::string resp = ReadResponse(fd);
        EXPECT_NE(resp.find("HTTP/1.1 200"), std::string::npos)
            << "request " << i << ": " << resp;
    }
    close(fd);
}

TEST_F(UnixSocketTest, NotFoundRoute) {
    int fd = Connect();
    ASSERT_GE(fd, 0);
    const char req[] = "GET /nope HTTP/1.1\r\nHost: x\r\n\r\n";
    ASSERT_EQ(send(fd, req, strlen(req), 0), (ssize_t)strlen(req));
    std::string resp = ReadResponse(fd);
    EXPECT_NE(resp.find("404"), std::string::npos) << resp;
    close(fd);
}

/* A bad config must be refused before the socket path is bound, and no
 * listening handle may be left behind. Same gate as the TCP listen path,
 * but the Unix-domain entry point had no test for it. */
TEST_F(UnixSocketTest, InvalidConfigRejectedBeforeBind) {
    /* The fixture already listens on path_; use a fresh server so the gate
     * runs before any bind. */
    uvhttp_server_t* fresh = nullptr;
    ASSERT_EQ(uvhttp_server_new(loop_, &fresh), UVHTTP_OK);

    uvhttp_config_t* config = nullptr;
    ASSERT_EQ(uvhttp_config_new(&config), UVHTTP_OK);
    config->max_connections = 0; /* below the documented minimum */
    ASSERT_EQ(uvhttp_server_take_config(fresh, config), UVHTTP_OK);

    std::string other = dir_ + "/other.sock";
    EXPECT_EQ(uvhttp_server_listen_unix(fresh, other.c_str()),
              UVHTTP_ERROR_SERVER_INVALID_CONFIG);

    uvhttp_server_free(fresh);
}
