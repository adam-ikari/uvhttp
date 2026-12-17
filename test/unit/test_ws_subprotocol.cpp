/*
 * WebSocket subprotocol negotiation (RFC 6455 §4.2.2): the server echoes a
 * selected Sec-WebSocket-Protocol only when the client offered it, and token
 * comparison is exact (case-sensitive).
 */

#include "uvhttp_features.h"

#if UVHTTP_FEATURE_WEBSOCKET

#    include <gtest/gtest.h>

#    include "uvhttp_allocator.h"
#    include "uvhttp_error.h"
#    include "uvhttp_server.h"

#    include <arpa/inet.h>
#    include <netinet/in.h>
#    include <poll.h>
#    include <string.h>
#    include <sys/socket.h>
#    include <unistd.h>
#    include <uv.h>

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

class WsSubprotocolTest : public ::testing::Test {
   protected:
    void SetUp() override {
        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_ws_handler_t handler;
        memset(&handler, 0, sizeof(handler));
        ASSERT_EQ(uvhttp_server_register_ws_handler(server_, "/ws", &handler),
                  UVHTTP_OK);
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

    std::string Handshake(const char* offered) {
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
        std::string req =
            "GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Version: 13\r\n";
        if (offered) {
            req += std::string("Sec-WebSocket-Protocol: ") + offered + "\r\n";
        }
        req += "\r\n";
        send(fd, req.data(), req.size(), 0);

        std::string out;
        char buf[4096];
        for (int i = 0; i < 200 && out.find("\r\n\r\n") == std::string::npos;
             ++i) {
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
        }
        close(fd);
        return out;
    }

    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

}  // namespace

TEST_F(WsSubprotocolTest, EchoesOfferedSubprotocol) {
    ASSERT_EQ(uvhttp_server_set_ws_subprotocol(server_, "chat"), UVHTTP_OK);
    std::string raw = Handshake("chat, superchat");
    EXPECT_NE(raw.find("101"), std::string::npos) << raw;
    EXPECT_NE(raw.find("Sec-WebSocket-Protocol: chat"), std::string::npos)
        << raw;
}

TEST_F(WsSubprotocolTest, DoesNotEchoUnrequestedSubprotocol) {
    ASSERT_EQ(uvhttp_server_set_ws_subprotocol(server_, "other"), UVHTTP_OK);
    std::string raw = Handshake("chat");
    EXPECT_NE(raw.find("101"), std::string::npos) << raw;
    EXPECT_EQ(raw.find("Sec-WebSocket-Protocol"), std::string::npos) << raw;
}

TEST_F(WsSubprotocolTest, NoSelectionNoHeader) {
    std::string raw = Handshake("chat");
    EXPECT_NE(raw.find("101"), std::string::npos) << raw;
    EXPECT_EQ(raw.find("Sec-WebSocket-Protocol"), std::string::npos) << raw;
}

TEST_F(WsSubprotocolTest, ComparisonIsCaseSensitive) {
    ASSERT_EQ(uvhttp_server_set_ws_subprotocol(server_, "Chat"), UVHTTP_OK);
    std::string raw = Handshake("chat");
    EXPECT_EQ(raw.find("Sec-WebSocket-Protocol"), std::string::npos) << raw;
}

TEST_F(WsSubprotocolTest, SetterValidatesInput) {
    EXPECT_EQ(uvhttp_server_set_ws_subprotocol(nullptr, "chat"),
              UVHTTP_ERROR_INVALID_PARAM);
}

/* The offer is a comma-separated list matched token by token: a prefix of a
 * longer offered token must not match, and surrounding whitespace is not
 * part of the token. */
TEST_F(WsSubprotocolTest, OfferedLongerTokenDoesNotMatch) {
    ASSERT_EQ(uvhttp_server_set_ws_subprotocol(server_, "chat"), UVHTTP_OK);
    std::string raw = Handshake("chatx");
    EXPECT_NE(raw.find("101"), std::string::npos) << raw;
    EXPECT_EQ(raw.find("Sec-WebSocket-Protocol"), std::string::npos) << raw;
}

TEST_F(WsSubprotocolTest, OfferedTokenWithWhitespaceStillMatches) {
    ASSERT_EQ(uvhttp_server_set_ws_subprotocol(server_, "chat"), UVHTTP_OK);
    std::string raw = Handshake("  a ,\tchat  , b");
    EXPECT_NE(raw.find("101"), std::string::npos) << raw;
    EXPECT_NE(raw.find("Sec-WebSocket-Protocol: chat"), std::string::npos)
        << raw;
}

#endif /* UVHTTP_FEATURE_WEBSOCKET */
