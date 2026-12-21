/*
 * Streaming multipart/form-data parser (RFC 7578).
 * The parser must give identical results for any chunk split, including
 * splits inside the boundary delimiter.
 */

#include <gtest/gtest.h>

#include "uvhttp_multipart.h"

#include <string>
#include <vector>

namespace {

struct Part {
    std::string name;
    std::string filename; /* empty = none */
    std::string content_type;
    std::string data;
    bool ended = false;
};

std::vector<Part> g_parts;
std::string g_error;

void OnPartBegin(const char* name, const char* filename,
                 const char* content_type, void* ud) {
    (void)ud;
    g_parts.push_back(Part{name, filename ? filename : "",
                           content_type ? content_type : "", "", false});
}

int OnPartData(const char* data, size_t length, void* ud) {
    (void)ud;
    g_parts.back().data.append(data, length);
    return 0;
}

void OnPartEnd(void* ud) {
    (void)ud;
    g_parts.back().ended = true;
}

void OnError(const char* reason, void* ud) {
    (void)ud;
    g_error = reason;
}

const uvhttp_multipart_callbacks_t kCallbacks = {
    OnPartBegin, OnPartData, OnPartEnd, OnError};

const char kBoundary[] = "----uvhttpBoundary7MA4YWxkTrZu0gW";

std::string BuildBody() {
    std::string b;
    b += "--";
    b += kBoundary;
    b += "\r\nContent-Disposition: form-data; name=\"field1\"\r\n\r\n";
    b += "value1";
    b += "\r\n--";
    b += kBoundary;
    b += "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"hello.txt\"\r\n";
    b += "Content-Type: text/plain\r\n\r\n";
    b += "line1\r\nline2\r\n--not-a-boundary\r\n"; /* CRLFs that are data */
    b += "\r\n--";
    b += kBoundary;
    b += "\r\nContent-Disposition: form-data; name=\"empty\"\r\n\r\n";
    b += "\r\n--";
    b += kBoundary;
    b += "--\r\n";
    return b;
}

std::string ContentType() {
    return std::string("multipart/form-data; boundary=") + kBoundary;
}

/* Feeds the whole body in fixed-size chunks (chunk == 0: byte by byte). */
std::vector<Part> Parse(const std::string& body, size_t chunk) {
    g_parts.clear();
    g_error.clear();
    uvhttp_multipart_parser_t parser;
    EXPECT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(),
                                    &kCallbacks, nullptr),
              UVHTTP_OK);
    size_t step = chunk == 0 ? 1 : chunk;
    for (size_t off = 0; off < body.size(); off += step) {
        size_t n = body.size() - off < step ? body.size() - off : step;
        EXPECT_EQ(uvhttp_multipart_feed(&parser, body.data() + off, n), 0);
    }
    EXPECT_EQ(uvhttp_multipart_finish(&parser), UVHTTP_OK) << g_error;
    uvhttp_multipart_cleanup(&parser);
    return g_parts;
}

}  // namespace

TEST(MultipartTest, ParsesFieldFileAndEmptyPart) {
    std::vector<Part> parts = Parse(BuildBody(), 0);
    ASSERT_EQ(parts.size(), 3u);

    EXPECT_EQ(parts[0].name, "field1");
    EXPECT_EQ(parts[0].filename, "");
    EXPECT_EQ(parts[0].data, "value1");
    EXPECT_EQ(parts[0].content_type, "");
    EXPECT_TRUE(parts[0].ended);

    EXPECT_EQ(parts[1].name, "file");
    EXPECT_EQ(parts[1].filename, "hello.txt");
    EXPECT_EQ(parts[1].content_type, "text/plain");
    EXPECT_EQ(parts[1].data, "line1\r\nline2\r\n--not-a-boundary\r\n");
    EXPECT_TRUE(parts[1].ended);

    EXPECT_EQ(parts[2].name, "empty");
    EXPECT_EQ(parts[2].data, "");
    EXPECT_TRUE(parts[2].ended);
}

/* RFC 2046 §5.1.1: the boundary delimiter line may carry transport-padding
 * (LWSP) between the boundary and the CRLF. Gateways that re-wrap lines emit
 * it, and it must not leak into the next part's headers. */
