/* uvhttp_static.c API coverage tests - exercise every public API function */

#if UVHTTP_FEATURE_STATIC_FILES

#    include "uvhttp_allocator.h"
#    include "uvhttp_error.h"
#    include "uvhttp_request.h"
#    include "uvhttp_response.h"
#    include "uvhttp_router.h"
#    include "uvhttp_server.h"
#    include "uvhttp_static.h"

#    include <fcntl.h>
#    include <gtest/gtest.h>
#    include <string.h>
#    include <sys/stat.h>
#    include <unistd.h>

/* ========== Test uvhttp_static_create ========== */

TEST(UvhttpStaticApiTest, CreateNullConfig) {
    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(nullptr, &ctx);
    EXPECT_NE(result, UVHTTP_OK);
    EXPECT_EQ(ctx, nullptr);
}

TEST(UvhttpStaticApiTest, CreateNullContext) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    uvhttp_error_t result = uvhttp_static_create(&config, nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, CreateValidConfig) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(ctx, nullptr);
    uvhttp_static_free(ctx);
}

/* ========== Test uvhttp_static_free ========== */

TEST(UvhttpStaticApiTest, FreeNullContext) {
    /* Must not crash */
    uvhttp_static_free(nullptr);
}

/* ========== Test uvhttp_static_set_sendfile_config ========== */

TEST(UvhttpStaticApiTest, SetSendfileConfigNullContext) {
    uvhttp_error_t result =
        uvhttp_static_set_sendfile_config(nullptr, 5000, 3, 8192);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, SetSendfileConfigValid) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    result = uvhttp_static_set_sendfile_config(ctx, 5000, 3, 8192);
    EXPECT_EQ(result, UVHTTP_OK);

    uvhttp_static_free(ctx);
}

TEST(UvhttpStaticApiTest, SetSendfileConfigZeroValues) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    result = uvhttp_static_set_sendfile_config(ctx, 0, 0, 0);
    EXPECT_EQ(result, UVHTTP_OK);

    uvhttp_static_free(ctx);
}

/* ========== Test uvhttp_static_handle_request ========== */

TEST(UvhttpStaticApiTest, HandleRequestNullContext) {
    uvhttp_result_t result =
        uvhttp_static_handle_request(nullptr, nullptr, nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, HandleRequestNullRequest) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    result = uvhttp_static_handle_request(ctx, nullptr, nullptr);
    EXPECT_NE(result, UVHTTP_OK);

    uvhttp_static_free(ctx);
}

/* ========== Test uvhttp_static_sendfile ========== */

