/*
 * Request framing (RFC 9112 §6): ambiguous Content-Length / Transfer-Encoding
 * combinations are the classic request-smuggling vectors. A server must
 * reject them, never pick one interpretation silently. These run against a
 * real listening server so the decision is observed on the wire.
 */

#include "uvhttp_error.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_response_internal.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <uv.h>

namespace {

int EchoHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    (void)req;
    const char* body = "ok";
    uvhttp_response_set_status(resp, 200);
    uvhttp_response_set_header(resp, "Content-Type", "text/plain");
    uvhttp_response_set_body(resp, body, strlen(body));
    return uvhttp_response_send(resp);
}

/* Returns the peer address as the library resolves it, so a test can assert
 * the AF_INET / AF_INET6 branches of uvhttp_request_get_client_ip against a
 * real socket. */
int ClientIpHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    const char* ip = uvhttp_request_get_client_ip(req);
    const char* body = ip ? ip : "";
    uvhttp_response_set_status(resp, 200);
    uvhttp_response_set_header(resp, "Content-Type", "text/plain");
    uvhttp_response_set_body(resp, body, strlen(body));
    return uvhttp_response_send(resp);
}

void Pump(uv_loop_t* loop, int ms) {
    uv_timer_t timer;
    uv_timer_init(loop, &timer);
    timer.data = loop;
    uv_timer_start(
        &timer, [](uv_timer_t* t) { uv_stop((uv_loop_t*)t->data); }, ms, 0);
    uv_run(loop, UV_RUN_DEFAULT);
    uv_close((uv_handle_t*)&timer, NULL);
    uv_run(loop, UV_RUN_NOWAIT);
}

