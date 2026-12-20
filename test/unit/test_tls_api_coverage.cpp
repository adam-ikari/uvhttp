/*
 * UVHTTP TLS API 覆盖率测试
 *
 * 测试 uvhttp_tls.c 的核心 API
 */

#include "test_cert_path.h"

#include <gtest/gtest.h>

#if UVHTTP_FEATURE_TLS
#    include <mbedtls/ctr_drbg.h>
#    include <mbedtls/entropy.h>
#endif

extern "C" {
#include "uvhttp_allocator.h"
#include "uvhttp_context.h"
#include "uvhttp_tls.h"

#include "uv.h"
}

/* ========== 测试 TLS 模块初始化和清理 ========== */

TEST(UvhttpTlsApiCoverageTest, TlsInitNullContext) {
    uvhttp_error_t result = uvhttp_tls_init(nullptr);

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, TlsInitValid) {
    uv_loop_t loop;
    ASSERT_EQ(uv_loop_init(&loop), 0);

    uvhttp_context_t* context = nullptr;
    uvhttp_error_t result = uvhttp_context_create(&loop, &context);

    if (result == UVHTTP_OK && context) {
        result = uvhttp_tls_init(context);

        /* 不强制检查结果 */

        uvhttp_tls_cleanup(context);
        /* uvhttp_tls_cleanup 仅释放 mbedTLS 内部状态，但不释放
         * uvhttp_context_init_tls 通过 uvhttp_alloc 分配的 entropy/drbg
         * 内存，且会把 tls_initialized 置 0，导致 uvhttp_context_destroy
         * 内的 cleanup 成为空操作而泄漏。这里显式释放分配以匹配初始化。 */
#if UVHTTP_FEATURE_TLS
        uvhttp_free(context->tls_entropy);
        context->tls_entropy = nullptr;
        uvhttp_free(context->tls_drbg);
        context->tls_drbg = nullptr;
#endif
        uvhttp_context_destroy(context);
    }

    uv_loop_close(&loop);
}

/* ========== 测试 TLS 上下文创建和释放 ========== */

TEST(UvhttpTlsApiCoverageTest, TlsContextNewNullContext) {
    uvhttp_error_t result = uvhttp_tls_context_new(nullptr);

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, TlsContextNewValid) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_tls_context_new(&ctx);

    EXPECT_EQ(result, UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);

    uvhttp_tls_context_free(ctx);
}

TEST(UvhttpTlsApiCoverageTest, TlsContextFreeNull) {
    /* 释放 nullptr 应该安全 */
    uvhttp_tls_context_free(nullptr);
}

/* ========== 测试加载证书链 ========== */