TEST(UvhttpStaticApiTest, SendfileNullPath) {
    uvhttp_result_t result = uvhttp_static_sendfile(nullptr, nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, SendfileNullResponse) {
    uvhttp_result_t result = uvhttp_static_sendfile("test.txt", nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

/* A NULL path used to reach open(NULL) - undefined behavior: glibc returns
 * EFAULT, other libcs may crash - and a NULL response would be dereferenced
 * as soon as the file opened. Both are rejected before any side effect. */
TEST(UvhttpStaticApiTest, SendfileNullArgsAreInvalidParam) {
    EXPECT_EQ(uvhttp_static_sendfile(nullptr, nullptr),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_static_sendfile("test.txt", nullptr),
              UVHTTP_ERROR_INVALID_PARAM);
}

TEST(UvhttpStaticApiTest, SendfileNonexistentFile) {
    uvhttp_result_t result =
        uvhttp_static_sendfile("/nonexistent/file.txt", nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

/* ========== Test uvhttp_static_get_mime_type ========== */

TEST(UvhttpStaticApiTest, GetMimeTypeNullPath) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type(nullptr, mime_type, sizeof(mime_type));
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, GetMimeTypeNullBuffer) {
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("test.txt", nullptr, 256);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, GetMimeTypeZeroBufferSize) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("test.txt", mime_type, 0);
    EXPECT_NE(result, UVHTTP_OK);
}

/* The extension lookup is case-insensitive and the mapping is exact, not a
 * prefix: ".HTML" is html, ".tar.gz" is gzip (last dot wins), and an unknown
 * extension falls back to application/octet-stream. */
TEST(UvhttpStaticApiTest, GetMimeTypeExactValuesAndCase) {
    char mime_type[256];

    ASSERT_EQ(uvhttp_static_get_mime_type("INDEX.HTML", mime_type,
                                          sizeof(mime_type)),
              UVHTTP_OK);
    EXPECT_STREQ(mime_type, "text/html");

    ASSERT_EQ(uvhttp_static_get_mime_type("archive.tar.gz", mime_type,
                                          sizeof(mime_type)),
              UVHTTP_OK);
    EXPECT_STREQ(mime_type, "application/gzip");

    ASSERT_EQ(uvhttp_static_get_mime_type("a.json", mime_type,
                                          sizeof(mime_type)),
              UVHTTP_OK);
    EXPECT_STREQ(mime_type, "application/json");

    /* .jsonx is not .json */
    ASSERT_EQ(uvhttp_static_get_mime_type("a.jsonx", mime_type,
                                          sizeof(mime_type)),
              UVHTTP_OK);
    EXPECT_STREQ(mime_type, "application/octet-stream");

    /* no extension at all */
    ASSERT_EQ(uvhttp_static_get_mime_type("Makefile", mime_type,
                                          sizeof(mime_type)),
              UVHTTP_OK);
    EXPECT_STREQ(mime_type, "application/octet-stream");
}

/* The directory listing is generated HTML from file names that the server
 * does not control: a name with markup or a quote must be escaped in the
 * visible text and percent-encoded in the href, never copied raw. */
TEST(UvhttpStaticApiTest, DirectoryListingEscapesNames) {
    char dir_template[] = "/tmp/uvhttp_listing_XXXXXX";
    ASSERT_NE(mkdtemp(dir_template), nullptr);
    const char* evil = "a<b>&\"c d.txt";
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir_template, evil);
    FILE* fh = fopen(path, "w");
    ASSERT_NE(fh, nullptr);
    fputs("x", fh);
    fclose(fh);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.enable_directory_listing = 1;
    strncpy(config.root_directory, dir_template,
            sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &ctx), UVHTTP_OK);

    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strncpy(request.url, "/", sizeof(request.url) - 1);
    uvhttp_response_t response;
    memset(&response, 0, sizeof(response));
    uvhttp_response_init(&response, nullptr);

    uvhttp_result_t rc = uvhttp_static_handle_request(ctx, &request, &response);
    EXPECT_EQ(rc, UVHTTP_OK);
    ASSERT_EQ(response.status_code, 200);
    ASSERT_NE(response.body, nullptr);
    std::string html(response.body, response.body_length);

    /* file name: raw markup absent from the visible text */
    EXPECT_EQ(html.find("a<b>"), std::string::npos);
    EXPECT_NE(html.find("a&lt;b&gt;"), std::string::npos);
    EXPECT_NE(html.find("&amp;"), std::string::npos);
    EXPECT_NE(html.find("&quot;"), std::string::npos);

    /* href is percent-encoded: '<' is %3C, space is %20 */
    EXPECT_NE(html.find("href=\"a%3Cb%3E%26%22c%20d.txt\""),
              std::string::npos)
        << html;

    uvhttp_response_cleanup(&response);
    uvhttp_static_free(ctx);
    unlink(path);
    rmdir(dir_template);
}

TEST(UvhttpStaticApiTest, GetMimeTypeHtmlFile) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("index.html", mime_type, sizeof(mime_type));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(mime_type), (size_t)0);
}

TEST(UvhttpStaticApiTest, GetMimeTypeCssFile) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("style.css", mime_type, sizeof(mime_type));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(mime_type), (size_t)0);
}

TEST(UvhttpStaticApiTest, GetMimeTypeJsFile) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("script.js", mime_type, sizeof(mime_type));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(mime_type), (size_t)0);
}

TEST(UvhttpStaticApiTest, GetMimeTypeJsonFile) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("data.json", mime_type, sizeof(mime_type));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(mime_type), (size_t)0);
}

TEST(UvhttpStaticApiTest, GetMimeTypePngFile) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("image.png", mime_type, sizeof(mime_type));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(mime_type), (size_t)0);
}

TEST(UvhttpStaticApiTest, GetMimeTypeJpgFile) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("image.jpg", mime_type, sizeof(mime_type));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(mime_type), (size_t)0);
}

TEST(UvhttpStaticApiTest, GetMimeTypeUnknownFile) {
    char mime_type[256];
    uvhttp_result_t result = uvhttp_static_get_mime_type(
        "file.unknown", mime_type, sizeof(mime_type));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(mime_type), (size_t)0);
}

TEST(UvhttpStaticApiTest, GetMimeTypeNoExtension) {
    char mime_type[256];
    uvhttp_result_t result =
        uvhttp_static_get_mime_type("file", mime_type, sizeof(mime_type));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(mime_type), (size_t)0);
}

