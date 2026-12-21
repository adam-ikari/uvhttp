/*
 * Wire-level HTTP response semantics: HEAD and Connection: close.
 *
 * Both are RFC MUSTs that a handler-level unit test cannot see: the decision
 * is made while the response is built and while the write-completion callback
 * decides whether to restart reads or close the socket. These tests drive a
 * real server over a real socket and inspect the exact bytes and EOF.
 */

#include "uvhttp_error.h"
#include "uvhttp_response_internal.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <uv.h>

namespace {

const char kBody[] = "BODY-BYTES-1234567890";

int EchoHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_response_set_status(resp, 200);
    uvhttp_response_set_header(resp, "Content-Type", "text/plain");
    uvhttp_response_set_body(resp, kBody, strlen(kBody));
    return uvhttp_response_send(resp);
}

const char kMultiBody[] = "multi";

int MultiHeaderHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_header_view_t headers[] = {
        {"Content-Type", "application/json"},
        {"X-Request-Id", "abc-123"},
    };
    return uvhttp_respond_with_headers(resp, 200, headers, 2, kMultiBody,
                                       strlen(kMultiBody));
}

const char kAtomicBody[] = "{\"ok\":1}";

int AtomicHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    return uvhttp_respond(resp, 201, "application/json", kAtomicBody,
                          strlen(kAtomicBody));
}

/* Statuses that never carry content (RFC 9110 §6.4.1). A body set by the
 * handler must not reach the wire, or the next keep-alive response is read
 * as part of this one's body. */
int NoContentHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_response_set_status(resp, 204);
    uvhttp_response_set_body(resp, kBody, strlen(kBody));
    return uvhttp_response_send(resp);
}

int NotModifiedHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_response_set_status(resp, 304);
    uvhttp_response_set_body(resp, kBody, strlen(kBody));
    return uvhttp_response_send(resp);
}

int SwitchingProtocolsHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_response_set_status(resp, 101);
    return uvhttp_response_send(resp);
}

/* Deliberately wrong caller-set Content-Length; the framework must fix it. */
int MismatchedLengthHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_response_set_header(resp, "Content-Length", "3");
    uvhttp_response_set_body(resp, kBody, strlen(kBody));
    return uvhttp_response_send(resp);
}

int DateHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_response_set_header(resp, "Date", "Sun, 06 Nov 1994 08:49:37 GMT");
    uvhttp_response_set_body(resp, kBody, strlen(kBody));
    return uvhttp_response_send(resp);
}

/* 205 also suppresses content but must still advertise a zero length. */
int ResetContentHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    uvhttp_response_set_status(resp, 205);
    uvhttp_response_set_body(resp, kBody, strlen(kBody));
    return uvhttp_response_send(resp);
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

void StopLoop(uv_timer_t* t) {
    uv_stop((uv_loop_t*)t->data);
}

void Pump(uv_loop_t* loop, int ms) {
    uv_timer_t timer;
    uv_timer_init(loop, &timer);
    timer.data = loop;
    uv_timer_start(&timer, StopLoop, ms, 0);
    uv_run(loop, UV_RUN_DEFAULT);
    uv_close((uv_handle_t*)&timer, NULL);
    uv_run(loop, UV_RUN_NOWAIT);
}

struct RawResponse {
    std::string headers;
    std::string body;
    size_t declared_length = 0;
    bool closed = false;
};

/* Send a caller-supplied request, pump the loop until the header block is
 * complete, then collect exactly Content-Length body bytes. `expect_body`
 * controls whether the body is read: HEAD must declare a length but must not
 * put matching bytes on the wire. */