TEST(MultipartTest, BoundaryLineTransportPaddingIsAccepted) {
    const std::string b = std::string(kBoundary);
    std::string body;
    body += "--" + b + " \t\r\n";
    body += "Content-Disposition: form-data; name=\"padded\"\r\n\r\n";
    body += "data";
    body += "\r\n--" + b + "  \r\n";
    body += "Content-Disposition: form-data; name=\"second\"\r\n\r\n";
    body += "two";
    body += "\r\n--" + b + "--\r\n";

    for (size_t chunk : {0u, 1u, 5u, 64u}) {
        std::vector<Part> parts = Parse(body, chunk);
        ASSERT_EQ(parts.size(), 2u) << "chunk " << chunk;
        EXPECT_EQ(parts[0].name, "padded");
        EXPECT_EQ(parts[0].data, "data");
        EXPECT_EQ(parts[1].name, "second");
        EXPECT_EQ(parts[1].data, "two");
    }
}

/* Every split point is exercised: one-byte feeds, plus a range of chunk
 * sizes around the delimiter length. Results must be identical. */
TEST(MultipartTest, AnyChunkingGivesSameResult) {
    const std::string body = BuildBody();
    const std::vector<Part> reference = Parse(body, (size_t)body.size());

    for (size_t chunk : {1u, 2u, 3u, 5u, 7u, 13u, 64u, 71u, 73u, 74u, 75u,
                         100u, 256u}) {
        g_parts.clear();
        g_error.clear();
        uvhttp_multipart_parser_t parser;
        ASSERT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(),
                                        &kCallbacks, nullptr),
                  UVHTTP_OK);
        for (size_t off = 0; off < body.size(); off += chunk) {
            size_t n = body.size() - off < chunk ? body.size() - off : chunk;
            ASSERT_EQ(uvhttp_multipart_feed(&parser, body.data() + off, n), 0);
        }
        ASSERT_EQ(uvhttp_multipart_finish(&parser), UVHTTP_OK) << g_error;
        uvhttp_multipart_cleanup(&parser);

        ASSERT_EQ(g_parts.size(), reference.size()) << "chunk=" << chunk;
        for (size_t i = 0; i < reference.size(); ++i) {
            EXPECT_EQ(g_parts[i].name, reference[i].name) << "chunk=" << chunk;
            EXPECT_EQ(g_parts[i].filename, reference[i].filename);
            EXPECT_EQ(g_parts[i].content_type, reference[i].content_type);
            EXPECT_EQ(g_parts[i].data, reference[i].data) << "chunk=" << chunk;
            EXPECT_TRUE(g_parts[i].ended);
        }
    }
}

TEST(MultipartTest, ToleratesPreambleAndEpilogue) {
    std::string body = "preamble text\r\n" + BuildBody() + "epilogue";
    std::vector<Part> parts = Parse(body, 3);
    ASSERT_EQ(parts.size(), 3u);
    EXPECT_EQ(parts[1].data, "line1\r\nline2\r\n--not-a-boundary\r\n");
}

TEST(MultipartTest, QuotedFilenameWithEscapes) {
    std::string body;
    body += "--";
    body += kBoundary;
    body += "\r\nContent-Disposition: form-data; name=\"f\"; filename=\"a \\\"b\\\".txt\"\r\n\r\n";
    body += "x";
    body += "\r\n--";
    body += kBoundary;
    body += "--\r\n";
    std::vector<Part> parts = Parse(body, 5);
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0].filename, "a \"b\".txt");
    EXPECT_EQ(parts[0].data, "x");
}

/* RFC 2045 allows a parameter value to be a token instead of a quoted
 * string. The token ends at the header line, not at the end of the whole
 * header block: without that, "name=field" swallows the CRLF and every
 * following header line. */
TEST(MultipartTest, UnquotedParameterValueStopsAtHeaderLineEnd) {
    std::string body;
    body += "--";
    body += kBoundary;
    body += "\r\nContent-Disposition: form-data; name=field\r\n\r\n";
    body += "value";
    body += "\r\n--";
    body += kBoundary;
    body += "--\r\n";
    std::vector<Part> parts = Parse(body, 0);
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0].name, "field");
    EXPECT_EQ(parts[0].data, "value");
}

/* A quoted parameter value may itself contain ';' and text shaped like
 * another parameter. The parameter scan must not step inside a quoted
 * string: with "name=\"a; filename=b\"" the filename lookup otherwise finds
 * the ';' inside the name and the plain field is announced as a file
 * upload. */
TEST(MultipartTest, ParameterScanSkipsQuotedValues) {
    std::string body;
    body += "--";
    body += kBoundary;
    body += "\r\nContent-Disposition: form-data; name=\"a; filename=b\"\r\n\r\n";
    body += "x";
    body += "\r\n--";
    body += kBoundary;
    body += "--\r\n";
    std::vector<Part> parts = Parse(body, 0);
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0].name, "a; filename=b");
    EXPECT_EQ(parts[0].filename, "") << "名里的 '; filename=b' 不是参数";
    EXPECT_EQ(parts[0].data, "x");
}

