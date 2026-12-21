/*
 * Static file Range requests (RFC 9110 §14): 206 with Content-Range, 416 for
 * unsatisfiable ranges, If-Range validation, and unchanged 200 behaviour.
 *
 * Both serving paths are covered: a small file (handler buffered path) and a
 * 256 KiB file (sendfile path).
 */

#include "uvhttp_features.h"

#if UVHTTP_FEATURE_STATIC_FILES

#    include "uvhttp_allocator.h"
#    include "uvhttp_constants.h"
#    include "uvhttp_error.h"
#    include "uvhttp_request.h"
#    include "uvhttp_response.h"
#    include "uvhttp_router.h"
#    include "uvhttp_server.h"
#    include "uvhttp_static.h"

#    include "test_loop_drain.h"

#    include <arpa/inet.h>
#    include <gtest/gtest.h>
#    include <netinet/in.h>
#    include <poll.h>
#    include <stdio.h>
#    include <stdlib.h>
#    include <string.h>
#    include <sys/socket.h>
#    include <sys/stat.h>
#    include <unistd.h>
#    include <uv.h>

namespace {

const size_t kSmallSize = 1000;
const size_t kLargeSize = 256 * 1024;

uvhttp_static_context_t* g_static_ctx = nullptr;

int StaticHandler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    return uvhttp_static_handle_request(g_static_ctx, req, resp) == UVHTTP_OK
               ? 0
               : -1;
}

char PatternByte(size_t i, unsigned seed) {
    return (char)('a' + (int)((i + seed * 7) % 26));
}

std::string TempDir() {
    char tmpl[] = "/tmp/uvhttp_range_XXXXXX";
    char* dir = mkdtemp(tmpl);
    return dir ? std::string(dir) : std::string();
}

void WritePatternFile(const std::string& dir, const char* name, size_t size,
                      unsigned seed) {
    std::string path = dir + "/" + name;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) {
        return;
    }
    for (size_t i = 0; i < size; ++i) {
        fputc(PatternByte(i, seed), f);
    }
    fclose(f);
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

void Pump(uv_loop_t* loop) {
    uv_timer_t timer;
    uv_timer_init(loop, &timer);
    timer.data = loop;
    uv_timer_start(&timer, [](uv_timer_t* t) { uv_stop((uv_loop_t*)t->data); }, 5,
                   0);
    uv_run(loop, UV_RUN_DEFAULT);
    uv_close((uv_handle_t*)&timer, NULL);
    uv_run(loop, UV_RUN_NOWAIT);
}

size_t HeaderEnd(const std::string& raw) {
    size_t at = raw.find("\r\n\r\n");
    return at == std::string::npos ? std::string::npos : at + 4;
}

bool ReadAtLeast(uv_loop_t* loop, int fd, std::string* buf, size_t want) {
    char chunk[16384];
    for (int i = 0; i < 400 && buf->size() < want; ++i) {
        Pump(loop);
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        if (poll(&pfd, 1, 20) <= 0) {
            continue;
        }
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            return false;
        }
        buf->append(chunk, (size_t)n);
    }
    return buf->size() >= want;
}

std::string HeaderValue(const std::string& raw, const char* name) {
    std::string key = std::string(name) + ": ";
    size_t at = raw.find(key);
    if (at == std::string::npos) {
        return "";
    }
    at += key.size();
    size_t end = raw.find("\r\n", at);
    return raw.substr(at, end - at);
}

size_t DeclaredLength(const std::string& raw) {
    std::string v = HeaderValue(raw, "Content-Length");
    return v.empty() ? 0 : (size_t)atol(v.c_str());
}

class StaticRangeTest : public ::testing::Test {
   protected:
    /* Overridable so one test can exercise the directory-listing branch. */
    int enable_listing_ = 0;