bool Exchange(uv_loop_t* loop, int port, const std::string& request,
              bool expect_body, RawResponse* out) {
    int fd = ConnectTo(port);
    if (fd < 0) {
        return false;
    }
    if (send(fd, request.data(), request.size(), 0) != (ssize_t)request.size()) {
        close(fd);
        return false;
    }

    std::string raw;
    char buf[4096];
    bool have_headers = false;
    for (int i = 0; i < 200 && !have_headers; ++i) {
        Pump(loop, 5);
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        if (poll(&pfd, 1, 20) <= 0) {
            continue;
        }
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            close(fd);
            return false;
        }
        if (n == 0) {
            out->closed = true;
            break;
        }
        raw.append(buf, (size_t)n);
        size_t sep = raw.find("\r\n\r\n");
        if (sep != std::string::npos) {
            out->headers = raw.substr(0, sep);
            const std::string key = "Content-Length: ";
            size_t at = out->headers.find(key);
            if (at == std::string::npos) {
                close(fd);
                return false;
            }
            out->declared_length =
                (size_t)atol(out->headers.c_str() + at + key.size());
            have_headers = true;
        }
    }
    if (!have_headers) {
        close(fd);
        return false;
    }

    size_t body_start = raw.find("\r\n\r\n") + 4;
    if (expect_body) {
        while (raw.size() < body_start + out->declared_length) {
            Pump(loop, 5);
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            int ready = poll(&pfd, 1, 50);
            if (ready < 0) {
                break;
            }
            if (ready == 0) {
                continue;
            }
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                if (n == 0) {
                    out->closed = true;
                }
                break;
            }
            raw.append(buf, (size_t)n);
        }
        out->body = raw.substr(body_start);
        /* Distinguish "server closed after the response" from "socket left
         * open for another request" without relying on a timeout alone. */
        for (int i = 0; i < 20 && !out->closed; ++i) {
            Pump(loop, 5);
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            int ready = poll(&pfd, 1, 20);
            if (ready <= 0) {
                continue;
            }
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n == 0) {
                out->closed = true;
            }
        }
    } else {
        /* HEAD: give any misplaced body bytes a chance to arrive before we
         * conclude none were sent. */
        for (int i = 0; i < 10; ++i) {
            Pump(loop, 5);
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            int ready = poll(&pfd, 1, 10);
            if (ready <= 0) {
                continue;
            }
            ssize_t n = recv(fd, buf, sizeof(buf), 0);
            if (n <= 0) {
                break;
            }
            raw.append(buf, (size_t)n);
        }
        out->body = raw.substr(body_start);
    }
    close(fd);
    return true;
}

/* Send one request (or a pipelined pair) and collect every byte the server
 * writes until it goes quiet. No Content-Length parsing: the point is to see
 * exactly what follows the first header block. */
std::string CollectRaw(uv_loop_t* loop, int port, const std::string& request) {
    int fd = ConnectTo(port);
    if (fd < 0) {
        return "";
    }
    if (send(fd, request.data(), request.size(), 0) !=
        (ssize_t)request.size()) {
        close(fd);
        return "";
    }
    std::string raw;
    char buf[4096];
    for (int i = 0; i < 100; ++i) {
        Pump(loop, 5);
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
        raw.append(buf, (size_t)n);
    }
    close(fd);
    return raw;
}

}  // namespace

class HttpResponseSemanticsTest : public ::testing::Test {
   protected:
    void SetUp() override {
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/", EchoHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/echo", EchoHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/atomic", AtomicHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/multi", MultiHeaderHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/n204", NoContentHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/n304", NotModifiedHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/n205", ResetContentHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/date", DateHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/badlen",
                                          MismatchedLengthHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/n101",
                                          SwitchingProtocolsHandler),
                  UVHTTP_OK);
        uvhttp_server_take_router(server_, router);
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
        uv_run(loop_, UV_RUN_NOWAIT);
        uv_loop_close(loop_);
        uvhttp_free(loop_);
    }
    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

TEST_F(HttpResponseSemanticsTest, HeadDeclaresLengthButSendsNoBody) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "HEAD /echo HTTP/1.1\r\nHost: localhost\r\n\r\n",
                         /*expect_body=*/false, &resp));
    EXPECT_EQ(resp.declared_length, strlen(kBody));
    EXPECT_TRUE(resp.body.empty())
        << "HEAD response leaked " << resp.body.size() << " body bytes";
}

TEST_F(HttpResponseSemanticsTest, ConnectionCloseClosesAfterResponse) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /echo HTTP/1.1\r\nHost: localhost\r\n"
                         "Connection: close\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_NE(resp.headers.find("Connection: close"), std::string::npos);
    EXPECT_EQ(resp.body, kBody);
    /* The socket must be closed by the server, not merely left idle. */
    EXPECT_TRUE(resp.closed);
}

TEST_F(HttpResponseSemanticsTest, Http10DefaultsToClose) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /echo HTTP/1.0\r\nHost: localhost\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_NE(resp.headers.find("Connection: close"), std::string::npos);
    EXPECT_TRUE(resp.closed);
}

TEST_F(HttpResponseSemanticsTest, Http10KeepAliveTokenStaysOpen) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /echo HTTP/1.0\r\nHost: localhost\r\n"
                         "Connection: keep-alive\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_NE(resp.headers.find("Connection: keep-alive"), std::string::npos);
    EXPECT_FALSE(resp.closed);
}