TEST(MultipartTest, BinaryDataWithNulBytes) {
    std::string body;
    body += "--";
    body += kBoundary;
    body += "\r\nContent-Disposition: form-data; name=\"bin\"; filename=\"b.bin\"\r\n\r\n";
    std::string binary("\x00\x01\x02\r\n\x00\xff\r\n", 10);
    body += binary;
    body += "\r\n--";
    body += kBoundary;
    body += "--\r\n";
    std::vector<Part> parts = Parse(body, 7);
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_EQ(parts[0].data, binary);
}

TEST(MultipartTest, TruncatedBodyFails) {
    std::string body = BuildBody();
    body.resize(body.size() / 2);
    g_parts.clear();
    g_error.clear();
    uvhttp_multipart_parser_t parser;
    ASSERT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(),
                                    &kCallbacks, nullptr),
              UVHTTP_OK);
    uvhttp_multipart_feed(&parser, body.data(), body.size());
    EXPECT_EQ(uvhttp_multipart_finish(&parser), UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(parser.state, UVHTTP_MULTIPART_STATE_ERROR);
    EXPECT_FALSE(g_error.empty());
    uvhttp_multipart_cleanup(&parser);
}

TEST(MultipartTest, RejectsBadContentType) {
    uvhttp_multipart_parser_t parser;
    EXPECT_EQ(uvhttp_multipart_init(&parser, "application/json", &kCallbacks,
                                    nullptr),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_multipart_init(&parser, "multipart/form-data",
                                    &kCallbacks, nullptr),
              UVHTTP_ERROR_INVALID_PARAM);
    EXPECT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(), nullptr,
                                    nullptr),
              UVHTTP_ERROR_INVALID_PARAM);
}

TEST(MultipartTest, CallbackAbortStopsParsing) {
    g_parts.clear();
    g_error.clear();
    uvhttp_multipart_parser_t parser;
    ASSERT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(),
                                    &kCallbacks, nullptr),
              UVHTTP_OK);
    /* Abort on the first data byte. */
    g_parts.clear();
    auto aborting = kCallbacks;
    aborting.on_part_data = [](const char*, size_t, void*) { return 1; };
    ASSERT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(), &aborting,
                                    nullptr),
              UVHTTP_OK);
    const std::string body = BuildBody();
    int rc = uvhttp_multipart_feed(&parser, body.data(), body.size());
    EXPECT_NE(rc, 0);
    EXPECT_EQ(parser.state, UVHTTP_MULTIPART_STATE_ERROR);
    EXPECT_FALSE(g_error.empty());
    uvhttp_multipart_cleanup(&parser);
}

/* Boundary validation at init: empty, over-long, and control characters are
 * rejected before any byte is parsed (the delimiter is built from it). */
TEST(MultipartTest, RejectsInvalidBoundaries) {
    uvhttp_multipart_parser_t parser;
    EXPECT_EQ(uvhttp_multipart_init(
                  &parser, "multipart/form-data; boundary=", &kCallbacks, nullptr),
              UVHTTP_ERROR_INVALID_PARAM)
        << "empty boundary";
    EXPECT_EQ(uvhttp_multipart_init(
                  &parser, "multipart/form-data; boundary=\"\"", &kCallbacks,
                  nullptr),
              UVHTTP_ERROR_INVALID_PARAM);

    std::string too_long = "multipart/form-data; boundary=";
    too_long.append(UVHTTP_MULTIPART_BOUNDARY_MAX + 1, 'a');
    EXPECT_EQ(uvhttp_multipart_init(&parser, too_long.c_str(), &kCallbacks,
                                    nullptr),
              UVHTTP_ERROR_INVALID_PARAM)
        << "boundary longer than UVHTTP_MULTIPART_BOUNDARY_MAX";

    std::string max_ok = "multipart/form-data; boundary=";
    max_ok.append(UVHTTP_MULTIPART_BOUNDARY_MAX, 'a');
    EXPECT_EQ(uvhttp_multipart_init(&parser, max_ok.c_str(), &kCallbacks,
                                    nullptr),
              UVHTTP_OK)
        << "exactly the maximum length is legal";
    uvhttp_multipart_cleanup(&parser);

    EXPECT_EQ(uvhttp_multipart_init(
                  &parser, "multipart/form-data; boundary=ab\tc", &kCallbacks,
                  nullptr),
              UVHTTP_ERROR_INVALID_PARAM)
        << "control character in boundary";
}