    void SetUp() override {
        dir_ = TempDir();
        ASSERT_FALSE(dir_.empty());
        WritePatternFile(dir_, "small.txt", kSmallSize, 1);
        WritePatternFile(dir_, "large.bin", kLargeSize, 2);

        uvhttp_static_config_t config;
        memset(&config, 0, sizeof(config));
        strncpy(config.root_directory, dir_.c_str(),
                sizeof(config.root_directory) - 1);
        config.max_cache_size = 1024 * 1024;
        config.cache_ttl = 3600;
        config.max_cache_entries = 100;
        config.enable_directory_listing = enable_listing_;
        ASSERT_EQ(uvhttp_static_create(&config, &g_static_ctx), UVHTTP_OK);

        loop_ = uv_loop_new();
        ASSERT_NE(loop_, nullptr);
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        uvhttp_router_t* router = nullptr;
        ASSERT_EQ(uvhttp_router_new(&router), UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/small.txt", StaticHandler),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_router_add_route(router, "/large.bin", StaticHandler),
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
        if (loop_) {
            /* The sendfile path uses libuv's threadpool: closing before its
             * completion is posted frees loop->wq_mutex under the worker. */
            ASSERT_EQ(uvhttp_test_drain_and_close(loop_), 0);
            uvhttp_free(loop_);
            loop_ = nullptr;
        }
        if (g_static_ctx) {
            uvhttp_static_free(g_static_ctx);
            g_static_ctx = nullptr;
        }
        for (const char* name :
             {"small.txt", "small.txt.gz", "large.bin", "large.bin.gz"}) {
            unlink((dir_ + "/" + name).c_str());
        }
        if (!dir_.empty()) {
            rmdir(dir_.c_str());
        }
    }

    /* One request on a fresh connection; returns the raw header block and
     * fills body with exactly Content-Length bytes. */
    std::string Request(const char* path, const char* extra_headers,
                        std::string* body, const char* method = "GET") {
        int fd = ConnectTo(port_);
        EXPECT_GE(fd, 0);
        std::string req = std::string(method) + " " + path +
                          " HTTP/1.1\r\nHost: localhost\r\n" +
                          (extra_headers ? extra_headers : "") + "\r\n";
        EXPECT_EQ(send(fd, req.data(), req.size(), 0), (ssize_t)req.size());

        std::string raw;
        EXPECT_TRUE(ReadAtLeast(loop_, fd, &raw, 0));
        /* header terminator */
        for (int i = 0; i < 400 && HeaderEnd(raw) == std::string::npos; ++i) {
            EXPECT_TRUE(ReadAtLeast(loop_, fd, &raw, raw.size() + 1));
        }
        size_t hdr_end = HeaderEnd(raw);
        EXPECT_NE(hdr_end, std::string::npos);
        size_t want = hdr_end + DeclaredLength(raw);
        EXPECT_TRUE(ReadAtLeast(loop_, fd, &raw, want));
        if (body) {
            *body = raw.substr(hdr_end, want - hdr_end);
        }
        close(fd);
        return raw.substr(0, hdr_end);
    }

    std::string dir_;
    uv_loop_t* loop_ = nullptr;
    uvhttp_server_t* server_ = nullptr;
    int port_ = 0;
};

/* Expected pattern bytes for [offset, offset+len). */
std::string PatternSlice(size_t offset, size_t len, unsigned seed) {
    std::string out;
    for (size_t i = 0; i < len; ++i) {
        out.push_back(PatternByte(offset + i, seed));
    }
    return out;
}

}  // namespace