/* HEAD on 1.0: disabled by default and no body sent. Each rule has its own
 * cases, but their overlap did not: body suppression goes through
 * head_request, Connection through the version check; if one is skipped on
 * a HEAD request, only a combined request reveals it. */
TEST_F(HttpResponseSemanticsTest, HeadOnHttp10DeclaresLengthSendsNoBodyAndClosesConnection) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "HEAD /echo HTTP/1.0\r\nHost: localhost\r\n\r\n",
                         /*expect_body=*/false, &resp));
    EXPECT_EQ(resp.declared_length, strlen(kBody));
    EXPECT_TRUE(resp.body.empty())
        << "HEAD response leaked " << resp.body.size() << " body bytes";
    EXPECT_NE(resp.headers.find("Connection: close"), std::string::npos);
    /* Not asserting resp.closed: the HEAD branch of Exchange() does not track
     * EOF (it only reads body bytes), so it cannot tell a closed socket from
     * an idle one. The header above is what the server promises. */
}

TEST_F(HttpResponseSemanticsTest, AtomicRespondSendsStatusTypeAndBody) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /atomic HTTP/1.1\r\nHost: localhost\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_NE(resp.headers.find("HTTP/1.1 201"), std::string::npos);
    EXPECT_NE(resp.headers.find("Content-Type: application/json"),
              std::string::npos);
    EXPECT_EQ(resp.body, kAtomicBody);
    EXPECT_EQ(resp.declared_length, strlen(kAtomicBody));
}

TEST_F(HttpResponseSemanticsTest, AtomicRespondWithSendsAllHeaders) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /multi HTTP/1.1\r\nHost: localhost\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_NE(resp.headers.find("Content-Type: application/json"),
              std::string::npos);
    EXPECT_NE(resp.headers.find("X-Request-Id: abc-123"), std::string::npos);
    EXPECT_EQ(resp.body, kMultiBody);
}

TEST_F(HttpResponseSemanticsTest, Http11DefaultStaysKeepAlive) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /echo HTTP/1.1\r\nHost: localhost\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_NE(resp.headers.find("Connection: keep-alive"), std::string::npos);
    EXPECT_FALSE(resp.closed);
}

/* The Connection header is a token list, and the tokens are matched whole:
 * on 1.1 a `close` anywhere in it closes; on 1.0 only a real `keep-alive`
 * token keeps the socket open. A substring compare would treat
 * `x-close-ish` as close and `keep-alive-x` as keep-alive. */
TEST_F(HttpResponseSemanticsTest, Http11CloseTokenInListCloses) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /echo HTTP/1.1\r\nHost: localhost\r\n"
                         "Connection: Upgrade, close\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_TRUE(resp.closed) << resp.headers;
}

TEST_F(HttpResponseSemanticsTest, Http11CloseSubstringIsNotClose) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /echo HTTP/1.1\r\nHost: localhost\r\n"
                         "Connection: x-close-ish\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_FALSE(resp.closed) << resp.headers;
}

TEST_F(HttpResponseSemanticsTest, Http10KeepAliveSubstringStaysClosed) {
    RawResponse resp;
    ASSERT_TRUE(Exchange(loop_, port_,
                         "GET /echo HTTP/1.0\r\nHost: localhost\r\n"
                         "Connection: keep-alive-x\r\n\r\n",
                         /*expect_body=*/true, &resp));
    EXPECT_TRUE(resp.closed) << resp.headers;
}

/* 204 and 304 never carry content. If the handler sets a body anyway it must
 * be dropped, along with the auto-generated Content-Length, or a pipelined
 * next response is swallowed as body bytes. The second status line appearing
 * immediately after the first header block is the observable proof. */
TEST_F(HttpResponseSemanticsTest, NoContentSendsNoBodyOrContentLength) {
    const std::string two =
        "GET /n204 HTTP/1.1\r\nHost: localhost\r\n\r\n"
        "GET /echo HTTP/1.1\r\nHost: localhost\r\n\r\n";
    std::string raw = CollectRaw(loop_, port_, two);
    ASSERT_NE(raw.find("HTTP/1.1 204 No Content\r\n"), std::string::npos)
        << raw;
    size_t hdr_end = raw.find("\r\n\r\n");
    ASSERT_NE(hdr_end, std::string::npos) << raw;
    EXPECT_EQ(raw.substr(0, hdr_end).find("Content-Length"), std::string::npos)
        << raw;
    EXPECT_EQ(raw.compare(hdr_end + 4, strlen("HTTP/1.1 200 OK"),
                          "HTTP/1.1 200 OK"),
              0)
        << raw;
}