/* A boundary that is a prefix of a data line is not a delimiter: the parser
 * must require the full delimiter, not just its first bytes. Per RFC 2046 the
 * line after a delimiter is either a part header block or "--" (close), so
 * the prefix line is malformed and the parse fails instead of silently
 * splitting the part. */
TEST(MultipartTest, BoundaryPrefixInDataIsNotADelimiter) {
    std::string prefix(kBoundary);
    prefix += "EXTRA";
    std::string body;
    body += "--";
    body += kBoundary;
    body += "\r\nContent-Disposition: form-data; name=\"f\"\r\n\r\n";
    body += "line\r\n--";
    body += prefix;
    body += "\r\ntail";
    body += "\r\n--";
    body += kBoundary;
    body += "--\r\n";
    g_parts.clear();
    g_error.clear();
    uvhttp_multipart_parser_t parser;
    ASSERT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(),
                                    &kCallbacks, nullptr),
              UVHTTP_OK);
    int rc = 0;
    for (size_t off = 0; off < body.size() && rc == 0; off += 7) {
        size_t n = body.size() - off < 7 ? body.size() - off : 7;
        rc = uvhttp_multipart_feed(&parser, body.data() + off, n);
    }
    EXPECT_NE(rc, 0) << "a boundary prefix followed by a header line is not a "
                       "valid delimiter line";
    EXPECT_EQ(g_error, std::string("malformed boundary line"));
    /* Whatever the part data captured, it must not have been split into a
     * second part by the prefix. */
    EXPECT_LE(g_parts.size(), 1u);
    if (!g_parts.empty()) {
        EXPECT_EQ(g_parts[0].data.find(prefix), std::string::npos)
            << "prefix must not have been consumed as the delimiter";
    }
    uvhttp_multipart_cleanup(&parser);
}

/* A malformed part header block must fail with an error, not silently skip
 * the part: missing Content-Disposition, missing name, or an oversized
 * header block are the three ways an upload can be junk. */
TEST(MultipartTest, PartWithoutContentDispositionFails) {
    std::string body = std::string("--") + kBoundary +
                       "\r\nX-Other: v\r\n\r\ndata\r\n--" + kBoundary +
                       "--\r\n";
    g_parts.clear();
    g_error.clear();
    uvhttp_multipart_parser_t parser;
    ASSERT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(),
                                    &kCallbacks, nullptr),
              UVHTTP_OK);
    EXPECT_NE(uvhttp_multipart_feed(&parser, body.data(), body.size()), 0);
    EXPECT_EQ(parser.state, UVHTTP_MULTIPART_STATE_ERROR);
    EXPECT_EQ(g_error, "part without Content-Disposition");
    uvhttp_multipart_cleanup(&parser);
}

TEST(MultipartTest, PartWithoutFormFieldNameFails) {
    std::string body = std::string("--") + kBoundary +
                       "\r\nContent-Disposition: form-data\r\n\r\ndata\r\n--" +
                       kBoundary + "--\r\n";
    g_parts.clear();
    g_error.clear();
    uvhttp_multipart_parser_t parser;
    ASSERT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(),
                                    &kCallbacks, nullptr),
              UVHTTP_OK);
    EXPECT_NE(uvhttp_multipart_feed(&parser, body.data(), body.size()), 0);
    EXPECT_EQ(parser.state, UVHTTP_MULTIPART_STATE_ERROR);
    EXPECT_EQ(g_error, "part without a form field name");
    uvhttp_multipart_cleanup(&parser);
}

TEST(MultipartTest, PartHeadersOverLimitFails) {
    std::string body = std::string("--") + kBoundary + "\r\nX-Pad: ";
    body.append(UVHTTP_MULTIPART_HEADER_MAX, 'a');
    body += "\r\n\r\ndata\r\n--";
    body += kBoundary;
    body += "--\r\n";
    g_parts.clear();
    g_error.clear();
    uvhttp_multipart_parser_t parser;
    ASSERT_EQ(uvhttp_multipart_init(&parser, ContentType().c_str(),
                                    &kCallbacks, nullptr),
              UVHTTP_OK);
    EXPECT_NE(uvhttp_multipart_feed(&parser, body.data(), body.size()), 0);
    EXPECT_EQ(parser.state, UVHTTP_MULTIPART_STATE_ERROR);
    EXPECT_EQ(g_error, "part headers too large");
    uvhttp_multipart_cleanup(&parser);
}
