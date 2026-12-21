/*
 * TLS SNI: a client requesting a hostname gets that hostname's certificate;
 * unknown or absent names get the default one.
 *
 * A real handshake is run in-process over a socketpair: server side is the
 * uvhttp TLS context, client side is a plain mbedtls client. Both sides are
 * non-blocking and are advanced alternately, so no threads are needed.
 */

#include "uvhttp_features.h"

#if UVHTTP_FEATURE_TLS

#    include <gtest/gtest.h>

#    include "uvhttp_allocator.h"
#    include "uvhttp_error.h"
#    include "uvhttp_tls.h"

#    include "test_cert_path.h"

#    include <errno.h>
#    include <fcntl.h>
#    include <mbedtls/net_sockets.h>
#    include <mbedtls/ssl.h>
#    include <netinet/in.h>
#    include <string.h>
#    include <sys/socket.h>
#    include <unistd.h>

namespace {

std::string CertDir() {
    return uvhttp_test_cert_dir();
}

int SockSend(void* ctx, const unsigned char* buf, size_t len) {
    int fd = *(int*)ctx;
    ssize_t n = send(fd, buf, len, 0);
    if (n < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK)
                   ? MBEDTLS_ERR_SSL_WANT_WRITE
                   : MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return (int)n;
}

int SockRecv(void* ctx, unsigned char* buf, size_t len) {
    int fd = *(int*)ctx;
    ssize_t n = recv(fd, buf, len, 0);
    if (n < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK)
                   ? MBEDTLS_ERR_SSL_WANT_READ
                   : MBEDTLS_ERR_NET_RECV_FAILED;
    }
    if (n == 0) {
        return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    }
    return (int)n;
}

class TlsSniTest : public ::testing::Test {
   protected:
    void SetUp() override {
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, fds_), 0);
        for (int fd : fds_) {
            int flags = fcntl(fd, F_GETFL, 0);
            fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }

        ASSERT_EQ(uvhttp_tls_context_new(&ctx_), UVHTTP_OK);
        std::string dir = CertDir();
        ASSERT_EQ(uvhttp_tls_context_load_cert_chain(ctx_,
                                                    (dir + "server.crt").c_str()),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_tls_context_load_private_key(ctx_,
                                                     (dir + "server.key").c_str()),
                  UVHTTP_OK);

        mbedtls_ssl_init(&client_);
        mbedtls_ssl_config_init(&client_conf_);
        mbedtls_x509_crt_init(&ca_);
        ASSERT_EQ(mbedtls_x509_crt_parse_file(&ca_, (dir + "ca.crt").c_str()), 0);
        ASSERT_EQ(mbedtls_ssl_config_defaults(&client_conf_,
                                              MBEDTLS_SSL_IS_CLIENT,
                                              MBEDTLS_SSL_TRANSPORT_STREAM,
                                              MBEDTLS_SSL_PRESET_DEFAULT),
                  0);
        /* The test inspects the presented certificate itself; strict hostname
         * verification would reject the default certificate for the
         * unknown-host case, which is exactly the case under test. */
        mbedtls_ssl_conf_authmode(&client_conf_, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_ca_chain(&client_conf_, &ca_, nullptr);
        mbedtls_ssl_conf_rng(&client_conf_, [](void*, unsigned char* out,
                                              size_t len) {
            for (size_t i = 0; i < len; ++i) out[i] = (unsigned char)(i * 7 + 3);
            return 0;
        }, nullptr);
        ASSERT_EQ(mbedtls_ssl_setup(&client_, &client_conf_), 0);
    }

    void TearDown() override {
        mbedtls_ssl_free(&client_);
        mbedtls_ssl_config_free(&client_conf_);
        mbedtls_x509_crt_free(&ca_);
        if (ctx_) {
            uvhttp_tls_context_free(ctx_);
            ctx_ = nullptr;
        }
        close(fds_[0]);
        close(fds_[1]);
    }

    /* Runs one handshake with the client announcing @p hostname (NULL = no
     * SNI) and returns the subject of the certificate the server presented. */
    std::string Handshake(const char* hostname, bool use_setup_ssl = false) {
        mbedtls_ssl_context* server_ssl = uvhttp_tls_create_ssl(ctx_);
        if (!server_ssl) {
            return "";
        }
        if (use_setup_ssl) {
            EXPECT_EQ(uvhttp_tls_setup_ssl(server_ssl, &fds_[0]), UVHTTP_OK);
        } else {
            mbedtls_ssl_set_bio(server_ssl, &fds_[0], SockSend, SockRecv,
                                nullptr);
        }
        mbedtls_ssl_set_bio(&client_, &fds_[1], SockSend, SockRecv, nullptr);
        if (hostname) {
            mbedtls_ssl_set_hostname(&client_, hostname);
        }

        int s_ret = MBEDTLS_ERR_SSL_WANT_READ;
        int c_ret = MBEDTLS_ERR_SSL_WANT_READ;
        for (int i = 0; i < 1000 && (s_ret != 0 || c_ret != 0); ++i) {
            if (s_ret != 0) {
                s_ret = mbedtls_ssl_handshake(server_ssl);
            }
            if (c_ret != 0) {
                c_ret = mbedtls_ssl_handshake(&client_);
            }
        }
        char err[256];
        mbedtls_strerror(s_ret, err, sizeof(err));
        EXPECT_EQ(s_ret, 0) << "server: " << err;
        mbedtls_strerror(c_ret, err, sizeof(err));
        EXPECT_EQ(c_ret, 0) << "client: " << err;
        if (c_ret != 0) {
            uint32_t vr = mbedtls_ssl_get_verify_result(&client_);
            char vbuf[256];
            mbedtls_x509_crt_verify_info(vbuf, sizeof(vbuf), "", vr);
            fprintf(stderr, "verify: %s\n", vbuf);
        }

        std::string subject;
        const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&client_);
        if (peer) {
            char buf[512] = {0};
            /* Returns the subject string's length (0 = nothing written). */
            if (uvhttp_tls_get_cert_subject((mbedtls_x509_crt*)peer, buf,
                                           sizeof(buf)) > 0) {
                subject = buf;
            }
        }
        mbedtls_ssl_free(server_ssl);
        uvhttp_free(server_ssl);
        mbedtls_ssl_session_reset(&client_);
        return subject;
    }

    int fds_[2] = {-1, -1};
    uvhttp_tls_context_t* ctx_ = nullptr;
    mbedtls_ssl_context client_{};
    mbedtls_ssl_config client_conf_{};
    mbedtls_x509_crt ca_{};
};

}  // namespace

