/*
 * Cookie helpers (RFC 6265).
 * Request: get one cookie by name from one or more Cookie headers.
 * Response: append Set-Cookie headers with attributes.
 */

#include <gtest/gtest.h>

#include "uvhttp_constants.h"
#include "uvhttp_cookie.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"

#include <string.h>
#include <uv.h>

namespace {

class CookieTest : public ::testing::Test {
   protected:
    void SetUp() override {
        memset(&client_, 0, sizeof(client_));
        ASSERT_EQ(uvhttp_request_init(&request_, (uv_stream_t*)&client_), UVHTTP_OK);
        ASSERT_EQ(uvhttp_response_init(&response_, &client_), UVHTTP_OK);
    }
    void TearDown() override {
        /* request_ lives on the stack: cleanup the internals, do not free
         * the struct itself (that is uvhttp_request_free). */
        uvhttp_request_cleanup(&request_);
        uvhttp_response_cleanup(&response_);
    }

    void AddHeader(const char* name, const char* value) {
        ASSERT_EQ(uvhttp_request_add_header(&request_, name, value), UVHTTP_OK);
    }

    uvhttp_request_t request_;
    uvhttp_response_t response_;
    uv_tcp_t client_;
};

}  // namespace

TEST_F(CookieTest, ReadsSingleCookie) {
    AddHeader("Cookie", "session=abc123");
    char out[64];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "session", out, sizeof(out)),
              UVHTTP_OK);
    EXPECT_STREQ(out, "abc123");
}

TEST_F(CookieTest, ReadsCookieAmongManyWithSpaces) {
    AddHeader("Cookie", "a=1;  session = xyz ; b=2");
    char out[64];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "session", out, sizeof(out)),
              UVHTTP_OK);
    EXPECT_STREQ(out, "xyz");
}

TEST_F(CookieTest, NameIsCaseSensitive) {
    AddHeader("Cookie", "Session=abc");
    char out[64];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "session", out, sizeof(out)),
              UVHTTP_ERROR_NOT_FOUND);
}

TEST_F(CookieTest, ScansAllCookieHeaders) {
    AddHeader("Cookie", "a=1");
    AddHeader("Cookie", "b=2");
    char out[64];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "b", out, sizeof(out)),
              UVHTTP_OK);
    EXPECT_STREQ(out, "2");
}

TEST_F(CookieTest, StripsQuotes) {
    AddHeader("Cookie", "q=\"quoted value\"");
    char out[64];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "q", out, sizeof(out)),
              UVHTTP_OK);
    EXPECT_STREQ(out, "quoted value");
}

TEST_F(CookieTest, MissingAndTooSmall) {
    AddHeader("Cookie", "a=1234567890");
    char out[4];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "a", out, sizeof(out)),
              UVHTTP_ERROR_BUFFER_TOO_SMALL);
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "zzz", out, sizeof(out)),
              UVHTTP_ERROR_NOT_FOUND);
}

TEST_F(CookieTest, RejectsInvalidInput) {
    char out[16];
    EXPECT_EQ(uvhttp_request_get_cookie(nullptr, "a", out, sizeof(out)),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "", out, sizeof(out)),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "a", nullptr, 0),
              UVHTTP_ERROR_INVALID_PARAM);
}

TEST_F(CookieTest, SerializesFullCookie) {
    uvhttp_cookie_t cookie = {"session", "abc123", "/app", "example.com", 3600,
                              1, 1, "Lax"};
    ASSERT_EQ(uvhttp_response_add_cookie(&response_, &cookie), UVHTTP_OK);
    ASSERT_EQ(response_.header_count, 1u);
    EXPECT_STREQ(response_.headers[0].name, "Set-Cookie");
    EXPECT_STREQ(response_.headers[0].value,
                 "session=abc123; Max-Age=3600; Domain=example.com; "
                 "Path=/app; SameSite=Lax; Secure; HttpOnly");
}

TEST_F(CookieTest, SerializesMinimalCookie) {
    uvhttp_cookie_t cookie;
    memset(&cookie, 0, sizeof(cookie));
    cookie.name = "k";
    cookie.value = "v";
    cookie.max_age = -1;
    ASSERT_EQ(uvhttp_response_add_cookie(&response_, &cookie), UVHTTP_OK);
    EXPECT_STREQ(response_.headers[0].value, "k=v");
}

/* same_site 的取值校验大小写不敏感，但写出的是调用方给的原文：合法
 * 变体（lax）必须被接受并原样送达，而不是被规范化或拒绝。 */
TEST_F(CookieTest, SameSiteIsCaseInsensitiveButPreserved) {
    uvhttp_cookie_t cookie = {"k", "v", nullptr, nullptr, -1, 0, 0, "lax"};
    ASSERT_EQ(uvhttp_response_add_cookie(&response_, &cookie), UVHTTP_OK);
    ASSERT_EQ(response_.header_count, 1u);
    EXPECT_STREQ(response_.headers[0].value, "k=v; SameSite=lax");
}

/* Max-Age 用 long：INT_MAX 以上的值必须完整写出，不能被 int 截断成负数
 * 或省略。0 是合法值（立即过期），只有负值才表示省略。 */
