/*
 * UVHTTP Content-Length + compression framing consistency tests
 *
 * Background: after a successful compression, uvhttp_response_prepare
 * rewrites response->body_length to the compressed length, but the
 * has_content_length gate in build_response_headers:
 *
 *     if (!has_content_length) {
 *         UVHTTP_SNAPPEND("Content-Length: %zu\r\n", response->body_length);
 *     }
 *
 * only generates it from body_length when no Content-Length was set
 * manually. If the caller set Content-Length by hand (static files / user
 * paths), it is kept verbatim (declaring the original length) while the
 * actual body sent is the compressed one (shorter) -> Content-Length does
 * not match reality -> a client reading the declared length either hangs or
 * consumes data from the next response (framing desync, data corruption).
 *
 * Fix: after successful compression, uvhttp_response_sync_content_length()
 * syncs the existing Content-Length header value to the compressed length.
 *
 * This test pins the bug so it cannot regress.
 */

#include <gtest/gtest.h>
#include "uvhttp_response_internal.h"
#include <string.h>
#include <string>

extern "C" {
#include "uvhttp_response.h"
}

namespace {

/* Highly compressible body (lots of repetition) so the compressed form is clearly smaller */
std::string CompressibleBody(size_t n) {
    return std::string(n, 'A');
}

/* Build a response and return the full response bytes (headers + body) */
std::string BuildResponse(const std::string& body,
                          const char* manual_content_length, int compress) {
    uvhttp_response_t res;
    memset(&res, 0, sizeof(res));
    uvhttp_response_init(&res, (void*)0x1234);
    uvhttp_response_set_status(&res, 200);
    res.compress = compress;
    res.compress_threshold = 1024;
    uvhttp_response_set_body(&res, body.data(), body.size());
    if (manual_content_length) {
        uvhttp_response_set_header(&res, "Content-Length",
                                   manual_content_length);
    }

    char* data = nullptr;
    size_t len = 0;
    uvhttp_error_t r = uvhttp_response_build_data(&res, &data, &len);
    std::string out;
    if (r == UVHTTP_OK && data) {
        out.assign(data, len);
        free(data);
    }
    uvhttp_response_cleanup(&res);
    return out;
}

/* Extract the declared Content-Length and the actual body byte count from the response bytes */
void ParseResponse(const std::string& s, int* declared_cl, size_t* actual_body,
                   bool* has_gzip) {
    *declared_cl = -1;
    *actual_body = 0;
    *has_gzip = false;
    auto cl = s.find("Content-Length: ");
    if (cl != std::string::npos) {
        *declared_cl = atoi(s.c_str() + cl + 16);
    }
    *has_gzip = s.find("Content-Encoding: gzip") != std::string::npos;
    auto sep = s.find("\r\n\r\n");
    if (sep != std::string::npos) {
        *actual_body = s.size() - sep - 4;
    }
}

}  // namespace

class ContentLengthCompression : public ::testing::Test {};

/* Manual Content-Length + compression -> the declared value must match the compressed body (the core of the fix) */
TEST_F(ContentLengthCompression, ManualContentLengthMatchesCompressedBody) {
    std::string body = CompressibleBody(10000);
    std::string s = BuildResponse(body, "10000", /*compress=*/1);

    int declared;
    size_t actual;
    bool gz;
    ParseResponse(s, &declared, &actual, &gz);

    ASSERT_TRUE(gz) << "the body should be compressed";
    EXPECT_GT(actual, 0u);
    EXPECT_LT(actual, body.size()) << "it should be clearly smaller after compression";

    /* Core: declared length == actual body (before the fix: declared 10000, actual ~45, desynced) */
    EXPECT_EQ(declared, (int)actual)
        << "Content-Length declares " << declared << " but the body sent is " << actual
        << " - the client will desync (data corruption)";
}

/* Without compression the manual Content-Length keeps its value (the fix does not affect the uncompressed path) */
TEST_F(ContentLengthCompression,
       ManualContentLengthPreservedWithoutCompression) {
    std::string body = CompressibleBody(100);
    std::string s = BuildResponse(body, "100", /*compress=*/0);

    int declared;
    size_t actual;
    bool gz;
    ParseResponse(s, &declared, &actual, &gz);

    EXPECT_FALSE(gz) << "compress=0 should not compress";
    EXPECT_EQ(declared, 100);
    EXPECT_EQ(actual, body.size());
}