/* ========== Test uvhttp_static_clear_cache ========== */

TEST(UvhttpStaticApiTest, ClearCacheNullContext) {
    /* Must not crash */
    uvhttp_static_clear_cache(nullptr);
}

TEST(UvhttpStaticApiTest, ClearCacheValidContext) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    /* Must not crash */
    uvhttp_static_clear_cache(ctx);
    uvhttp_static_free(ctx);
}

/* ========== Test uvhttp_static_prewarm_cache ========== */

TEST(UvhttpStaticApiTest, PrewarmCacheNullContext) {
    uvhttp_result_t result = uvhttp_static_prewarm_cache(nullptr, "test.txt");
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, PrewarmCacheNullPath) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    result = uvhttp_static_prewarm_cache(ctx, nullptr);
    EXPECT_NE(result, UVHTTP_OK);

    uvhttp_static_free(ctx);
}

TEST(UvhttpStaticApiTest, PrewarmCacheNonexistentFile) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    result = uvhttp_static_prewarm_cache(ctx, "/nonexistent/file.txt");
    EXPECT_NE(result, UVHTTP_OK);

    uvhttp_static_free(ctx);
}

/* ========== Test uvhttp_static_prewarm_directory ========== */

TEST(UvhttpStaticApiTest, PrewarmDirectoryNullContext) {
    int result = uvhttp_static_prewarm_directory(nullptr, "test", 10);
    EXPECT_EQ(result, -1);
}

TEST(UvhttpStaticApiTest, PrewarmDirectoryNullPath) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    int prewarm_result = uvhttp_static_prewarm_directory(ctx, nullptr, 10);
    EXPECT_EQ(prewarm_result, -1);

    uvhttp_static_free(ctx);
}

TEST(UvhttpStaticApiTest, PrewarmDirectoryNonexistentDir) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    int prewarm_result =
        uvhttp_static_prewarm_directory(ctx, "/nonexistent/dir", 10);
    EXPECT_EQ(prewarm_result, -1);

    uvhttp_static_free(ctx);
}

/* ========== Test uvhttp_static_resolve_safe_path ========== */

TEST(UvhttpStaticApiTest, ResolveSafePathNullRootDir) {
    char resolved_path[512];
    int result = uvhttp_static_resolve_safe_path(
        nullptr, "test.txt", resolved_path, sizeof(resolved_path));
    EXPECT_EQ(result, 0);
}

TEST(UvhttpStaticApiTest, ResolveSafePathNullFilePath) {
    char resolved_path[512];
    int result = uvhttp_static_resolve_safe_path(".", nullptr, resolved_path,
                                                 sizeof(resolved_path));
    EXPECT_EQ(result, 0);
}

TEST(UvhttpStaticApiTest, ResolveSafePathNullResolvedPath) {
    int result = uvhttp_static_resolve_safe_path(".", "test.txt", nullptr, 512);
    EXPECT_EQ(result, 0);
}

TEST(UvhttpStaticApiTest, ResolveSafePathZeroBufferSize) {
    char resolved_path[512];
    int result =
        uvhttp_static_resolve_safe_path(".", "test.txt", resolved_path, 0);
    EXPECT_EQ(result, 0);
}

TEST(UvhttpStaticApiTest, ResolveSafePathPathTraversalAttack) {
    char resolved_path[512];
    int result = uvhttp_static_resolve_safe_path(
        ".", "../../../etc/passwd", resolved_path, sizeof(resolved_path));
    EXPECT_EQ(result, 0);
}

/* Prefix-comparison edge case: the sibling /tmp/rootdir-evil of the root
 * directory /tmp/rootdir shares the same string prefix. A bare strncmp
 * would accept its files as being inside the root; there must be a
 * check that the next character is '/' or the end of the string. */
