/*
 * Streaming multipart/form-data parser (RFC 7578).
 *
 * The parser is a byte-level state machine. Part data is matched against the
 * delimiter "\r\n--" + boundary one byte at a time, but a memchr fast path
 * skips runs that cannot start a delimiter, so a chunk normally costs one
 * scan plus one callback, independent of the boundary length.
 *
 * The body is treated as if preceded by "\r\n" (matched starts at 2), which
 * makes the very first boundary "--boundary" match without special casing.
 */

#include "uvhttp_multipart.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

enum {
    MATCH_NO_BOUNDARY = 0,
    MATCH_BOUNDARY = 1,
    MATCH_ABORT = -1
};

static void set_error(uvhttp_multipart_parser_t* p, const char* reason) {
    if (p->state == UVHTTP_MULTIPART_STATE_ERROR) {
        return;
    }
    p->state = UVHTTP_MULTIPART_STATE_ERROR;
    if (p->callbacks.on_error) {
        p->callbacks.on_error(reason, p->user_data);
    }
}

/* Copy a parameter value (quoted or token) starting at q. Returns 0 on
 * success, -2 when it does not fit. */
static int copy_param_value(const char* q, char* out, size_t out_size) {
    size_t n = 0;
    if (*q == '"') {
        q++;
        while (*q && *q != '"') {
            char c = *q++;
            if (c == '\\' && *q) {
                c = *q++;
            }
            if (n + 1 >= out_size) {
                return -2;
            }
            out[n++] = c;
        }
    } else {
        const char* start = q;
        /* The value lives inside one header line: a token ends at the next
         * parameter (';') or at the line end. Stopping only at ';' made the
         * last parameter swallow the CRLF and every following header line. */
        while (*q && *q != ';' && *q != '\r' && *q != '\n') {
            q++;
        }
        while (q > start && (q[-1] == ' ' || q[-1] == '\t')) {
            q--;
        }
        n = (size_t)(q - start);
        if (n + 1 > out_size) {
            return -2;
        }
        memcpy(out, start, n);
    }
    out[n] = '\0';
    return 0;
}

/* Next ';' that separates parameters, skipping quoted strings: a quoted
 * value may contain ';' and text shaped like another parameter, and treating
 * those as separators would let a form field name inject a filename. */
static const char* next_param_sep(const char* s) {
    while (*s) {
        if (*s == '"') {
            s++;
            while (*s && *s != '"') {
                if (*s == '\\' && s[1]) {
                    s++;
                }
                s++;
            }
            if (*s == '"') {
                s++;
            }
        } else if (*s == ';') {
            return s;
        } else {
            s++;
        }
    }
    return NULL;
}

/* Find "; param=..." (case-insensitive) in a header value. Returns 0 when
 * copied, -1 when absent, -2 when the value does not fit. */
static int parse_param(const char* value, const char* param, char* out,
                       size_t out_size) {
    if (!value) {
        return -1;
    }
    size_t plen = strlen(param);
    const char* seg = next_param_sep(value);
    while (seg) {
        seg++;
        while (*seg == ' ' || *seg == '\t') {
            seg++;
        }
        if (strncasecmp(seg, param, plen) == 0) {
            const char* q = seg + plen;
            while (*q == ' ' || *q == '\t') {
                q++;
            }
            if (*q == '=') {
                q++;
                while (*q == ' ' || *q == '\t') {
                    q++;
                }
                return copy_param_value(q, out, out_size);
            }
        }
        seg = next_param_sep(seg);
    }
    return -1;
}

/* Return the value of a header line ("Name: value") inside the part header
 * block, or NULL. */
static const char* find_part_header(const char* hdr, const char* name) {
    size_t n = strlen(name);
    const char* line = hdr;
    while (line && *line) {
        const char* eol = strstr(line, "\r\n");
        size_t len = eol ? (size_t)(eol - line) : strlen(line);
        if (len > n && strncasecmp(line, name, n) == 0 && line[n] == ':') {
            const char* v = line + n + 1;
            while (*v == ' ' || *v == '\t') {
                v++;
            }
            return v;
        }
        line = eol ? eol + 2 : NULL;
    }
    return NULL;
}

