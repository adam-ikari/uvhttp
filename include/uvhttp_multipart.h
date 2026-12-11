/*
 * Streaming multipart/form-data parser (RFC 7578).
 *
 * Feed it the request body chunk by chunk (typically from a
 * uvhttp_body_consumer_t) and it calls back per part. It never buffers a
 * whole part: file uploads stream through in bounded memory.
 *
 * The parser tolerates arbitrary chunk splits, including inside the
 * boundary delimiter, because it holds back at most one delimiter's worth of
 * bytes between calls.
 */

#ifndef UVHTTP_MULTIPART_H
#define UVHTTP_MULTIPART_H

#include "uvhttp_error.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* RFC 2046: boundary is at most 70 characters. */
#define UVHTTP_MULTIPART_BOUNDARY_MAX 70
/* Part header block (Content-Disposition + Content-Type + extras). */
#define UVHTTP_MULTIPART_HEADER_MAX 4096

typedef struct {
    /* One part begins. name is always set; filename is NULL for plain form
     * fields; content_type is NULL when the part has no Content-Type.
     * The strings are only valid during the call. */
    void (*on_part_begin)(const char* name, const char* filename,
                          const char* content_type, void* user_data);
    /* Part payload. Return 0 to continue, non-zero to abort the parse. */
    int (*on_part_data)(const char* data, size_t length, void* user_data);
    /* The part's data ended (final boundary or next part). */
    void (*on_part_end)(void* user_data);
    /* Malformed input or callback abort; the parser is done afterwards. */
    void (*on_error)(const char* reason, void* user_data);
} uvhttp_multipart_callbacks_t;

typedef enum {
    UVHTTP_MULTIPART_STATE_PREAMBLE = 0,
    UVHTTP_MULTIPART_STATE_BOUNDARY_SUFFIX,
    UVHTTP_MULTIPART_STATE_HEADERS,
    UVHTTP_MULTIPART_STATE_DATA,
    UVHTTP_MULTIPART_STATE_DONE,
    UVHTTP_MULTIPART_STATE_ERROR
} uvhttp_multipart_state_t;

typedef struct uvhttp_multipart_parser {
    uvhttp_multipart_callbacks_t callbacks;
    void* user_data;

    char boundary[UVHTTP_MULTIPART_BOUNDARY_MAX + 1];
    size_t boundary_len;

    /* "\r\n--" + boundary: the delimiter that ends a part. */
    char delimiter[UVHTTP_MULTIPART_BOUNDARY_MAX + 4];
    size_t delimiter_len;
    size_t matched; /* bytes of delimiter matched so far */

    char header[UVHTTP_MULTIPART_HEADER_MAX + 1];
    size_t header_len;

    int state;
    int suffix_pos; /* bytes of the boundary suffix ("\r\n" or "--") seen */
    int in_part;
    int last_was_data; /* on_part_end not yet delivered */
} uvhttp_multipart_parser_t;

/**
 * @brief Initialise a parser for a request Content-Type header.
 *
 * @param parser        Caller-owned parser storage
 * @param content_type  Value of the request's Content-Type header
 * @param callbacks     Required: on_part_begin and on_part_data must be set
 * @param user_data     Passed back to every callback (borrowed)
 *
 * @return UVHTTP_OK, or UVHTTP_ERROR_INVALID_PARAM when the media type is not
 *         multipart/form-data, the boundary is missing/too long, or required
 *         callbacks are missing
 */
uvhttp_error_t uvhttp_multipart_init(uvhttp_multipart_parser_t* parser,
                                     const char* content_type,
                                     const uvhttp_multipart_callbacks_t* callbacks,
                                     void* user_data);

/**
 * @brief Feed one body chunk.
 *
 * Safe for any split point. Callback aborts and malformed input move the
 * parser to UVHTTP_MULTIPART_STATE_ERROR.
 *
 * @return 0 to continue, non-zero when the parser stopped (error or abort)
 */
int uvhttp_multipart_feed(uvhttp_multipart_parser_t* parser, const char* data,
                         size_t length);

/**
 * @brief Signal end of body and check the closing boundary was seen.
 *
 * @return UVHTTP_OK when the final boundary was parsed, otherwise
 *         UVHTTP_ERROR_INVALID_PARAM (truncated body)
 */
uvhttp_error_t uvhttp_multipart_finish(uvhttp_multipart_parser_t* parser);

/**
 * @brief Release parser-internal state (it holds no heap memory today, but
 * the call keeps the lifecycle explicit and future-proof).
 */
void uvhttp_multipart_cleanup(uvhttp_multipart_parser_t* parser);

#ifdef __cplusplus
}
#endif

#endif /* UVHTTP_MULTIPART_H */