TEST(UvhttpStaticApiTest, ResolveSafePathRejectsSiblingSharingRootPrefix) {
    char root[] = "/tmp/uvhttp_prefix_root_XXXXXX";
    ASSERT_NE(mkdtemp(root), nullptr);
    char sibling[PATH_MAX];
    snprintf(sibling, sizeof(sibling), "%s-evil", root);
    ASSERT_EQ(mkdir(sibling, 0700), 0);
    char inside[PATH_MAX];
    snprintf(inside, sizeof(inside), "%s/secret.txt", sibling);
    FILE* fh = fopen(inside, "w");
    ASSERT_NE(fh, nullptr);
    fputs("x", fh);
    fclose(fh);

    /* file_path walks one level out of the root, into the sibling */
    const char* root_base = strrchr(root, '/') + 1;
    char file_path[PATH_MAX];
    snprintf(file_path, sizeof(file_path), "/../%s-evil/secret.txt", root_base);

    char resolved_path[PATH_MAX];
    int result = uvhttp_static_resolve_safe_path(root, file_path, resolved_path,
                                                 sizeof(resolved_path));

    unlink(inside);
    rmdir(sibling);
    rmdir(root);
    EXPECT_EQ(result, 0) << "sibling directory accepted: " << resolved_path;
}

TEST(UvhttpStaticApiTest, ResolveSafePathValidPath) {
    char resolved_path[512];
    int result = uvhttp_static_resolve_safe_path(".", "test.txt", resolved_path,
                                                 sizeof(resolved_path));
    /* The result depends on whether the file exists */
    EXPECT_GE(result, 0);
}

/* ========== Test uvhttp_static_generate_etag ========== */

TEST(UvhttpStaticApiTest, GenerateEtagNullPath) {
    char etag[256];
    uvhttp_result_t result =
        uvhttp_static_generate_etag(nullptr, 0, 0, etag, sizeof(etag));
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, GenerateEtagNullEtag) {
    uvhttp_result_t result =
        uvhttp_static_generate_etag("test.txt", 0, 0, nullptr, 256);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, GenerateEtagZeroBufferSize) {
    char etag[256];
    uvhttp_result_t result =
        uvhttp_static_generate_etag("test.txt", 0, 0, etag, 0);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, GenerateEtagValid) {
    char etag[256];
    uvhttp_result_t result = uvhttp_static_generate_etag(
        "test.txt", 1234567890, 1024, etag, sizeof(etag));

    ASSERT_EQ(result, UVHTTP_OK);
    EXPECT_NE(strlen(etag), (size_t)0);
}

/* ========== Test uvhttp_static_check_conditional_request ========== */

TEST(UvhttpStaticApiTest, CheckConditionalRequestNullRequest) {
    int result = uvhttp_static_check_conditional_request(nullptr, "etag", 0);
    EXPECT_EQ(result, 0);
}

TEST(UvhttpStaticApiTest, CheckConditionalRequestNullEtag) {
    int result = uvhttp_static_check_conditional_request(nullptr, nullptr, 0);
    EXPECT_EQ(result, 0);
}

/* ========== Test uvhttp_static_set_response_headers ========== */

TEST(UvhttpStaticApiTest, SetResponseHeadersNullResponse) {
    uvhttp_result_t result = uvhttp_static_set_response_headers(
        nullptr, "test.txt", 1024, 0, "etag");
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpStaticApiTest, SetResponseHeadersNullPath) {
    uvhttp_result_t result =
        uvhttp_static_set_response_headers(nullptr, nullptr, 1024, 0, "etag");
    EXPECT_NE(result, UVHTTP_OK);
}

/* ========== Test uvhttp_static_get_cache_stats ========== */

TEST(UvhttpStaticApiTest, GetCacheStatsNullContext) {
    size_t total_memory;
    int entry_count, hit_count, miss_count, eviction_count;

    /* Must not crash */
    uvhttp_static_get_cache_stats(nullptr, &total_memory, &entry_count,
                                  &hit_count, &miss_count, &eviction_count);
}

TEST(UvhttpStaticApiTest, GetCacheStatsValidContext) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    size_t total_memory;
    int entry_count, hit_count, miss_count, eviction_count;

    /* Must not crash */
    uvhttp_static_get_cache_stats(ctx, &total_memory, &entry_count, &hit_count,
                                  &miss_count, &eviction_count);

    uvhttp_static_free(ctx);
}

/* ========== Test uvhttp_static_get_cache_hit_rate ========== */

TEST(UvhttpStaticApiTest, GetCacheHitRateNullContext) {
    double rate = uvhttp_static_get_cache_hit_rate(nullptr);
    EXPECT_GE(rate, 0.0);
    EXPECT_LE(rate, 1.0);
}

TEST(UvhttpStaticApiTest, GetCacheHitRateValidContext) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    double rate = uvhttp_static_get_cache_hit_rate(ctx);
    EXPECT_GE(rate, 0.0);
    EXPECT_LE(rate, 1.0);

    uvhttp_static_free(ctx);
}

/* ========== Test uvhttp_static_cleanup_expired_cache ========== */

