/*
 * Conditional requests (RFC 9110 §13): If-None-Match / If-Modified-Since
 * decision helper and the 304 response helper.
 */

#include <gtest/gtest.h>

#include "uvhttp_allocator.h"
#include "uvhttp_conditional.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <uv.h>

namespace {

/* 2023-11-14 22:13:20 UTC */
const time_t kMtime = 1700000000;
const char kEtag[] = "\"v1\"";

class ConditionalDecisionTest : public ::testing::Test {
   protected:
    void SetUp() override {
        memset(&client_, 0, sizeof(client_));
        ASSERT_EQ(uvhttp_request_init(&request_, (uv_stream_t*)&client_), UVHTTP_OK);
    }
    void TearDown() override { uvhttp_request_cleanup(&request_); }

    void AddHeader(const char* name, const char* value) {
        ASSERT_EQ(uvhttp_request_add_header(&request_, name, value), UVHTTP_OK);
    }

    uvhttp_request_t request_;
    uv_tcp_t client_;
};

}  // namespace

TEST_F(ConditionalDecisionTest, EtagExactMatch) {
    AddHeader("If-None-Match", kEtag);
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, kEtag, kMtime), 1);
}

TEST_F(ConditionalDecisionTest, EtagListMatch) {
    AddHeader("If-None-Match", "\"zzz\", \"v1\"");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, kEtag, kMtime), 1);
}

TEST_F(ConditionalDecisionTest, WeakEtagMatchesStrong) {
    AddHeader("If-None-Match", "W/\"v1\"");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, kEtag, kMtime), 1);
}

TEST_F(ConditionalDecisionTest, EtagWildcard) {
    AddHeader("If-None-Match", "*");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, kEtag, kMtime), 1);
}

/* "*" matches any current representation, so it must not depend on the
 * representation having an ETag: the header's grammar is independent of the
 * validator we happen to send. It also tolerates optional whitespace. */
TEST_F(ConditionalDecisionTest, EtagWildcardWithoutEtag) {
    AddHeader("If-None-Match", "*");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, nullptr, kMtime), 1);
}

TEST_F(ConditionalDecisionTest, EtagWildcardToleratesWhitespace) {
    AddHeader("If-None-Match", " * ");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, kEtag, kMtime), 1);
}

TEST_F(ConditionalDecisionTest, EtagMismatch) {
    AddHeader("If-None-Match", "\"other\"");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, kEtag, kMtime), 0);
}

TEST_F(ConditionalDecisionTest, IfNoneMatchTakesPrecedenceOverIfModifiedSince) {
    AddHeader("If-None-Match", "\"other\"");
    AddHeader("If-Modified-Since", "Thu, 01 Jan 2099 00:00:00 GMT");
    /* INM is present and does not match: no 304 even though IMS would. */
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, kEtag, kMtime), 0);
}

TEST_F(ConditionalDecisionTest, IfModifiedSinceNotNewer) {
    AddHeader("If-Modified-Since", "Tue, 14 Nov 2023 22:13:20 GMT");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, nullptr, kMtime), 1);
}

TEST_F(ConditionalDecisionTest, IfModifiedSinceOlder) {
    AddHeader("If-Modified-Since", "Mon, 13 Nov 2023 22:13:20 GMT");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, nullptr, kMtime), 0);
}

TEST_F(ConditionalDecisionTest, IfModifiedSinceRfc850Format) {
    AddHeader("If-Modified-Since", "Tuesday, 14-Nov-23 22:13:20 GMT");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, nullptr, kMtime), 1);
}

TEST_F(ConditionalDecisionTest, IfModifiedSinceAsctimeFormat) {
    AddHeader("If-Modified-Since", "Tue Nov 14 22:13:20 2023");
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, nullptr, kMtime), 1);
}

/* Calendar fields out of range must be rejected: strptime accepts 00 for the
 * day and month and 25:61:61 for the time, and timegm then normalises them
 * into some other instant -- so a garbage date silently becomes a valid one
 * and can turn a 200 into a 304. */
TEST_F(ConditionalDecisionTest, ParseHttpDateRejectsOutOfRangeFields) {
    time_t t = 0;
    EXPECT_EQ(uvhttp_parse_http_date("Thu, 00 Jan 2099 00:00:00 GMT", &t), 0);
    EXPECT_EQ(uvhttp_parse_http_date("Thu, 31 Feb 2023 00:00:00 GMT", &t), 0);
    EXPECT_EQ(uvhttp_parse_http_date("Thu, 01 Jan 2099 25:61:61 GMT", &t), 0);
    EXPECT_EQ(uvhttp_parse_http_date("garbage", &t), 0);
    EXPECT_EQ(uvhttp_parse_http_date(nullptr, &t), 0);
}