static void end_part(uvhttp_multipart_parser_t* p) {
    if (!p->in_part) {
        return;
    }
    p->in_part = 0;
    if (p->callbacks.on_part_end) {
        p->callbacks.on_part_end(p->user_data);
    }
}

/* Parse the accumulated header block and announce the part. Returns 0 or
 * non-zero when the parse failed (error already reported). */
static int begin_part(uvhttp_multipart_parser_t* p) {
    char name[256];
    char filename[256];
    char ctype[128];
    const char* disp = find_part_header(p->header, "Content-Disposition");
    if (!disp) {
        set_error(p, "part without Content-Disposition");
        return 1;
    }
    if (parse_param(disp, "name", name, sizeof(name)) != 0) {
        set_error(p, "part without a form field name");
        return 1;
    }
    int has_filename = parse_param(disp, "filename", filename,
                                   sizeof(filename)) == 0;
    const char* ct = find_part_header(p->header, "Content-Type");
    if (ct) {
        size_t n = 0;
        while (ct[n] && ct[n] != '\r' && n + 1 < sizeof(ctype)) {
            ctype[n] = ct[n];
            n++;
        }
        ctype[n] = '\0';
    }
    p->in_part = 1;
    p->callbacks.on_part_begin(name, has_filename ? filename : NULL,
                              ct ? ctype : NULL, p->user_data);
    return 0;
}

/* Run the delimiter matcher over data[*i..len). When emit is set, bytes that
 * cannot be part of the delimiter are delivered as part data. */
static int run_matcher(uvhttp_multipart_parser_t* p, const char* data,
                       size_t* i, size_t len, int emit) {
    while (*i < len) {
        if (p->matched == 0) {
            const char* cr = memchr(data + *i, '\r', len - *i);
            if (!cr) {
                if (emit && len - *i > 0 &&
                    p->callbacks.on_part_data(data + *i, len - *i,
                                              p->user_data) != 0) {
                    return MATCH_ABORT;
                }
                *i = len;
                return MATCH_NO_BOUNDARY;
            }
            size_t n = (size_t)(cr - (data + *i));
            if (emit && n > 0 &&
                p->callbacks.on_part_data(data + *i, n, p->user_data) != 0) {
                return MATCH_ABORT;
            }
            *i += n + 1;
            p->matched = 1;
        } else {
            char c = data[*i];
            if (c == p->delimiter[p->matched]) {
                p->matched++;
                (*i)++;
                if (p->matched == p->delimiter_len) {
                    p->matched = 0;
                    return MATCH_BOUNDARY;
                }
            } else {
                if (emit && p->callbacks.on_part_data(p->delimiter,
                                                      p->matched,
                                                      p->user_data) != 0) {
                    return MATCH_ABORT;
                }
                p->matched = 0;
            }
        }
    }
    return MATCH_NO_BOUNDARY;
}