TEST(UvhttpStaticApiTest, CleanupExpiredCacheNullContext) {
    int result = uvhttp_static_cleanup_expired_cache(nullptr);
    EXPECT_EQ(result, 0);
}

TEST(UvhttpStaticApiTest, CleanupExpiredCacheValidContext) {
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;
    strncpy(config.root_directory, ".", sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &ctx);

    ASSERT_EQ(result, UVHTTP_OK);
    int clean_result = uvhttp_static_cleanup_expired_cache(ctx);
    EXPECT_GE(clean_result, 0);

    uvhttp_static_free(ctx);
}

/* ========== Directory listing over the response body limit ========== */

/* 2000 file names of ~235 bytes push the listing past
 * UVHTTP_MAX_BODY_SIZE (1MB). uvhttp_response_set_body rejects it; the
 * error used to be ignored, so the response was 200 + empty body (the
 * headers already declared text/html, the client just saw an empty page).
 * This is not a server fault: the directory is simply bigger than this
 * server can list, so following this file's convention for other
 * unservable paths it returns 404 rather than a 500 that would mislead
 * people into retrying. */
TEST(UvhttpStaticApiTest, DirectoryListingOverBodyLimitReportsError) {
    char dir_template[] = "/tmp/uvhttp_static_big_listing_XXXXXX";
    ASSERT_NE(mkdtemp(dir_template), nullptr);

    for (int f = 0; f < 2000; f++) {
        char name[300];
        snprintf(name, sizeof(name), "%d_%0*d", f, 230, 0);
        for (char* p = name; *p; p++)
            if (*p == ' ') *p = 'a';
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", dir_template, name);
        FILE* fh = fopen(path, "w");
        ASSERT_NE(fh, nullptr);
        fputs("x", fh);
        fclose(fh);
    }

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.enable_directory_listing = 1;
    strncpy(config.root_directory, dir_template,
            sizeof(config.root_directory) - 1);

    uvhttp_static_context_t* ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &ctx), UVHTTP_OK);

    uvhttp_request_t request;
    memset(&request, 0, sizeof(request));
    strncpy(request.url, "/", sizeof(request.url) - 1);
    uvhttp_response_t response;
    memset(&response, 0, sizeof(response));
    uvhttp_response_init(&response, nullptr);

    uvhttp_result_t rc = uvhttp_static_handle_request(ctx, &request, &response);
    EXPECT_EQ(response.status_code, 404)
        << "an over-limit listing must not go out as 200 + empty body";
    EXPECT_EQ(rc, UVHTTP_ERROR_NOT_FOUND);

    uvhttp_response_cleanup(&response);
    uvhttp_static_free(ctx);
    char cmd[PATH_MAX + 16];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir_template);
    ASSERT_EQ(system(cmd), 0);
}
#endif /* UVHTTP_FEATURE_STATIC_FILES */

/* The ETag is the cache validator: it must be quoted (RFC 9110 entity-tag
 * syntax) and change when either size or mtime changes -- an ETag that only
 * tracked one of them would serve stale 304s after an in-place edit.
 * A too-small buffer must not overflow it. */
TEST(UvhttpStaticApiTest, GenerateEtagIsQuotedAndTracksSizeAndMtime) {
    char a[256], b[256], c[256];
    ASSERT_EQ(uvhttp_static_generate_etag("f", 100, 10, a, sizeof(a)),
              UVHTTP_OK);
    EXPECT_EQ(a[0], '"');
    EXPECT_EQ(a[strlen(a) - 1], '"');

    /* same inputs -> same tag (deterministic) */
    ASSERT_EQ(uvhttp_static_generate_etag("f", 100, 10, b, sizeof(b)),
              UVHTTP_OK);
    EXPECT_STREQ(a, b);

    /* size change -> different tag */
    ASSERT_EQ(uvhttp_static_generate_etag("f", 100, 11, b, sizeof(b)),
              UVHTTP_OK);
    EXPECT_STRNE(a, b);

    /* mtime change -> different tag */
    ASSERT_EQ(uvhttp_static_generate_etag("f", 101, 10, c, sizeof(c)),
              UVHTTP_OK);
    EXPECT_STRNE(a, c);

    /* tiny buffer: truncated but terminated, no overflow (ASan checks) */
    char small[4];
    memset(small, 'x', sizeof(small));
    uvhttp_static_generate_etag("f", 100, 10, small, sizeof(small));
    EXPECT_LE(strlen(small), sizeof(small) - 1);
}