TEST_F(StaticRangeTest, SmallFileFullResponseUnchanged) {
    std::string body;
    std::string hdr = Request("/small.txt", nullptr, &body);
    EXPECT_NE(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;
    EXPECT_EQ(HeaderValue(hdr, "Accept-Ranges"), "bytes");
    EXPECT_EQ(body, PatternSlice(0, kSmallSize, 1));
}

/* A directory URL is canonical only with the trailing slash: the listing and
 * index links are relative to it. The server must redirect, not serve. */
TEST_F(StaticRangeTest, DirectoryWithoutTrailingSlashRedirects) {
    std::string sub = dir_ + "/sub";
    ASSERT_EQ(mkdir(sub.c_str(), 0755), 0);
    ASSERT_EQ(uvhttp_router_add_route(server_->router, "/sub", StaticHandler),
              UVHTTP_OK);
    ASSERT_EQ(uvhttp_router_add_route(server_->router, "/sub/", StaticHandler),
              UVHTTP_OK);

    std::string body;
    std::string hdr = Request("/sub", nullptr, &body);
    EXPECT_NE(hdr.find("HTTP/1.1 301"), std::string::npos) << hdr;
    EXPECT_EQ(HeaderValue(hdr, "Location"), "/sub/");

    std::string hdr2 = Request("/sub/", nullptr, &body);
    EXPECT_EQ(hdr2.find("HTTP/1.1 301"), std::string::npos) << hdr2;

    rmdir(sub.c_str());
}

/* The URL is percent-encoded on the wire: a file name with a space or
 * non-ASCII bytes must still be reachable. The router matches the encoded
 * path, the filesystem lookup uses the decoded one. */
TEST_F(StaticRangeTest, PercentEncodedFileNameIsServed) {
    WritePatternFile(dir_, "space name.txt", 700, 3);
    ASSERT_EQ(uvhttp_router_add_route(server_->router, "/space%20name.txt",
                                      StaticHandler),
              UVHTTP_OK);
    std::string body;
    std::string hdr = Request("/space%20name.txt", nullptr, &body);
    EXPECT_NE(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;
    EXPECT_EQ(body, PatternSlice(0, 700, 3));

    const char* utf8_name = "\xE4\xB8\xAD\xE6\x96\x87.txt"; /* 中文.txt */
    WritePatternFile(dir_, utf8_name, 600, 5);
    ASSERT_EQ(uvhttp_router_add_route(server_->router,
                                      "/%E4%B8%AD%E6%96%87.txt", StaticHandler),
              UVHTTP_OK);
    hdr = Request("/%E4%B8%AD%E6%96%87.txt", nullptr, &body);
    EXPECT_NE(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;
    EXPECT_EQ(body, PatternSlice(0, 600, 5));

    unlink((dir_ + "/space name.txt").c_str());
    unlink((dir_ + "/" + utf8_name).c_str());
}

/* '%2F' is data inside a segment, not a separator: it must not resolve to a
 * nested path. */
TEST_F(StaticRangeTest, EncodedSlashDoesNotBecomeSeparator) {
    ASSERT_EQ(mkdir((dir_ + "/sub").c_str(), 0755), 0);
    WritePatternFile(dir_ + "/sub", "file.txt", 300, 4);
    ASSERT_EQ(uvhttp_router_add_route(server_->router, "/sub%2Ffile.txt",
                                      StaticHandler),
              UVHTTP_OK);
    std::string body;
    std::string hdr = Request("/sub%2Ffile.txt", nullptr, &body);
    EXPECT_EQ(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;
    unlink((dir_ + "/sub/file.txt").c_str());
    rmdir((dir_ + "/sub").c_str());
}

/* Encoded traversal is rejected by the validator before the filesystem is
 * touched, even though the route matches the encoded path. */
TEST_F(StaticRangeTest, EncodedTraversalIsRejected) {
    ASSERT_EQ(uvhttp_router_add_route(server_->router, "/%2e%2e%2fetc%2fpasswd",
                                      StaticHandler),
              UVHTTP_OK);
    std::string body;
    std::string hdr = Request("/%2e%2e%2fetc%2fpasswd", nullptr, &body);
    EXPECT_EQ(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;
}

TEST_F(StaticRangeTest, PrecompressedVariantHonoursAcceptEncoding) {
    const std::string gz = "fake-gzip-payload";
    FILE* f = fopen((dir_ + "/small.txt.gz").c_str(), "wb");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(fwrite(gz.data(), 1, gz.size(), f), gz.size());
    fclose(f);
    const std::string plain = PatternSlice(0, kSmallSize, 1);

    std::string body;
    /* Advertised, wildcard and mixed-case gzip all select the .gz file. The
     * response must describe the decoded representation: text/plain plus
     * Content-Encoding: gzip, and Vary so caches key on the negotiation. */
    std::string hdr = Request("/small.txt", "Accept-Encoding: gzip\r\n", &body);
    EXPECT_EQ(body, gz);
    EXPECT_EQ(HeaderValue(hdr, "Content-Encoding"), "gzip");
    EXPECT_EQ(HeaderValue(hdr, "Content-Type"), "text/plain");
    EXPECT_EQ(HeaderValue(hdr, "Vary"), "Accept-Encoding");
    Request("/small.txt", "Accept-Encoding: GZIP\r\n", &body);
    EXPECT_EQ(body, gz);
    Request("/small.txt", "Accept-Encoding: *\r\n", &body);
    EXPECT_EQ(body, gz);

    /* q=0 refuses gzip; the more specific gzip entry beats the wildcard. */
    hdr = Request("/small.txt", "Accept-Encoding: gzip;q=0\r\n", &body);
    EXPECT_EQ(body, plain);
    EXPECT_EQ(HeaderValue(hdr, "Content-Encoding"), "");
    EXPECT_EQ(HeaderValue(hdr, "Vary"), "Accept-Encoding");
    Request("/small.txt", "Accept-Encoding: gzip;q=0, *\r\n", &body);
    EXPECT_EQ(body, plain);
    Request("/small.txt", "Accept-Encoding: br\r\n", &body);
    EXPECT_EQ(body, plain);
    Request("/small.txt", nullptr, &body);
    EXPECT_EQ(body, plain);

    /* A cache hit serves one variant but the URL still varies: Vary must
     * survive the LRU hit path. */
    hdr = Request("/small.txt", nullptr, &body);
    EXPECT_EQ(HeaderValue(hdr, "Vary"), "Accept-Encoding")
        << "cache hit dropped Vary";

    /* Without a .gz sibling the representation cannot vary. */
    unlink((dir_ + "/small.txt.gz").c_str());
    hdr = Request("/small.txt", "Accept-Encoding: gzip\r\n", &body);
    EXPECT_EQ(body, plain);
    EXPECT_EQ(HeaderValue(hdr, "Vary"), "");
}

/* The sendfile path (>64 KiB) must apply the same representation headers as
 * the buffered path; it used to serve the .gz bytes as application/gzip. */
TEST_F(StaticRangeTest, PrecompressedLargeFileHasEncodingAndOriginalType) {
    std::string gz;
    gz.reserve(100 * 1024);
    for (size_t i = 0; i < 100 * 1024; ++i) {
        gz.push_back(PatternByte(i, 9));
    }
    FILE* f = fopen((dir_ + "/large.bin.gz").c_str(), "wb");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(fwrite(gz.data(), 1, gz.size(), f), gz.size());
    fclose(f);

    std::string body;
    std::string hdr = Request("/large.bin", "Accept-Encoding: gzip\r\n", &body);
    EXPECT_EQ(body, gz);
    EXPECT_EQ(HeaderValue(hdr, "Content-Encoding"), "gzip");
    EXPECT_EQ(HeaderValue(hdr, "Content-Type"), "application/octet-stream");
    EXPECT_EQ(HeaderValue(hdr, "Vary"), "Accept-Encoding");

    unlink((dir_ + "/large.bin.gz").c_str());
}

TEST_F(StaticRangeTest, SmallFileRange) {
    std::string body;
    std::string hdr = Request("/small.txt", "Range: bytes=10-19\r\n", &body);
    EXPECT_NE(hdr.find("HTTP/1.1 206"), std::string::npos) << hdr;
    EXPECT_EQ(HeaderValue(hdr, "Content-Range"), "bytes 10-19/1000");
    EXPECT_EQ(HeaderValue(hdr, "Content-Length"), "10");
    EXPECT_EQ(body, PatternSlice(10, 10, 1));
}

TEST_F(StaticRangeTest, LargeFileRangeUsesSendfilePath) {
    std::string body;
    std::string hdr = Request("/large.bin", "Range: bytes=1000-1999\r\n", &body);
    EXPECT_NE(hdr.find("HTTP/1.1 206"), std::string::npos) << hdr;
    char expect_cr[64];
    snprintf(expect_cr, sizeof(expect_cr), "bytes 1000-1999/%zu", kLargeSize);
    EXPECT_EQ(HeaderValue(hdr, "Content-Range"), expect_cr);
    EXPECT_EQ(body, PatternSlice(1000, 1000, 2));
}

TEST_F(StaticRangeTest, SuffixRange) {
    std::string body;
    std::string hdr = Request("/large.bin", "Range: bytes=-100\r\n", &body);
    EXPECT_NE(hdr.find("HTTP/1.1 206"), std::string::npos) << hdr;
    char expect_cr[64];
    snprintf(expect_cr, sizeof(expect_cr), "bytes %zu-%zu/%zu", kLargeSize - 100,
             kLargeSize - 1, kLargeSize);
    EXPECT_EQ(HeaderValue(hdr, "Content-Range"), expect_cr);
    EXPECT_EQ(body, PatternSlice(kLargeSize - 100, 100, 2));
}

TEST_F(StaticRangeTest, OpenEndedRange) {
    std::string body;
    char range[64];
    snprintf(range, sizeof(range), "Range: bytes=%zu-\r\n", kLargeSize - 10);
    std::string hdr = Request("/large.bin", range, &body);
    EXPECT_NE(hdr.find("HTTP/1.1 206"), std::string::npos) << hdr;
    EXPECT_EQ(body, PatternSlice(kLargeSize - 10, 10, 2));
}

TEST_F(StaticRangeTest, UnsatisfiableRangeIs416) {
    std::string body;
    std::string hdr =
        Request("/small.txt", "Range: bytes=5000-\r\n", &body);
    EXPECT_NE(hdr.find("HTTP/1.1 416"), std::string::npos) << hdr;
    EXPECT_EQ(HeaderValue(hdr, "Content-Range"), "bytes */1000");
    EXPECT_TRUE(body.empty());
}

TEST_F(StaticRangeTest, IfRangeHonoursMatchingEtag) {
    std::string hdr = Request("/small.txt", nullptr, nullptr);
    std::string etag = HeaderValue(hdr, "ETag");
    ASSERT_FALSE(etag.empty());

    std::string if_range = "Range: bytes=0-3\r\nIf-Range: " + etag + "\r\n";
    std::string body;
    hdr = Request("/small.txt", if_range.c_str(), &body);
    fprintf(stderr, "DEBUG etag=[%s] second=[%s]\n", etag.c_str(), hdr.c_str());
    EXPECT_NE(hdr.find("HTTP/1.1 206"), std::string::npos) << hdr;
    EXPECT_EQ(body, PatternSlice(0, 4, 1));
}

TEST_F(StaticRangeTest, IfRangeMismatchServesFull) {
    std::string body;
    std::string hdr = Request(
        "/small.txt",
        "Range: bytes=0-3\r\nIf-Range: \"stale-validator\"\r\n", &body);
    EXPECT_NE(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;
    EXPECT_EQ(body, PatternSlice(0, kSmallSize, 1));
}

TEST_F(StaticRangeTest, InvalidAndMultiRangeAreIgnored) {
    std::string body;
    std::string hdr = Request("/small.txt", "Range: bytes=abc\r\n", &body);
    EXPECT_NE(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;

    hdr = Request("/small.txt", "Range: bytes=0-1,3-4\r\n", &body);
    EXPECT_NE(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;
    EXPECT_EQ(body, PatternSlice(0, kSmallSize, 1));
}

/* Pure parser unit tests (work in every configuration). */
TEST(RangeParserTest, ParsesSingleRangeForms) {
    size_t off = 0, len = 0;
    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-9", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_SATISFIABLE);
    EXPECT_EQ(off, 0u);
    EXPECT_EQ(len, 10u);

    EXPECT_EQ(uvhttp_static_parse_range("bytes=90-", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_SATISFIABLE);
    EXPECT_EQ(off, 90u);
    EXPECT_EQ(len, 10u);

    EXPECT_EQ(uvhttp_static_parse_range("bytes=-30", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_SATISFIABLE);
    EXPECT_EQ(off, 70u);
    EXPECT_EQ(len, 30u);

    /* end clamps to size-1 */
    EXPECT_EQ(uvhttp_static_parse_range("bytes=90-500", nullptr, nullptr, 0,
                                        100, &off, &len),
              UVHTTP_RANGE_SATISFIABLE);
    EXPECT_EQ(len, 10u);
}

TEST(RangeParserTest, RejectsOrFlagsBadRanges) {
    size_t off = 0, len = 0;
    EXPECT_EQ(uvhttp_static_parse_range(nullptr, nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_NONE);
    EXPECT_EQ(uvhttp_static_parse_range("items=0-1", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_NONE);
    EXPECT_EQ(uvhttp_static_parse_range("bytes=5-2", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_NONE);
    EXPECT_EQ(uvhttp_static_parse_range("bytes=100-", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_UNSATISFIABLE);
    EXPECT_EQ(uvhttp_static_parse_range("bytes=-0", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_UNSATISFIABLE);
    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-0", nullptr, nullptr, 0, 0,
                                        &off, &len),
              UVHTTP_RANGE_UNSATISFIABLE);
}

/* Numeric edges of the parser: a size that overflows size_t is rejected as
 * NONE (not wrapped into a bogus offset), whitespace after "bytes=" and
 * around the spec is tolerated, and a suffix longer than the file is the
 * whole file. */
TEST(RangeParserTest, NumericEdgesAndWhitespace) {
    size_t off = 0, len = 0;
    EXPECT_EQ(uvhttp_static_parse_range("bytes= 0-9", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_SATISFIABLE);
    EXPECT_EQ(off, 0u);
    EXPECT_EQ(len, 10u);

    EXPECT_EQ(uvhttp_static_parse_range("bytes=10-19 ", nullptr, nullptr, 0,
                                        100, &off, &len),
              UVHTTP_RANGE_SATISFIABLE);
    EXPECT_EQ(off, 10u);

    /* suffix longer than the file: the whole file */
    EXPECT_EQ(uvhttp_static_parse_range("bytes=-500", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_SATISFIABLE);
    EXPECT_EQ(off, 0u);
    EXPECT_EQ(len, 100u);

    /* overflow in start or end: rejected, never wrapped */
    EXPECT_EQ(uvhttp_static_parse_range("bytes=99999999999999999999999-",
                                        nullptr, nullptr, 0, 100, &off, &len),
              UVHTTP_RANGE_NONE);
    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-99999999999999999999999",
                                        nullptr, nullptr, 0, 100, &off, &len),
              UVHTTP_RANGE_NONE);

    /* a "-" with neither side is not a range at all */
    EXPECT_EQ(uvhttp_static_parse_range("bytes=-", nullptr, nullptr, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_NONE);

    /* multi-range is ignored (RFC allows serving the full representation) */
    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-1,5-6", nullptr, nullptr, 0,
                                        100, &off, &len),
              UVHTTP_RANGE_NONE);
}

/* If-Range: a weak ETag never satisfies it, even when it equals the resource
 * ETag; a date matches only the exact Last-Modified second. */
TEST(RangeParserTest, IfRangeRequiresStrongEtagOrExactDate) {
    size_t off = 0, len = 0;
    const char* etag = "\"abc\"";
    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-9", "\"abc\"", etag, 0, 100,
                                        &off, &len),
              UVHTTP_RANGE_SATISFIABLE);

    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-9", "W/\"abc\"", "\"abc\"",
                                        0, 100, &off, &len),
              UVHTTP_RANGE_NONE);
    /* a weak resource etag never satisfies If-Range either */
    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-9", "\"abc\"", "W/\"abc\"",
                                        0, 100, &off, &len),
              UVHTTP_RANGE_NONE);

    time_t lm = 1768479600; /* 2026-01-15 12:20:00 GMT */
    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-9", "Thu, 15 Jan 2026 12:20:00 GMT",
                                        etag, lm, 100, &off, &len),
              UVHTTP_RANGE_SATISFIABLE);
    EXPECT_EQ(uvhttp_static_parse_range("bytes=0-9", "Thu, 15 Jan 2026 12:20:01 GMT",
                                        etag, lm, 100, &off, &len),
              UVHTTP_RANGE_NONE);
}

#endif /* UVHTTP_FEATURE_STATIC_FILES */

/* The listing HTML buffer is sized from the entries, but the header embeds
 * the escaped request path twice. A truncated snprintf returns the would-be
 * length, so a long escaped path made the next write use a wrapped (huge)
 * size and overflow the heap. */
class StaticRangeListingTest : public StaticRangeTest {
   protected:
    StaticRangeListingTest() {
        enable_listing_ = 1;
    }
};

TEST_F(StaticRangeListingTest, LongEscapedPathDoesNotOverflow) {
    const std::string amp255(255, '&');
    ASSERT_EQ(mkdir((dir_ + "/" + amp255).c_str(), 0755), 0);
    ASSERT_EQ(mkdir((dir_ + "/" + amp255 + "/" + amp255).c_str(), 0755), 0);
    ASSERT_EQ(uvhttp_router_add_route(server_->router, "/*", StaticHandler),
              UVHTTP_OK);

    std::string body;
    const std::string odd_path = "/" + amp255 + "/" + amp255 + "/";
    std::string hdr = Request(odd_path.c_str(), nullptr, &body);
    EXPECT_NE(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;

    rmdir((dir_ + "/" + amp255 + "/" + amp255).c_str());
    rmdir((dir_ + "/" + amp255).c_str());
}

/* RFC 9110 §13.2.2: If-Match (strong) and If-Unmodified-Since are evaluated
 * before If-None-Match/If-Modified-Since, and a failure is a 412. */
TEST_F(StaticRangeTest, PreconditionsProduce412) {
    std::string body;
    std::string hdr = Request("/small.txt", nullptr, &body);
    std::string etag = HeaderValue(hdr, "ETag");
    ASSERT_FALSE(etag.empty()) << hdr;

    /* A matching If-Match keeps serving. */
    hdr = Request("/small.txt", ("If-Match: " + etag + "\r\n").c_str(), &body);
    EXPECT_NE(hdr.find("HTTP/1.1 200"), std::string::npos) << hdr;

    /* A stale If-Match fails (small.txt is cached by now: cache path). */
    hdr = Request("/small.txt", "If-Match: \"stale\"\r\n", &body);
    EXPECT_NE(hdr.find("HTTP/1.1 412"), std::string::npos) << hdr;

    /* A stale If-Unmodified-Since fails (sendfile path). */
    hdr = Request("/large.bin",
                  "If-Unmodified-Since: Thu, 01 Jan 1970 00:00:00 GMT\r\n",
                  &body);
    EXPECT_NE(hdr.find("HTTP/1.1 412"), std::string::npos) << hdr;
}

/* RFC 9110 §13.1.2: a matching If-None-Match is 304 for GET/HEAD but a
 * failed precondition (412) for any other method. */
TEST_F(StaticRangeTest, IfNoneMatchOnPostIs412) {
    std::string body;
    std::string hdr = Request("/small.txt", nullptr, &body);
    std::string etag = HeaderValue(hdr, "ETag");
    ASSERT_FALSE(etag.empty()) << hdr;
    const std::string inm = "If-None-Match: " + etag + "\r\n";

    hdr = Request("/small.txt", inm.c_str(), &body, "POST");
    EXPECT_NE(hdr.find("HTTP/1.1 412"), std::string::npos) << hdr;

    hdr = Request("/small.txt", inm.c_str(), &body);
    EXPECT_NE(hdr.find("HTTP/1.1 304"), std::string::npos) << hdr;
}