TEST_F(CookieTest, MaxAgeZeroAndLargeValueAreWritten) {
    uvhttp_cookie_t zero = {"k", "v", nullptr, nullptr, 0, 0, 0, nullptr};
    ASSERT_EQ(uvhttp_response_add_cookie(&response_, &zero), UVHTTP_OK);
    EXPECT_STREQ(response_.headers[0].value, "k=v; Max-Age=0");

    /* On 32-bit long == int, so no value proves long is not truncated to
     * int; the property only exists on LP64. */
#if LONG_MAX > INT_MAX
    uvhttp_cookie_t large = {"k", "v", nullptr, nullptr, 2147483648L, 0, 0,
                             nullptr};
    ASSERT_EQ(uvhttp_response_add_cookie(&response_, &large), UVHTTP_OK);
    char expected[64];
    snprintf(expected, sizeof(expected), "k=v; Max-Age=%ld", 2147483648L);
    EXPECT_STREQ(response_.headers[1].value, expected);
#endif
}

TEST_F(CookieTest, AppendsOneHeaderPerCookie) {
    uvhttp_cookie_t c1 = {"a", "1", nullptr, nullptr, -1, 0, 0, nullptr};
    uvhttp_cookie_t c2 = {"b", "2", nullptr, nullptr, -1, 0, 0, nullptr};
    ASSERT_EQ(uvhttp_response_add_cookie(&response_, &c1), UVHTTP_OK);
    ASSERT_EQ(uvhttp_response_add_cookie(&response_, &c2), UVHTTP_OK);
    ASSERT_EQ(response_.header_count, 2u);
    EXPECT_STREQ(response_.headers[0].value, "a=1");
    EXPECT_STREQ(response_.headers[1].value, "b=2");
}

TEST_F(CookieTest, RejectsInvalidCookieWithoutMutation) {
    uvhttp_cookie_t bad_name = {"bad name", "v", nullptr, nullptr, -1, 0, 0,
                                nullptr};
    EXPECT_EQ(uvhttp_response_add_cookie(&response_, &bad_name),
              UVHTTP_ERROR_INVALID_PARAM);

    uvhttp_cookie_t bad_value = {"k", "a;b", nullptr, nullptr, -1, 0, 0,
                                 nullptr};
    EXPECT_EQ(uvhttp_response_add_cookie(&response_, &bad_value),
              UVHTTP_ERROR_INVALID_PARAM);

    uvhttp_cookie_t bad_same_site = {"k", "v", nullptr, nullptr, -1, 0, 0,
                                     "Sometimes"};
    EXPECT_EQ(uvhttp_response_add_cookie(&response_, &bad_same_site),
              UVHTTP_ERROR_INVALID_PARAM);

    EXPECT_EQ(response_.header_count, 0u);
}

/* Cookie parsing edge cases: a malformed bare token must be skipped without
 * losing the pairs after it, and text after a closing quote must not leak
 * into the value (RFC 6265 has no escape sequences). */
TEST_F(CookieTest, MalformedBareTokenIsSkippedAndLaterPairsStillRead) {
    AddHeader("Cookie", "bogus; good=1");
    char out[16];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "bogus", out, sizeof(out)),
              UVHTTP_ERROR_NOT_FOUND);
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "good", out, sizeof(out)),
              UVHTTP_OK);
    EXPECT_STREQ(out, "1");
}

TEST_F(CookieTest, TrailingJunkAfterClosingQuoteIsNotPartOfValue) {
    AddHeader("Cookie", "q=\"abc\"junk=1; r=2");
    char out[16];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "q", out, sizeof(out)),
              UVHTTP_OK);
    EXPECT_STREQ(out, "abc");
    /* junk=1 belongs to q's segment, not a pair of its own */
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "junk", out, sizeof(out)),
              UVHTTP_ERROR_NOT_FOUND);
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "r", out, sizeof(out)),
              UVHTTP_OK);
    EXPECT_STREQ(out, "2");
}

TEST_F(CookieTest, ExactNameLengthNotPrefix) {
    AddHeader("Cookie", "sessionid=zzz; session=abc");
    char out[16];
    EXPECT_EQ(uvhttp_request_get_cookie(&request_, "session", out, sizeof(out)),
              UVHTTP_OK);
    EXPECT_STREQ(out, "abc");
}

/* Set-Cookie values are restricted to cookie-octets: a value with a space or
 * semicolon would inject attributes or a second cookie. */
TEST_F(CookieTest, RejectsValueWithSpaceOrSemicolon) {
    uvhttp_cookie_t bad_space = {"n", "a b", nullptr, nullptr, -1, 0, 0, nullptr};
    EXPECT_EQ(uvhttp_response_add_cookie(&response_, &bad_space),
              UVHTTP_ERROR_INVALID_PARAM);
    uvhttp_cookie_t bad_semi = {"n", "a;b", nullptr, nullptr, -1, 0, 0, nullptr};
    EXPECT_EQ(uvhttp_response_add_cookie(&response_, &bad_semi),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(response_.header_count, 0u);
}

TEST_F(CookieTest, RejectsUnknownSameSite) {
    uvhttp_cookie_t cookie = {"n", "v", nullptr, nullptr, -1, 0, 0, "Sometimes"};
    EXPECT_EQ(uvhttp_response_add_cookie(&response_, &cookie),
              UVHTTP_ERROR_INVALID_PARAM);
}