TEST_F(ConditionalDecisionTest, ParseHttpDateAcceptsValidForms) {
    time_t t = 0;
    ASSERT_EQ(uvhttp_parse_http_date("Thu, 01 Jan 2099 00:00:00 GMT", &t), 1);
    time_t expect = 0;
    struct tm tm = {0};
    strptime("Thu, 01 Jan 2099 00:00:00 GMT", "%a, %d %b %Y %H:%M:%S GMT", &tm);
    expect = timegm(&tm);
    EXPECT_EQ(t, expect);
}

TEST_F(ConditionalDecisionTest, NullRequestIsNeverNotModified) {
    EXPECT_EQ(uvhttp_request_is_not_modified(nullptr, kEtag, kMtime), 0);
}

TEST_F(ConditionalDecisionTest, NoValidatorsIsNotModified) {
    EXPECT_EQ(uvhttp_request_is_not_modified(&request_, kEtag, kMtime), 0);
}

/* uvhttp_request_has_header_token: token-list headers (Connection, Upgrade)
 * legally repeat, so every occurrence must be scanned, and the match is a
 * whole token - a prefix or a different case of the value must not match. */
TEST_F(ConditionalDecisionTest, HasHeaderTokenScansEveryOccurrence) {
    AddHeader("Connection", "keep-alive");
    AddHeader("Connection", "Upgrade");
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, "Connection", "Upgrade"), 1)
        << "the second occurrence must be scanned, not just the first";
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, "Connection", "keep-alive"), 1);
}

TEST_F(ConditionalDecisionTest, HasHeaderTokenMatchesWholeTokensOnly) {
    AddHeader("Connection", "keep-alive, close");
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, "Connection", "close"), 1);
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, "Connection", "clos"), 0)
        << "a prefix of a token is not a token";
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, "Connection", "keep"), 0);
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, "Connection", "CLOSE"), 1)
        << "tokens compare case-insensitively";
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, "Upgrade", "close"), 0)
        << "another header of the same value must not match";
    EXPECT_EQ(uvhttp_request_has_header_token(nullptr, "Connection", "close"), 0);
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, nullptr, "close"), 0);
    EXPECT_EQ(uvhttp_request_has_header_token(&request_, "Connection", ""), 0);
}

/* ---- Wire test for uvhttp_respond_not_modified ---- */

namespace {

static int ConditionalHandler(uvhttp_request_t* req, uvhttp_response_t* res) {
    if (uvhttp_request_is_not_modified(req, kEtag, kMtime)) {
        return (int)uvhttp_respond_not_modified(res, kEtag, kMtime);
    }
    return uvhttp_respond(res, 200, "text/plain", "body", 4);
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

class ConditionalWireTest : public ::testing::Test {
   protected:
    void SetUp() override {
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/cond", ConditionalHandler),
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

    std::string RoundTrip(const char* extra_headers) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            return "";
        }
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port_);
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            close(fd);
            return "";
        }
        std::string req = "GET /cond HTTP/1.1\r\nHost: x\r\n";
        req += extra_headers;
        req += "\r\n";
        send(fd, req.data(), req.size(), 0);

        std::string out;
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
                break;
            }
            out.append(buf, (size_t)n);
            if (out.find("\r\n\r\n") != std::string::npos &&
                out.find("body") != std::string::npos) {
                break;
            }
        }
        close(fd);
        return out;
    }

    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

}  // namespace

TEST_F(ConditionalWireTest, NotModifiedSends304WithValidators) {
    std::string raw = RoundTrip("If-None-Match: \"v1\"\r\n");
    EXPECT_NE(raw.find("HTTP/1.1 304"), std::string::npos) << raw;
    EXPECT_NE(raw.find("ETag: \"v1\""), std::string::npos) << raw;
    EXPECT_NE(raw.find("Last-Modified: "), std::string::npos) << raw;
    /* No body on a 304. */
    size_t hdr_end = raw.find("\r\n\r\n");
    ASSERT_NE(hdr_end, std::string::npos);
    EXPECT_EQ(raw.size(), hdr_end + 4) << raw;
}

TEST_F(ConditionalWireTest, FreshRequestGets200Body) {
    std::string raw = RoundTrip("");
    EXPECT_NE(raw.find("HTTP/1.1 200"), std::string::npos) << raw;
    EXPECT_NE(raw.find("body"), std::string::npos) << raw;
}