TEST(UvhttpTlsApiCoverageTest, LoadCertChainNullContext) {
    uvhttp_error_t result =
        uvhttp_tls_context_load_cert_chain(nullptr, "cert.pem");

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, LoadCertChainNullPath) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result =
            uvhttp_tls_context_load_cert_chain(ctx, nullptr);

        EXPECT_NE(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

TEST(UvhttpTlsApiCoverageTest, LoadCertChainEmptyPath) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_load_cert_chain(ctx, "");

        EXPECT_NE(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

TEST(UvhttpTlsApiCoverageTest, LoadCertChainNonExistentFile) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result =
            uvhttp_tls_context_load_cert_chain(ctx, "/nonexistent/cert.pem");

        EXPECT_NE(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试加载私钥 ========== */

TEST(UvhttpTlsApiCoverageTest, LoadPrivateKeyNullContext) {
    uvhttp_error_t result =
        uvhttp_tls_context_load_private_key(nullptr, "key.pem");

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, LoadPrivateKeyNullPath) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result =
            uvhttp_tls_context_load_private_key(ctx, nullptr);

        EXPECT_NE(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

TEST(UvhttpTlsApiCoverageTest, LoadPrivateKeyEmptyPath) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_load_private_key(ctx, "");

        EXPECT_NE(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试加载 CA 文件 ========== */

TEST(UvhttpTlsApiCoverageTest, LoadCaFileNullContext) {
    uvhttp_error_t result = uvhttp_tls_context_load_ca_file(nullptr, "ca.pem");

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, LoadCaFileNullPath) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_load_ca_file(ctx, nullptr);

        EXPECT_NE(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

TEST(UvhttpTlsApiCoverageTest, LoadCaFileEmptyPath) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_load_ca_file(ctx, "");

        EXPECT_NE(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试启用客户端认证 ========== */

TEST(UvhttpTlsApiCoverageTest, EnableClientAuthNullContext) {
    uvhttp_error_t result = uvhttp_tls_context_enable_client_auth(nullptr, 1);

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, EnableClientAuthValid) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_enable_client_auth(ctx, 1);

        /* 不强制检查结果 */

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试设置验证深度 ========== */

TEST(UvhttpTlsApiCoverageTest, SetVerifyDepthNullContext) {
    uvhttp_error_t result = uvhttp_tls_context_set_verify_depth(nullptr, 5);

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, SetVerifyDepthValid) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_set_verify_depth(ctx, 5);

        /* mbedTLS 3.6 没有链深度旋钮：必须明说，而不是返回 OK 却什么也不做 */
        EXPECT_EQ(result, UVHTTP_ERROR_NOT_SUPPORTED);

        uvhttp_tls_context_free(ctx);
    }
}

TEST(UvhttpTlsApiCoverageTest, SetVerifyDepthZero) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_set_verify_depth(ctx, 0);

        /* 0 表示保留默认，是真正的 no-op */
        EXPECT_EQ(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

TEST(UvhttpTlsApiCoverageTest, SetVerifyDepthNegative) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_set_verify_depth(ctx, -1);

        EXPECT_EQ(result, UVHTTP_ERROR_TLS_INVALID_PARAM);

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试设置密码套件 ========== */

TEST(UvhttpTlsApiCoverageTest, SetCipherSuitesNullContext) {
    int cipher_suites[] = {0};
    uvhttp_error_t result =
        uvhttp_tls_context_set_cipher_suites(nullptr, cipher_suites);

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, SetCipherSuitesNullCipher) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result =
            uvhttp_tls_context_set_cipher_suites(ctx, nullptr);

        EXPECT_NE(result, UVHTTP_OK);

        uvhttp_tls_context_free(ctx);
    }
}

TEST(UvhttpTlsApiCoverageTest, SetCipherSuitesEmptyCipher) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        int cipher_suites[] = {0};
        uvhttp_error_t result =
            uvhttp_tls_context_set_cipher_suites(ctx, cipher_suites);

        /* 不强制检查结果 */

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试启用会话票据 ========== */

TEST(UvhttpTlsApiCoverageTest, EnableSessionTicketsNullContext) {
    uvhttp_error_t result =
        uvhttp_tls_context_enable_session_tickets(nullptr, 1);

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, EnableSessionTicketsValid) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result =
            uvhttp_tls_context_enable_session_tickets(ctx, 1);

        /* 不强制检查结果 */

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试设置会话缓存 ========== */

TEST(UvhttpTlsApiCoverageTest, SetSessionCacheNullContext) {
    uvhttp_error_t result = uvhttp_tls_context_set_session_cache(nullptr, 1);

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, SetSessionCacheValid) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_set_session_cache(ctx, 1);

        /* 不强制检查结果 */

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试启用 TLS 1.3 ========== */

TEST(UvhttpTlsApiCoverageTest, TicketKeyApisReportNotSupported) {
    uvhttp_tls_context_t* ctx = nullptr;
    ASSERT_EQ(uvhttp_tls_context_new(&ctx), UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);

    const unsigned char key[16] = {0};
    EXPECT_EQ(uvhttp_tls_context_set_ticket_key(ctx, key, sizeof(key)),
              UVHTTP_ERROR_NOT_SUPPORTED)
        << "a key that is never applied must not report success";
    EXPECT_EQ(uvhttp_tls_context_rotate_ticket_key(ctx),
              UVHTTP_ERROR_NOT_SUPPORTED);

    /* The lifetime setter is real (session cache timeout), so it stays OK. */
    EXPECT_EQ(uvhttp_tls_context_set_ticket_lifetime(ctx, 3600), UVHTTP_OK);

    uvhttp_tls_context_free(ctx);
}

TEST(UvhttpTlsApiCoverageTest, EnableTls13NullContext) {
    uvhttp_error_t result = uvhttp_tls_context_enable_tls13(nullptr, 1);

    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpTlsApiCoverageTest, EnableTls13Valid) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        uvhttp_error_t result = uvhttp_tls_context_enable_tls13(ctx, 1);

        /* 不强制检查结果 */

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试创建 SSL ========== */

TEST(UvhttpTlsApiCoverageTest, CreateSslNullContext) {
    mbedtls_ssl_context* ssl = uvhttp_tls_create_ssl(nullptr);

    EXPECT_EQ(ssl, nullptr);
}

TEST(UvhttpTlsApiCoverageTest, CreateSslValid) {
    uvhttp_tls_context_t* ctx = nullptr;
    uvhttp_tls_context_new(&ctx);

    if (ctx) {
        mbedtls_ssl_context* ssl = uvhttp_tls_create_ssl(ctx);

        EXPECT_NE(ssl, nullptr);

        if (ssl) {
            mbedtls_ssl_free(ssl);
            uvhttp_free(ssl);
        }

        uvhttp_tls_context_free(ctx);
    }
}

/* ========== 测试获取错误字符串 ========== */

TEST(UvhttpTlsApiCoverageTest, GetErrorStringNullBuf) {
    uvhttp_tls_get_error_string(0, nullptr, 100);

    /* 应该安全 */
}

TEST(UvhttpTlsApiCoverageTest, GetErrorStringZeroSize) {
    char buf[100];
    uvhttp_tls_get_error_string(0, buf, 0);

    /* 应该安全 */
}

TEST(UvhttpTlsApiCoverageTest, GetErrorStringValid) {
    char buf[100];
    uvhttp_tls_get_error_string(0, buf, sizeof(buf));

    /* 应该安全 */
}

/* ========== 测试打印错误 ========== */

TEST(UvhttpTlsApiCoverageTest, PrintError) {
    uvhttp_tls_print_error(0);

    /* 应该安全 */
}

/* ========== 测试证书验证函数 ========== */

TEST(UvhttpTlsApiCoverageTest, VerifyPeerCertNull) {
    int result = uvhttp_tls_verify_peer_cert(nullptr);
    EXPECT_EQ(result, 0);
}

TEST(UvhttpTlsApiCoverageTest, VerifyHostnameNullCert) {
    int result = uvhttp_tls_verify_hostname(nullptr, "example.com");
    EXPECT_EQ(result, 0);
}

TEST(UvhttpTlsApiCoverageTest, VerifyHostnameNullHostname) {
    mbedtls_x509_crt cert;
    mbedtls_x509_crt_init(&cert);
    int result = uvhttp_tls_verify_hostname(&cert, nullptr);
    EXPECT_EQ(result, 0);
    mbedtls_x509_crt_free(&cert);
}

TEST(UvhttpTlsApiCoverageTest, CheckCertValidityNull) {
    int result = uvhttp_tls_check_cert_validity(nullptr);
    EXPECT_EQ(result, 0);
}

TEST(UvhttpTlsApiCoverageTest, CheckCertValidityValid) {
    /* ctest 的工作目录是 build/，相对路径 "test/certs/server.crt" 不可达，
     * parse_file 会失败；原先用 if (ret == 0) 包裹使整个断言被跳过，
     * 测试永远绿但零验证。此处改用 GTEST_SKIP 显式标记未执行，
     * 真实证书的行为覆盖见 test_tls_cert_verify.cpp。 */
    mbedtls_x509_crt cert;
    mbedtls_x509_crt_init(&cert);
    int ret = mbedtls_x509_crt_parse_file(&cert, "test/certs/server.crt");
    mbedtls_x509_crt_free(&cert);
    if (ret != 0) {
        GTEST_SKIP() << "test/certs/server.crt 相对当前工作目录不可达";
    }
}

TEST(UvhttpTlsApiCoverageTest, GetPeerCertNull) {
    mbedtls_x509_crt* result = uvhttp_tls_get_peer_cert(nullptr);
    EXPECT_EQ(result, nullptr);
}

TEST(UvhttpTlsApiCoverageTest, GetCertSubjectNull) {
    char buf[256];
    int result = uvhttp_tls_get_cert_subject(nullptr, buf, sizeof(buf));
    EXPECT_EQ(result, 0);
}

TEST(UvhttpTlsApiCoverageTest, GetCertSubjectNullBuf) {
    mbedtls_x509_crt cert;
    mbedtls_x509_crt_init(&cert);
    int result = uvhttp_tls_get_cert_subject(&cert, nullptr, 100);
    EXPECT_EQ(result, 0);
    mbedtls_x509_crt_free(&cert);
}

TEST(UvhttpTlsApiCoverageTest, GetCertSubjectValid) {
    mbedtls_x509_crt cert;
    mbedtls_x509_crt_init(&cert);
    std::string path = uvhttp_test_cert_path("server.crt");
    ASSERT_EQ(mbedtls_x509_crt_parse_file(&cert, path.c_str()), 0)
        << "无法解析 " << path;
    char buf[256];
    int result = uvhttp_tls_get_cert_subject(&cert, buf, sizeof(buf));
    EXPECT_GT(result, 0);
    mbedtls_x509_crt_free(&cert);
}

TEST(UvhttpTlsApiCoverageTest, GetCertIssuerNull) {
    char buf[256];
    int result = uvhttp_tls_get_cert_issuer(nullptr, buf, sizeof(buf));
    EXPECT_EQ(result, 0);
}

TEST(UvhttpTlsApiCoverageTest, GetCertIssuerValid) {
    mbedtls_x509_crt cert;
    mbedtls_x509_crt_init(&cert);
    std::string path = uvhttp_test_cert_path("server.crt");
    ASSERT_EQ(mbedtls_x509_crt_parse_file(&cert, path.c_str()), 0)
        << "无法解析 " << path;
    char buf[256];
    int result = uvhttp_tls_get_cert_issuer(&cert, buf, sizeof(buf));
    EXPECT_GT(result, 0);
    mbedtls_x509_crt_free(&cert);
}

TEST(UvhttpTlsApiCoverageTest, GetCertSerialNull) {
    char buf[256];
    int result = uvhttp_tls_get_cert_serial(nullptr, buf, sizeof(buf));
    EXPECT_EQ(result, 0);
}

TEST(UvhttpTlsApiCoverageTest, GetCertSerialValid) {
    mbedtls_x509_crt cert;
    mbedtls_x509_crt_init(&cert);
    std::string path = uvhttp_test_cert_path("server.crt");
    ASSERT_EQ(mbedtls_x509_crt_parse_file(&cert, path.c_str()), 0)
        << "无法解析 " << path;
    char buf[256];
    int result = uvhttp_tls_get_cert_serial(&cert, buf, sizeof(buf));
    EXPECT_GT(result, 0);
    mbedtls_x509_crt_free(&cert);
}
/* ========== SNI 证书表的容量与替换 ========== */

TEST(UvhttpTlsApiCoverageTest, AddCertificateFillsTableAndRejectsNinth) {
    const std::string cert = uvhttp_test_cert_path("server2.crt");
    const std::string key = uvhttp_test_cert_path("server2.key");

    uvhttp_tls_context_t* ctx = nullptr;
    ASSERT_EQ(uvhttp_tls_context_new(&ctx), UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);

    for (int i = 0; i < 8; ++i) {
        std::string host = "host" + std::to_string(i) + ".example";
        EXPECT_EQ(uvhttp_tls_context_add_certificate(ctx, host.c_str(),
                                                     cert.c_str(), key.c_str()),
                  UVHTTP_OK)
            << host;
    }

    /* The ninth distinct hostname does not fit, and the API says so instead
     * of silently dropping or overwriting an entry. */
    EXPECT_EQ(uvhttp_tls_context_add_certificate(ctx, "overflow.example",
                                                 cert.c_str(), key.c_str()),
              UVHTTP_ERROR_TLS_CONTEXT);

    /* Replacing an existing hostname still works while the table is full. */
    EXPECT_EQ(uvhttp_tls_context_add_certificate(ctx, "host0.example",
                                                 cert.c_str(), key.c_str()),
              UVHTTP_OK);

    /* Invalid hostnames are rejected before the table is touched. */
    EXPECT_EQ(
        uvhttp_tls_context_add_certificate(ctx, "", cert.c_str(), key.c_str()),
        UVHTTP_ERROR_TLS_INVALID_PARAM);
    std::string too_long(300, 'a');
    EXPECT_EQ(uvhttp_tls_context_add_certificate(ctx, too_long.c_str(),
                                                 cert.c_str(), key.c_str()),
              UVHTTP_ERROR_TLS_INVALID_PARAM);

    uvhttp_tls_context_free(ctx);
}

/* A replace that fails to parse must leave the existing entry working: the
 * old certificate is only released after the new pair parsed successfully. */
TEST(UvhttpTlsApiCoverageTest, FailedReplaceKeepsExistingCertificate) {
    const std::string cert = uvhttp_test_cert_path("server2.crt");
    const std::string key = uvhttp_test_cert_path("server2.key");

    uvhttp_tls_context_t* ctx = nullptr;
    ASSERT_EQ(uvhttp_tls_context_new(&ctx), UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);
    for (int i = 0; i < 8; ++i) {
        std::string host = "host" + std::to_string(i) + ".example";
        ASSERT_EQ(uvhttp_tls_context_add_certificate(ctx, host.c_str(),
                                                     cert.c_str(), key.c_str()),
                  UVHTTP_OK);
    }

    EXPECT_EQ(uvhttp_tls_context_add_certificate(
                  ctx, "host0.example", "/nonexistent.crt", key.c_str()),
              UVHTTP_ERROR_TLS_CERT);

    /* host0 still owns its slot: a ninth distinct hostname cannot fit. */
    EXPECT_EQ(uvhttp_tls_context_add_certificate(ctx, "overflow.example",
                                                 cert.c_str(), key.c_str()),
              UVHTTP_ERROR_TLS_CONTEXT);

    /* And it can still be replaced with valid files. */
    EXPECT_EQ(uvhttp_tls_context_add_certificate(ctx, "host0.example",
                                                 cert.c_str(), key.c_str()),
              UVHTTP_OK);

    uvhttp_tls_context_free(ctx);
}

/* An empty or all-whitespace list must be rejected: installing it would
 * disable every ciphersuite. Unknown names are rejected too; a known one is
 * accepted. */
TEST(UvhttpTlsApiCoverageTest, SetTls13CipherSuitesRejectsEmptyList) {
    uvhttp_tls_context_t* ctx = nullptr;
    ASSERT_EQ(uvhttp_tls_context_new(&ctx), UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);

    EXPECT_EQ(uvhttp_tls_context_set_tls13_cipher_suites(ctx, ""),
              UVHTTP_ERROR_TLS_INVALID_PARAM);
    EXPECT_EQ(uvhttp_tls_context_set_tls13_cipher_suites(ctx, " , "),
              UVHTTP_ERROR_TLS_INVALID_PARAM);
    EXPECT_EQ(uvhttp_tls_context_set_tls13_cipher_suites(ctx, "NO_SUCH_SUITE"),
              UVHTTP_ERROR_TLS_INVALID_PARAM);

    const int* known = mbedtls_ssl_list_ciphersuites();
    ASSERT_NE(known[0], 0);
    const char* name = mbedtls_ssl_get_ciphersuite_name(known[0]);
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(uvhttp_tls_context_set_tls13_cipher_suites(ctx, name), UVHTTP_OK);

    uvhttp_tls_context_free(ctx);
}