TEST_F(HttpResponseSemanticsTest, NotModifiedSendsNoBody) {
    const std::string two =
        "GET /n304 HTTP/1.1\r\nHost: localhost\r\n\r\n"
        "GET /echo HTTP/1.1\r\nHost: localhost\r\n\r\n";
    std::string raw = CollectRaw(loop_, port_, two);
    ASSERT_NE(raw.find("HTTP/1.1 304 Not Modified\r\n"), std::string::npos)
        << raw;
    size_t hdr_end = raw.find("\r\n\r\n");
    ASSERT_NE(hdr_end, std::string::npos) << raw;
    EXPECT_EQ(raw.compare(hdr_end + 4, strlen("HTTP/1.1 200 OK"),
                          "HTTP/1.1 200 OK"),
              0)
        << raw;
}

/* 205 is the odd one out: content is suppressed but RFC 9110 §15.3.6 requires
 * the response to advertise an empty body, so Content-Length: 0 stays. */
TEST_F(HttpResponseSemanticsTest, ResetContentSendsZeroLengthNoBody) {
    const std::string two =
        "GET /n205 HTTP/1.1\r\nHost: localhost\r\n\r\n"
        "GET /echo HTTP/1.1\r\nHost: localhost\r\n\r\n";
    std::string raw = CollectRaw(loop_, port_, two);
    ASSERT_NE(raw.find("HTTP/1.1 205 Reset Content\r\n"), std::string::npos)
        << raw;
    size_t hdr_end = raw.find("\r\n\r\n");
    ASSERT_NE(hdr_end, std::string::npos) << raw;
    EXPECT_NE(raw.substr(0, hdr_end).find("Content-Length: 0"),
              std::string::npos)
        << raw;
    EXPECT_EQ(raw.compare(hdr_end + 4, strlen("HTTP/1.1 200 OK"),
                          "HTTP/1.1 200 OK"),
              0)
        << raw;
}

/* RFC 9112 §3.2.2: absolute-form targets are valid and the target's host
 * wins over Host. They must route like origin-form, with or without a path
 * and query. */
TEST_F(HttpResponseSemanticsTest, AbsoluteFormTargetRoutesByPath) {
    const char* cases[] = {
        "GET http://example.com/echo HTTP/1.1\r\nHost: other.example\r\n\r\n",
        "GET http://example.com/echo?x=1 HTTP/1.1\r\n"
        "Host: other.example\r\n\r\n",
        "GET http://example.com HTTP/1.1\r\nHost: other.example\r\n\r\n",
        "GET http://example.com?x=1 HTTP/1.1\r\nHost: other.example\r\n\r\n",
    };
    for (const char* req : cases) {
        std::string raw = CollectRaw(loop_, port_, req);
        EXPECT_NE(raw.find("HTTP/1.1 200 OK"), std::string::npos)
            << req << " -> " << raw;
    }
}

/* A syntactically invalid request must be answered with a status and
 * Connection: close (RFC 9112 §9.6), not a silent TCP close. Oversized
 * parts get the specific 414/431 instead of a generic 400. */
TEST_F(HttpResponseSemanticsTest, MalformedRequestGetsStatusAndClose) {
    struct BadCase {
        std::string req;
        const char* status;
    };
    const std::string long_url =
        "GET /" + std::string(3000, 'a') + " HTTP/1.1\r\nHost: x\r\n\r\n";
    const std::string long_header = "GET /echo HTTP/1.1\r\nHost: x\r\n"
                                    "X-A: " + std::string(6000, 'b') +
                                    "\r\n\r\n";
    const BadCase cases[] = {
        {long_url, "HTTP/1.1 414 URI Too Long"},
        {"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n"
         "Content-Length: 6\r\n\r\nhello",
         "HTTP/1.1 400 Bad Request"},
        {"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n"
         "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
         "HTTP/1.1 400 Bad Request"},
        {long_header, "HTTP/1.1 431 Request Header Fields Too Large"},
    };
    for (const BadCase& c : cases) {
        std::string raw = CollectRaw(loop_, port_, c.req);
        EXPECT_NE(raw.find(c.status), std::string::npos)
            << c.status << " missing: " << raw;
        EXPECT_NE(raw.find("Connection: close"), std::string::npos) << raw;
    }
}