int ConnectTo(int port, int family = AF_INET) {
    int fd = socket(family, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (family == AF_INET6) {
        struct sockaddr_in6 addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin6_family = AF_INET6;
        addr.sin6_port = htons((uint16_t)port);
        addr.sin6_addr = in6addr_loopback;
        if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            close(fd);
            return -1;
        }
        return fd;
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

/* Send the raw bytes and collect everything the server writes until it goes
 * quiet or closes. */
std::string Exchange(uv_loop_t* loop, int port, const std::string& request,
                     int family = AF_INET) {
    int fd = ConnectTo(port, family);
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

class RequestFramingTest : public ::testing::Test {
   protected:
    std::string listen_host_ = "127.0.0.1";

    void SetUp() override {
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/echo", EchoHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/ip", ClientIpHandler),
                  UVHTTP_OK);
        uvhttp_server_take_router(server_, router);
        ASSERT_EQ(uvhttp_server_listen(server_, listen_host_.c_str(), 0),
                  UVHTTP_OK);
        struct sockaddr_storage addr;
        int len = sizeof(addr);
        memset(&addr, 0, sizeof(addr));
        ASSERT_EQ(uv_tcp_getsockname(&server_->tcp_handle,
                                     (struct sockaddr*)&addr, &len),
                  0);
        port_ = ntohs(addr.ss_family == AF_INET6
                          ? ((struct sockaddr_in6*)&addr)->sin6_port
                          : ((struct sockaddr_in*)&addr)->sin_port);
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

/* Each of these is a request whose framing two HTTP implementations could
 * disagree on. The server must answer 400 and close, never 200. */
TEST_F(RequestFramingTest, AmbiguousFramingIsRejected) {
    const std::string follow = "GET /echo HTTP/1.1\r\nHost: x\r\n\r\n";
    const std::string cases[] = {
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5, 5\r\n\r\nhello",
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: +5\r\n\r\nhello",
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 0x5\r\n\r\nhello",
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: -1\r\n\r\nhello",
        "POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: identity\r\n\r\nhello",
        "POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked, "
        "chunked\r\n\r\n0\r\n\r\n",
        "POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n"
        "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
        "POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n"
        "Content-Length: 0\r\n\r\n0\r\n\r\n",
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n"
        "Transfer-Encoding: gzip\r\n\r\n",
        "POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n"
        "Content-Length: 5\r\n\r\nhello",
        "POST /echo HTTP/1.1\r\nHost: x\r\nX-A: v\r\n folded\r\n\r\n",
    };
    for (const std::string& req : cases) {
        std::string raw = Exchange(loop_, port_, req + follow);
        EXPECT_NE(raw.find("HTTP/1.1 400 Bad Request"), std::string::npos)
            << req << " -> " << raw;
        EXPECT_NE(raw.find("Connection: close"), std::string::npos) << raw;
        EXPECT_EQ(raw.find("HTTP/1.1 200"), std::string::npos)
            << "ambiguous framing was accepted: " << req << " -> " << raw;
    }
}

/* Positive control: a well-formed chunked body is accepted and the next
 * pipelined request is still framed correctly. Without this the rejection
 * test above could pass by rejecting everything. */
TEST_F(RequestFramingTest, ValidChunkedBodyIsAccepted) {
    std::string raw = Exchange(
        loop_, port_,
        "POST /echo HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n"
        "5\r\nhello\r\n0\r\n\r\n"
        "GET /echo HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_EQ(raw.find("HTTP/1.1 200 OK"), 0u) << raw;
    size_t second = raw.find("HTTP/1.1 200 OK", 1);
    EXPECT_NE(second, std::string::npos) << raw;
    EXPECT_EQ(raw.find("HTTP/1.1 400"), std::string::npos) << raw;
}

/* RFC 9112 §3.2: HTTP/1.1 requires exactly one Host field. A missing or
 * repeated Host makes the request ambiguous for virtual hosting and cache
 * keys, so it must be a 400 rather than a normal dispatch. */
TEST_F(RequestFramingTest, Http11RequiresExactlyOneHostHeader) {
    std::string raw = Exchange(loop_, port_, "GET /echo HTTP/1.1\r\n\r\n");
    EXPECT_NE(raw.find("HTTP/1.1 400"), std::string::npos)
        << "missing Host was accepted: " << raw;

    raw = Exchange(loop_, port_,
                   "GET /echo HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n");
    EXPECT_NE(raw.find("HTTP/1.1 400"), std::string::npos)
        << "duplicate Host was accepted: " << raw;

    raw = Exchange(loop_, port_, "GET /echo HTTP/1.1\r\nHost: a\r\n\r\n");
    EXPECT_NE(raw.find("HTTP/1.1 200"), std::string::npos) << raw;
}

/* RFC 9110 §9.3.6: a 2xx to CONNECT tells the client the tunnel is
 * established. This server has no tunnel support, so CONNECT must be refused
 * rather than dispatched through an ANY route like a normal request. */
TEST_F(RequestFramingTest, ConnectIsRefusedNeverDispatched) {
    for (const char* req :
         {"CONNECT example.com:443 HTTP/1.1\r\nHost: example.com:443\r\n\r\n",
          "CONNECT /echo HTTP/1.1\r\nHost: x\r\n\r\n"}) {
        std::string raw = Exchange(loop_, port_, req);
        EXPECT_NE(raw.find("HTTP/1.1 501"), std::string::npos)
            << req << " -> " << raw;
        EXPECT_EQ(raw.find("HTTP/1.1 200"), std::string::npos)
            << "CONNECT was dispatched as a normal request: " << raw;
    }
}

/* Listening on an IPv6 literal: uvhttp_server_listen used to always call
 * uv_ip4_addr, so "::1" was rejected before the socket existed. */
class RequestFramingIpv6Test : public RequestFramingTest {
   protected:
    RequestFramingIpv6Test() {
        listen_host_ = "::1";
    }
};

TEST_F(RequestFramingIpv6Test, Ipv6LoopbackServesRequests) {
    std::string raw = Exchange(
        loop_, port_, "GET /echo HTTP/1.1\r\nHost: [::1]\r\n\r\n", AF_INET6);
    EXPECT_EQ(raw.find("HTTP/1.1 200 OK"), 0u) << raw;
}

/* get_client_ip resolves the real peer address of the accepted socket. */
TEST_F(RequestFramingTest, ClientIpIsIpv4PeerAddress) {
    std::string raw =
        Exchange(loop_, port_, "GET /ip HTTP/1.1\r\nHost: x\r\n\r\n");
    EXPECT_NE(raw.find("\r\n\r\n127.0.0.1"), std::string::npos) << raw;
}

TEST_F(RequestFramingIpv6Test, ClientIpIsIpv6PeerAddress) {
    std::string raw = Exchange(
        loop_, port_, "GET /ip HTTP/1.1\r\nHost: [::1]\r\n\r\n", AF_INET6);
    EXPECT_NE(raw.find("\r\n\r\n::1"), std::string::npos) << raw;
}

/* RFC 9112 §3.2: a Host header field with an invalid field value gets a 400,
 * not a dispatched request (Host feeds vhost selection and absolute links). */
TEST_F(RequestFramingTest, InvalidHostValueIsRejected) {
    for (const char* host : {"a b", "evil.com/path", "", "example.com:"}) {
        std::string req =
            std::string("GET /echo HTTP/1.1\r\nHost: ") + host + "\r\n\r\n";
        std::string raw = Exchange(loop_, port_, req);
        EXPECT_NE(raw.find("HTTP/1.1 400"), std::string::npos)
            << "Host: " << host << " -> " << raw;
    }
    for (const char* host :
         {"example.com", "example.com:8080", "[::1]:8080", "127.0.0.1"}) {
        std::string req =
            std::string("GET /echo HTTP/1.1\r\nHost: ") + host + "\r\n\r\n";
        std::string raw = Exchange(loop_, port_, req);
        EXPECT_NE(raw.find("HTTP/1.1 200"), std::string::npos)
            << "Host: " << host << " -> " << raw;
    }
}

/* RFC 9112 §3.2: an invalid Host value is a 400 for any HTTP version; only
 * the "missing Host" requirement is HTTP/1.1-specific. */
TEST_F(RequestFramingTest, Http10InvalidHostValueIsRejected) {
    std::string raw =
        Exchange(loop_, port_, "GET /echo HTTP/1.0\r\nHost: evil/path\r\n\r\n");
    EXPECT_NE(raw.find("HTTP/1.1 400"), std::string::npos) << raw;
    /* Without a Host, HTTP/1.0 is still valid. */
    raw = Exchange(loop_, port_, "GET /echo HTTP/1.0\r\n\r\n");
    EXPECT_NE(raw.find("HTTP/1.1 200"), std::string::npos) << raw;
}

/* A dual-stack listener ("::") accepts IPv4 peers as v4-mapped addresses;
 * get_client_ip must report them as plain IPv4 (127.0.0.1), not
 * ::ffff:127.0.0.1, so per-IP policy sees one address per client. */
class RequestFramingDualStackTest : public RequestFramingTest {
   protected:
    RequestFramingDualStackTest() {
        listen_host_ = "::";
    }
};

TEST_F(RequestFramingDualStackTest, MappedIpv4PeerIsReportedAsIpv4) {
    std::string raw =
        Exchange(loop_, port_, "GET /ip HTTP/1.1\r\nHost: x\r\n\r\n", AF_INET);
    ASSERT_FALSE(raw.empty()) << "dual-stack listener did not accept IPv4";
    EXPECT_NE(raw.find("\r\n\r\n127.0.0.1"), std::string::npos) << raw;
}