/* No manual Content-Length + compression -> the compressed length is generated (the normal path before the fix) */
TEST_F(ContentLengthCompression, AutoContentLengthMatchesCompressedBody) {
    std::string body = CompressibleBody(10000);
    std::string s = BuildResponse(body, nullptr, /*compress=*/1);

    int declared;
    size_t actual;
    bool gz;
    ParseResponse(s, &declared, &actual, &gz);

    ASSERT_TRUE(gz);
    EXPECT_EQ(declared, (int)actual)
        << "the auto-generated Content-Length should also match the compressed body";
}

/* Compression ineffective (body too small, below the threshold) -> no compression, manual CL kept */
TEST_F(ContentLengthCompression, SmallBodyNoCompressionPreservesManualCL) {
    std::string body = "short";
    std::string s = BuildResponse(body, "5", /*compress=*/1);

    int declared;
    size_t actual;
    bool gz;
    ParseResponse(s, &declared, &actual, &gz);

    EXPECT_FALSE(gz) << "a body below the threshold should not be compressed";
    EXPECT_EQ(declared, 5);
    EXPECT_EQ(actual, body.size());
}

/* Two caller-set Content-Length headers must not reach the wire: a cache and
 * a client can pick different ones (response smuggling). Only the first is
 * emitted and prepare() syncs it to the body. */
TEST_F(ContentLengthCompression, DuplicateManualContentLengthIsEmittedOnce) {
    uvhttp_response_t res;
    memset(&res, 0, sizeof(res));
    uvhttp_response_init(&res, (void*)0x1234);
    uvhttp_response_set_status(&res, 200);
    uvhttp_response_set_body(&res, "hello", 5);
    uvhttp_response_set_header(&res, "Content-Length", "5");
    uvhttp_response_set_header(&res, "Content-Length", "999");

    char* data = nullptr;
    size_t len = 0;
    ASSERT_EQ(uvhttp_response_build_data(&res, &data, &len), UVHTTP_OK);
    ASSERT_NE(data, nullptr);
    std::string out(data, len);
    free(data);

    size_t first = out.find("Content-Length:");
    ASSERT_NE(first, std::string::npos);
    EXPECT_EQ(out.find("Content-Length:", first + 1), std::string::npos)
        << "two framing headers on the wire";
    EXPECT_EQ(out.find("Content-Length: 999"), std::string::npos);
    uvhttp_response_cleanup(&res);
}

/* A full header array must not produce a compressed body without
 * Content-Encoding: the response falls back to identity bytes. */
TEST_F(ContentLengthCompression,
       CompressionFallsBackToIdentityWhenHeadersFull) {
    uvhttp_response_t res;
    memset(&res, 0, sizeof(res));
    uvhttp_response_init(&res, (void*)0x1234);
    uvhttp_response_set_status(&res, 200);
    res.compress = 1;
    res.compress_threshold = 1;
    const std::string body = CompressibleBody(4096);
    ASSERT_EQ(uvhttp_response_set_body(&res, body.data(), body.size()),
              UVHTTP_OK);
    int filled = 0;
    while (uvhttp_response_set_header(&res, "X-Fill", "v") == UVHTTP_OK) {
        filled++;
    }
    ASSERT_GT(filled, 0) << "the header array never filled";

    char* data = nullptr;
    size_t len = 0;
    ASSERT_EQ(uvhttp_response_build_data(&res, &data, &len), UVHTTP_OK);
    ASSERT_NE(data, nullptr);
    std::string out(data, len);
    free(data);
    uvhttp_response_cleanup(&res);

    EXPECT_EQ(out.find("Content-Encoding: gzip"), std::string::npos);
    size_t sep = out.find("\r\n\r\n");
    ASSERT_NE(sep, std::string::npos);
    EXPECT_EQ(out.substr(sep + 4), body)
        << "unlabelled bytes must be the identity body";
}