/* Pipelined requests are serialised one response at a time; the malformed
 * tail gets its own 400 after both valid responses, in order. */
TEST_F(HttpResponseSemanticsTest, MalformedPipelineKeepsEarlierResponses) {
    std::string raw = CollectRaw(
        loop_, port_,
        "GET /echo HTTP/1.1\r\nHost: x\r\n\r\n"
        "GET /echo HTTP/1.1\r\nHost: x\r\n\r\n"
        "BOGUS\r\n\r\n");
    size_t first = raw.find("HTTP/1.1 200 OK");
    ASSERT_NE(first, std::string::npos) << raw;
    size_t second = raw.find("HTTP/1.1 200 OK", first + 1);
    ASSERT_NE(second, std::string::npos) << raw;
    size_t bad = raw.find("HTTP/1.1 400 Bad Request");
    ASSERT_NE(bad, std::string::npos) << raw;
    EXPECT_LT(second, bad) << raw;
}

/* RFC 9110 §6.6.1: every response except 1xx carries a Date, in IMF-fixdate
 * form. A caller-supplied Date is kept as-is and not duplicated. */
TEST_F(HttpResponseSemanticsTest, DateHeaderIsSentOnceInImfFixdate) {
    std::string raw =
        CollectRaw(loop_, port_, "GET /echo HTTP/1.1\r\nHost: x\r\n\r\n");
    size_t at = raw.find("Date: ");
    ASSERT_NE(at, std::string::npos) << raw;
    size_t eol = raw.find("\r\n", at);
    ASSERT_NE(eol, std::string::npos);
    std::string date = raw.substr(at + 6, eol - at - 6);
    EXPECT_EQ(date.size(), 29u) << date;
    EXPECT_EQ(date.compare(26, 3, "GMT"), 0) << date;
    EXPECT_EQ(raw.find("Date: ", at + 1), std::string::npos) << raw;
}

TEST_F(HttpResponseSemanticsTest, CallerDateIsKeptNotDuplicated) {
    std::string raw =
        CollectRaw(loop_, port_, "GET /date HTTP/1.1\r\nHost: x\r\n\r\n");
    size_t at = raw.find("Date: ");
    ASSERT_NE(at, std::string::npos) << raw;
    EXPECT_NE(raw.find("Date: Sun, 06 Nov 1994 08:49:37 GMT"),
              std::string::npos)
        << raw;
    EXPECT_EQ(raw.find("Date: ", at + 1), std::string::npos) << raw;
}

TEST_F(HttpResponseSemanticsTest, InformationalResponseHasNoDate) {
    std::string raw =
        CollectRaw(loop_, port_, "GET /n101 HTTP/1.1\r\nHost: x\r\n\r\n");
    ASSERT_NE(raw.find("HTTP/1.1 101"), std::string::npos) << raw;
    EXPECT_EQ(raw.find("Date: "), std::string::npos) << raw;
}

/* RFC 9110 §9.3.7: OPTIONS * targets the server as a whole and must be
 * answered 200 by the server, not 404 by the router. */
TEST_F(HttpResponseSemanticsTest, OptionsAsteriskGets200Not404) {
    std::string raw = CollectRaw(
        loop_, port_, "OPTIONS * HTTP/1.1\r\nHost: localhost\r\n\r\n");
    EXPECT_NE(raw.find("HTTP/1.1 200 OK"), std::string::npos) << raw;
    EXPECT_NE(raw.find("Allow: OPTIONS"), std::string::npos) << raw;
    EXPECT_EQ(raw.find("HTTP/1.1 404"), std::string::npos) << raw;
}

/* A caller-set Content-Length that disagrees with the body must be corrected
 * before it reaches the wire, or the next pipelined response is read as body
 * bytes. */
TEST_F(HttpResponseSemanticsTest, MismatchedContentLengthIsCorrected) {
    std::string raw = CollectRaw(loop_, port_,
                                 "GET /badlen HTTP/1.1\r\nHost: x\r\n\r\n"
                                 "GET /echo HTTP/1.1\r\nHost: x\r\n\r\n");
    size_t hdr_end = raw.find("\r\n\r\n");
    ASSERT_NE(hdr_end, std::string::npos) << raw;
    std::string first = raw.substr(0, hdr_end);
    EXPECT_NE(first.find("Content-Length: 21"), std::string::npos) << first;
    EXPECT_EQ(first.find("Content-Length: 3\r"), std::string::npos) << first;
    size_t body_len = strlen(kBody);
    ASSERT_GE(raw.size(), hdr_end + 4 + body_len);
    EXPECT_EQ(raw.compare(hdr_end + 4, body_len, kBody), 0) << raw;
    EXPECT_EQ(raw.compare(hdr_end + 4 + body_len, strlen("HTTP/1.1 200 OK"),
                          "HTTP/1.1 200 OK"),
              0)
        << raw;
}

