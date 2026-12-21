/* uvhttp_tls.c NULL参数覆盖率测试 */

#include "uvhttp_context.h"
#include "uvhttp_tls.h"

#include <gtest/gtest.h>
#include <mbedtls/ssl.h>

/* 测试TLS初始化 */
TEST(UvhttpTlsNullCoverageTest, TlsInit) {
    uvhttp_context_t* context = NULL;
    uvhttp_error_t result = uvhttp_context_create(uv_default_loop(), &context);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(context, nullptr);

    uvhttp_error_t err = uvhttp_tls_init(context);
    EXPECT_TRUE(err == UVHTTP_OK || err == UVHTTP_ERROR_TLS_INIT);

    uvhttp_context_destroy(context);
}

/* 测试TLS上下文创建 */
TEST(UvhttpTlsNullCoverageTest, TlsContextNew) {
    uvhttp_tls_context_t* ctx = NULL;
    uvhttp_error_t result = uvhttp_tls_context_new(&ctx);
    /* 即使没有初始化，也可能返回NULL或创建失败 */
    if (result == UVHTTP_OK && ctx) {
        uvhttp_tls_context_free(ctx);
    }
}

/* 测试TLS上下文释放NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextFreeNull) {
    uvhttp_tls_context_free(NULL);
}

/* 测试加载证书链NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextLoadCertChainNull) {
    uvhttp_error_t err = uvhttp_tls_context_load_cert_chain(NULL, NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试加载私钥NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextLoadPrivateKeyNull) {
    uvhttp_error_t err = uvhttp_tls_context_load_private_key(NULL, NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试加载CA文件NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextLoadCaFileNull) {
    uvhttp_error_t err = uvhttp_tls_context_load_ca_file(NULL, NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试启用客户端认证NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextEnableClientAuthNull) {
    uvhttp_error_t err = uvhttp_tls_context_enable_client_auth(NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试设置验证深度NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextSetVerifyDepthNull) {
    uvhttp_error_t err = uvhttp_tls_context_set_verify_depth(NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试设置密码套件NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextSetCipherSuitesNull) {
    uvhttp_error_t err = uvhttp_tls_context_set_cipher_suites(NULL, NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试启用会话票据NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextEnableSessionTicketsNull) {
    uvhttp_error_t err = uvhttp_tls_context_enable_session_tickets(NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试设置会话缓存NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextSetSessionCacheNull) {
    uvhttp_error_t err = uvhttp_tls_context_set_session_cache(NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试设置DH参数NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextSetDhParametersNull) {
    uvhttp_error_t err = uvhttp_tls_context_set_dh_parameters(NULL, NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试设置SSL NULL */