uvhttp_error_t uvhttp_multipart_init(uvhttp_multipart_parser_t* parser,
                                     const char* content_type,
                                     const uvhttp_multipart_callbacks_t* callbacks,
                                     void* user_data) {
    if (!parser || !content_type || !callbacks || !callbacks->on_part_begin ||
        !callbacks->on_part_data) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (strncasecmp(content_type, "multipart/form-data", 19) != 0 ||
        (content_type[19] != '\0' && content_type[19] != ';' &&
         content_type[19] != ' ' && content_type[19] != '\t')) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    memset(parser, 0, sizeof(*parser));
    parser->callbacks = *callbacks;
    parser->user_data = user_data;

    int rc = parse_param(content_type, "boundary", parser->boundary,
                         sizeof(parser->boundary));
    if (rc != 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    parser->boundary_len = strlen(parser->boundary);
    if (parser->boundary_len == 0 ||
        parser->boundary_len > UVHTTP_MULTIPART_BOUNDARY_MAX) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    for (size_t i = 0; i < parser->boundary_len; ++i) {
        unsigned char c = (unsigned char)parser->boundary[i];
        if (c < 0x20 || c == 0x7f) {
            return UVHTTP_ERROR_INVALID_PARAM;
        }
    }

    memcpy(parser->delimiter, "\r\n--", 4);
    memcpy(parser->delimiter + 4, parser->boundary, parser->boundary_len);
    parser->delimiter_len = 4 + parser->boundary_len;

    /* The first boundary has no preceding CRLF in the body: pretend it did. */
    parser->matched = 2;
    parser->state = UVHTTP_MULTIPART_STATE_PREAMBLE;
    return UVHTTP_OK;
}

int uvhttp_multipart_feed(uvhttp_multipart_parser_t* parser, const char* data,
                         size_t length) {
    if (!parser || !data) {
        return 1;
    }
    size_t i = 0;
    while (i < length) {
        switch (parser->state) {
        case UVHTTP_MULTIPART_STATE_PREAMBLE: {
            int r = run_matcher(parser, data, &i, length, 0);
            if (r == MATCH_ABORT) {
                set_error(parser, "callback aborted");
                return 1;
            }
            if (r == MATCH_BOUNDARY) {
                parser->state = UVHTTP_MULTIPART_STATE_BOUNDARY_SUFFIX;
                parser->suffix_pos = 0;
            }
            break;
        }
        case UVHTTP_MULTIPART_STATE_DATA: {
            int r = run_matcher(parser, data, &i, length, 1);
            if (r == MATCH_ABORT) {
                set_error(parser, "callback aborted");
                return 1;
            }
            if (r == MATCH_BOUNDARY) {
                end_part(parser);
                parser->state = UVHTTP_MULTIPART_STATE_BOUNDARY_SUFFIX;
                parser->suffix_pos = 0;
            }
            break;
        }
        case UVHTTP_MULTIPART_STATE_BOUNDARY_SUFFIX: {
            char c = data[i++];
            if (parser->suffix_pos == 0 && c == '\r') {
                parser->suffix_pos = 1;
            } else if (parser->suffix_pos == 0 && c == '-') {
                parser->suffix_pos = 2;
            } else if (parser->suffix_pos == 0 && (c == ' ' || c == '\t')) {
                /* RFC 2046 §5.1.1 transport-padding: LWSP between the
                 * boundary and CRLF is legal (gateways re-wrap lines) and is
                 * not part of the next part's headers. */
            } else if (parser->suffix_pos == 1 && c == '\n') {
                parser->suffix_pos = 0;
                parser->header_len = 0;
                parser->state = UVHTTP_MULTIPART_STATE_HEADERS;
            } else if (parser->suffix_pos == 2 && c == '-') {
                parser->state = UVHTTP_MULTIPART_STATE_DONE;
            } else {
                set_error(parser, "malformed boundary line");
                return 1;
            }
            break;
        }
        case UVHTTP_MULTIPART_STATE_HEADERS: {
            char c = data[i++];
            if (parser->header_len >= UVHTTP_MULTIPART_HEADER_MAX) {
                set_error(parser, "part headers too large");
                return 1;
            }
            parser->header[parser->header_len++] = c;
            if (parser->header_len >= 4 &&
                memcmp(parser->header + parser->header_len - 4, "\r\n\r\n",
                       4) == 0) {
                parser->header[parser->header_len] = '\0';
                if (begin_part(parser) != 0) {
                    return 1;
                }
                parser->state = UVHTTP_MULTIPART_STATE_DATA;
            }
            break;
        }
        default:
            /* DONE (epilogue ignored) or ERROR */
            return 0;
        }
    }
    return 0;
}

uvhttp_error_t uvhttp_multipart_finish(uvhttp_multipart_parser_t* parser) {
    if (!parser) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    if (parser->state == UVHTTP_MULTIPART_STATE_DONE) {
        return UVHTTP_OK;
    }
    set_error(parser, "truncated multipart body");
    return UVHTTP_ERROR_INVALID_PARAM;
}

void uvhttp_multipart_cleanup(uvhttp_multipart_parser_t* parser) {
    if (parser) {
        memset(parser, 0, sizeof(*parser));
    }
}