TEST_F(TlsSniTest, SelectsCertificateByHostname) {
    std::string dir = CertDir();
    ASSERT_EQ(uvhttp_tls_context_add_certificate(
                  ctx_, "second.example", (dir + "server2.crt").c_str(),
                  (dir + "server2.key").c_str()),
              UVHTTP_OK);
    std::string subject = Handshake("second.example");
    EXPECT_NE(subject.find("second.example"), std::string::npos) << subject;
}

TEST_F(TlsSniTest, UnknownHostnameGetsDefaultCertificate) {
    std::string dir = CertDir();
    ASSERT_EQ(uvhttp_tls_context_add_certificate(
                  ctx_, "second.example", (dir + "server2.crt").c_str(),
                  (dir + "server2.key").c_str()),
              UVHTTP_OK);
    std::string subject = Handshake("other.example");
    EXPECT_NE(subject.find("localhost"), std::string::npos) << subject;
    EXPECT_EQ(subject.find("second.example"), std::string::npos) << subject;
}

TEST_F(TlsSniTest, HostnameMatchIsCaseInsensitive) {
    std::string dir = CertDir();
    ASSERT_EQ(uvhttp_tls_context_add_certificate(
                  ctx_, "Second.Example", (dir + "server2.crt").c_str(),
                  (dir + "server2.key").c_str()),
              UVHTTP_OK);
    std::string subject = Handshake("second.example");
    EXPECT_NE(subject.find("second.example"), std::string::npos) << subject;
}

/* uvhttp_tls_setup_ssl is the public way to attach a socket to an SSL
 * context; it installs the library's own BIO callbacks. Driving a real
 * handshake through it keeps that API and its send/recv wrappers alive. */
TEST_F(TlsSniTest, SetupSslDrivesHandshakeOverFd) {
    std::string subject = Handshake(nullptr, true);
    EXPECT_NE(subject.find("localhost"), std::string::npos) << subject;
}

TEST_F(TlsSniTest, AddCertificateValidatesInput) {
    std::string dir = CertDir();
    EXPECT_EQ(uvhttp_tls_context_add_certificate(
                  nullptr, "a.example", (dir + "server2.crt").c_str(),
                  (dir + "server2.key").c_str()),
              UVHTTP_ERROR_TLS_INVALID_PARAM);
    EXPECT_EQ(uvhttp_tls_context_add_certificate(
                  ctx_, "", (dir + "server2.crt").c_str(),
                  (dir + "server2.key").c_str()),
              UVHTTP_ERROR_TLS_INVALID_PARAM);
    EXPECT_EQ(uvhttp_tls_context_add_certificate(
                  ctx_, "a.example", "/nonexistent.crt", "/nonexistent.key"),
              UVHTTP_ERROR_TLS_CERT);
}

TEST_F(TlsSniTest, TableFullIsReported) {
    std::string dir = CertDir();
    for (int i = 0; i < 8; ++i) {
        std::string host = "h" + std::to_string(i) + ".example";
        ASSERT_EQ(uvhttp_tls_context_add_certificate(
                      ctx_, host.c_str(), (dir + "server2.crt").c_str(),
                      (dir + "server2.key").c_str()),
                  UVHTTP_OK);
    }
    EXPECT_EQ(uvhttp_tls_context_add_certificate(
                  ctx_, "overflow.example",
                  (dir + "server2.crt").c_str(),
                  (dir + "server2.key").c_str()),
              UVHTTP_ERROR_TLS_CONTEXT);
    /* Replacing an existing hostname still works when full. */
    EXPECT_EQ(uvhttp_tls_context_add_certificate(
                  ctx_, "h0.example", (dir + "server2.crt").c_str(),
                  (dir + "server2.key").c_str()),
              UVHTTP_OK);
}

#endif /* UVHTTP_FEATURE_TLS */