/* The connection cap is enforced at accept time and tells the rejected peer
 * why with a real 503; the mock test only proves the counter. This drives it
 * over real sockets: one live connection, the second is rejected, and after
 * the first closes a new one is accepted again. */
TEST_F(HttpResponseSemanticsTest, ConnectionLimitSends503AndRecovers) {
    uvhttp_config_t* config = nullptr;
    ASSERT_EQ(uvhttp_config_new(&config), UVHTTP_OK);
    config->max_connections = 1;
    ASSERT_EQ(uvhttp_server_take_config(server_, config), UVHTTP_OK);

    auto exchange = [&](int fd, const char* req, int pumps) -> std::string {
        if (send(fd, req, strlen(req), 0) != (ssize_t)strlen(req)) {
            return "";
        }
        std::string out;
        char buf[4096];
        for (int i = 0; i < pumps; ++i) {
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
            if (out.find("\r\n\r\n") != std::string::npos) {
                break;
            }
        }
        return out;
    };
    const char req[] = "GET /echo HTTP/1.1\r\nHost: x\r\n\r\n";

    int fd1 = ConnectTo(port_);
    ASSERT_GE(fd1, 0);
    std::string first = exchange(fd1, req, 50);
    EXPECT_NE(first.find("HTTP/1.1 200"), std::string::npos) << first;

    int fd2 = ConnectTo(port_);
    ASSERT_GE(fd2, 0);
    std::string second = exchange(fd2, req, 50);
    /* Complete rejection, not just the status line. */
    EXPECT_NE(second.find("HTTP/1.1 503 Service Unavailable"),
              std::string::npos)
        << second;
    EXPECT_NE(second.find("Content-Length: 19"), std::string::npos) << second;
    EXPECT_NE(second.find("Connection: close"), std::string::npos) << second;
    /* RFC 9110 §6.6.1: this response is built outside the response builder,
     * but it is still an origin-server response. */
    EXPECT_NE(second.find("Date: "), std::string::npos) << second;
    EXPECT_NE(second.find("\r\n\r\nService Unavailable"), std::string::npos)
        << second;
    EXPECT_EQ(second.find("HTTP/1.1 200"), std::string::npos) << second;

    /* The connection must end (not hang). It ends with RST rather than FIN
     * because the server never reads the request bytes sitting in its receive
     * queue; the full 503 above has already been delivered at that point. */
    bool rejected_ended = false;
    char buf[256];
    for (int i = 0; i < 100 && !rejected_ended; ++i) {
        Pump(loop_, 5);
        struct pollfd pfd;
        pfd.fd = fd2;
        pfd.events = POLLIN;
        if (poll(&pfd, 1, 10) <= 0) {
            continue;
        }
        ssize_t n = recv(fd2, buf, sizeof(buf), 0);
        if (n == 0 || (n < 0 && errno == ECONNRESET)) {
            rejected_ended = true;
        } else if (n < 0) {
            break;
        }
    }
    EXPECT_TRUE(rejected_ended) << "503 后连接应结束";

    close(fd1);
    close(fd2);
    for (int i = 0; i < 100 && server_->active_connections != 0; ++i) {
        Pump(loop_, 5);
    }
    ASSERT_EQ(server_->active_connections, 0u);

    int fd3 = ConnectTo(port_);
    ASSERT_GE(fd3, 0);
    std::string third = exchange(fd3, req, 50);
    EXPECT_NE(third.find("HTTP/1.1 200"), std::string::npos) << third;
    close(fd3);
}

/* RFC 9112 §3.2.4: asterisk-form is only valid for OPTIONS. Any other
 * method with "*" is a malformed request target, not a path to route. */
TEST_F(HttpResponseSemanticsTest, AsteriskFormWithOtherMethodIs400) {
    std::string raw =
        CollectRaw(loop_, port_, "GET * HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_NE(raw.find("HTTP/1.1 400"), std::string::npos) << raw;
    EXPECT_EQ(raw.find("HTTP/1.1 200"), std::string::npos) << raw;
}