TEST(UvhttpTlsNullCoverageTest, TlsSetupSslNull) {
    int fd = -1;
    uvhttp_error_t err = uvhttp_tls_setup_ssl(NULL, &fd);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试握手NULL */
TEST(UvhttpTlsNullCoverageTest, TlsHandshakeNull) {
    uvhttp_error_t err = uvhttp_tls_handshake(NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试读取NULL */
TEST(UvhttpTlsNullCoverageTest, TlsReadNull) {
    char buf[1024];
    uvhttp_error_t err = uvhttp_tls_read(NULL, buf, sizeof(buf));
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试写入NULL */
TEST(UvhttpTlsNullCoverageTest, TlsWriteNull) {
    const char* data = "test";
    uvhttp_error_t err = uvhttp_tls_write(NULL, data, 4);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试启用CRL检查NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextEnableCrlCheckingNull) {
    uvhttp_error_t err = uvhttp_tls_context_enable_crl_checking(NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试加载CRL文件NULL */
TEST(UvhttpTlsNullCoverageTest, TlsLoadCrlFileNull) {
    uvhttp_error_t err = uvhttp_tls_load_crl_file(NULL, NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试启用TLS1.3 NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextEnableTls13Null) {
    uvhttp_error_t err = uvhttp_tls_context_enable_tls13(NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试设置TLS1.3密码套件NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextSetTls13CipherSuitesNull) {
    uvhttp_error_t err = uvhttp_tls_context_set_tls13_cipher_suites(NULL, NULL);
    EXPECT_EQ(err, UVHTTP_ERROR_TLS_INVALID_PARAM);
}

/* 名字不认识必须被拒，不能悄悄不生效 */
TEST(UvhttpTlsNullCoverageTest, Tls13CipherSuitesRejectsUnknownName) {
    uvhttp_tls_context_t* ctx = NULL;
    ASSERT_EQ(uvhttp_tls_context_new(&ctx), UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);
    EXPECT_EQ(uvhttp_tls_context_set_tls13_cipher_suites(ctx, "NOT_A_CIPHER"),
              UVHTTP_ERROR_TLS_INVALID_PARAM);
    uvhttp_tls_context_free(ctx);
}

/* 已知的套件名必须被接受，且配置后仍可正常建 ssl 对象 */
TEST(UvhttpTlsNullCoverageTest, Tls13CipherSuitesAcceptsKnownName) {
    uvhttp_tls_context_t* ctx = NULL;
    ASSERT_EQ(uvhttp_tls_context_new(&ctx), UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);
    const char* name = mbedtls_ssl_get_ciphersuite_name(MBEDTLS_TLS1_3_AES_128_GCM_SHA256);
    ASSERT_NE(name, nullptr);
    EXPECT_EQ(uvhttp_tls_context_set_tls13_cipher_suites(ctx, name), UVHTTP_OK);
    uvhttp_tls_context_free(ctx);
}

/* early data 无法在这个 mbedTLS 构建里生效：必须明说，而不是返回 OK */
TEST(UvhttpTlsNullCoverageTest, EarlyDataIsReportedUnsupported) {
    uvhttp_tls_context_t* ctx = NULL;
    ASSERT_EQ(uvhttp_tls_context_new(&ctx), UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);
    EXPECT_EQ(uvhttp_tls_context_enable_early_data(ctx, 1),
              UVHTTP_ERROR_NOT_SUPPORTED);
    uvhttp_tls_context_free(ctx);
}

/* 测试启用早期数据NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextEnableEarlyDataNull) {
    uvhttp_error_t err = uvhttp_tls_context_enable_early_data(NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试设置票据密钥NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextSetTicketKeyNull) {
    uvhttp_error_t err = uvhttp_tls_context_set_ticket_key(NULL, NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试轮换票据密钥NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextRotateTicketKeyNull) {
    uvhttp_error_t err = uvhttp_tls_context_rotate_ticket_key(NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试设置票据生命周期NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextSetTicketLifetimeNull) {
    uvhttp_error_t err = uvhttp_tls_context_set_ticket_lifetime(NULL, 0);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试验证证书链NULL */
TEST(UvhttpTlsNullCoverageTest, TlsVerifyCertChainNull) {
    uvhttp_error_t err = uvhttp_tls_verify_cert_chain(NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试添加额外链证书NULL */
TEST(UvhttpTlsNullCoverageTest, TlsContextAddExtraChainCertNull) {
    uvhttp_error_t err = uvhttp_tls_context_add_extra_chain_cert(NULL, NULL);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试获取证书链NULL */
TEST(UvhttpTlsNullCoverageTest, TlsGetCertChainNull) {
    mbedtls_x509_crt* chain = NULL;
    uvhttp_error_t err = uvhttp_tls_get_cert_chain(NULL, &chain);
    EXPECT_NE(err, UVHTTP_OK);
}

/* 测试获取连接信息NULL */
TEST(UvhttpTlsNullCoverageTest, TlsGetConnectionInfoNull) {
    char buf[256];
    uvhttp_error_t err = uvhttp_tls_get_connection_info(NULL, buf, sizeof(buf));
    EXPECT_NE(err, UVHTTP_OK);
}