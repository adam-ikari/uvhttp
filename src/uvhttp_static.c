/* UVHTTP static file service module implementation - V2, integrated with LRU
 * cache */

#if UVHTTP_FEATURE_STATIC_FILES

#    define _XOPEN_SOURCE 600 /* Enable strptime, timegm */
#    define _DEFAULT_SOURCE   /* Enable strcasecmp */

#    include "uvhttp_static.h"

#    include "uvhttp_allocator.h"
#    include "uvhttp_connection.h"
#    include "uvhttp_constants.h"
#    include "uvhttp_error_handler.h"
#    include "uvhttp_error_helpers.h"
#    include "uvhttp_logging.h"
#    include "uvhttp_lru_cache.h"
#    include "uvhttp_platform.h"
#    include "uvhttp_request.h"
#    include "uvhttp_response.h"
#    include "uvhttp_response_internal.h"
#    include "uvhttp_conditional.h"
#    include "uvhttp_utils.h"
#    include "uvhttp_validation.h"

#    include <ctype.h>
#    include <dirent.h>
#    include <errno.h>
#    include <fcntl.h>
#    include <stdio.h>
#    include <stdlib.h>
#    include <string.h>
#    include <strings.h>
#    include <sys/stat.h>
#    include <time.h>

/* MIME type mapping table */
static const uvhttp_mime_mapping_t mime_types[] = {
    /* Text types */
    {".html", "text/html"},
    {".htm", "text/html"},
    {".css", "text/css"},
    {".js", "application/javascript"},
    {".json", "application/json"},
    {".xml", "application/xml"},
    {".txt", "text/plain"},
    {".md", "text/markdown"},
    {".csv", "text/csv"},

    /* Image types */
    {".png", "image/png"},
    {".jpg", "image/jpeg"},
    {".jpeg", "image/jpeg"},
    {".gif", "image/gif"},
    {".svg", "image/svg+xml"},
    {".ico", "image/x-icon"},
    {".webp", "image/webp"},
    {".bmp", "image/bmp"},

    /* audio type */
    {".mp3", "audio/mpeg"},
    {".wav", "audio/wav"},
    {".ogg", "audio/ogg"},
    {".aac", "audio/aac"},

    /* video type */
    {".mp4", "video/mp4"},
    {".webm", "video/webm"},
    {".avi", "video/x-msvideo"},

    /* font type */
    {".woff", "font/woff"},
    {".woff2", "font/woff2"},
    {".ttf", "font/ttf"},
    {".eot", "application/vnd.ms-fontobject"},

    /* applicationtype */
    {".pdf", "application/pdf"},
    {".zip", "application/zip"},
    {".tar", "application/x-tar"},
    {".gz", "application/gzip"},

    /* defaulttype */
    {".", "application/octet-stream"},
    {NULL, NULL}};

/* ========== MIME Type Lookup ========== */

/* Single lookup path: linear search over mime_types[] defined above.
 * The old hash table + linear fallback dual-structure was removed to
 * eliminate the need to keep two tables in sync. The table is small
 * (~40 entries); linear scan is O(n) with negligible cost and one
 * source of truth. */

/**
 * getfileextension
 */
static const char* get_file_extension(const char* file_path) {
    if (!file_path)
        return NULL;

    const char* last_dot = strrchr(file_path, '.');
    return last_dot ? last_dot : "";
}

/* forward declaration */
static uvhttp_result_t uvhttp_static_sendfile_with_config(
    const char* file_path, void* response, const uvhttp_static_config_t* config,
    size_t offset, size_t length, const char* mime_path);

/**
 * HTML escape function - prevent XSS attack
 */
static void html_escape(char* dest, const char* src, size_t dest_size) {
    if (!dest || !src || dest_size == 0) {
        return;
    }

    size_t i = 0;
    size_t j = 0;

    while (src[i] != '\0' && j < dest_size - 1) {
        switch (src[i]) {
        case '<':
            if (j + 4 < dest_size) {
                dest[j++] = '&';
                dest[j++] = 'l';
                dest[j++] = 't';
                dest[j++] = ';';
            }
            break;
        case '>':
            if (j + 4 < dest_size) {
                dest[j++] = '&';
                dest[j++] = 'g';
                dest[j++] = 't';
                dest[j++] = ';';
            }
            break;
        case '&':
            if (j + 5 < dest_size) {
                dest[j++] = '&';
                dest[j++] = 'a';
                dest[j++] = 'm';
                dest[j++] = 'p';
                dest[j++] = ';';
            }
            break;
        case '"':
            if (j + 6 < dest_size) {
                dest[j++] = '&';
                dest[j++] = 'q';
                dest[j++] = 'u';
                dest[j++] = 'o';
                dest[j++] = 't';
                dest[j++] = ';';
            }
            break;
        case '\'':
            if (j + 6 < dest_size) {
                dest[j++] = '&';
                dest[j++] = '#';
                dest[j++] = '3';
                dest[j++] = '9';
                dest[j++] = ';';
            }
            break;
        default:
            dest[j++] = src[i];
            break;
        }
        i++;
    }

    dest[j] = '\0';
}

/**
 * Percent-encode a file name for use inside an href. Only RFC 3986
 * unreserved characters pass through; everything else (including ':', '/',
 * '%', quotes and spaces) is %XX-encoded. This keeps the value a relative
 * path — otherwise a file named "javascript:alert(1)" would become an
 * executable URL in the directory listing.
 */
static void url_path_escape(char* dest, const char* src, size_t dest_size) {
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;

    if (!dest || !src || dest_size == 0) {
        return;
    }

    for (size_t i = 0; src[i] != '\0' && j + 4 < dest_size; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~') {
            dest[j++] = (char)c;
        } else {
            dest[j++] = '%';
            dest[j++] = hex[c >> 4];
            dest[j++] = hex[c & 0x0F];
        }
    }

    dest[j] = '\0';
}


/**
 * @brief Get MIME type from file path
 *
 * @param file_path Path to the file
 * @param mime_type Output buffer for MIME type
 * @param buffer_size Size of output buffer
 * @return uvhttp_result_t UVHTTP_OK on success, error code on failure
 */
uvhttp_result_t uvhttp_static_get_mime_type(const char* file_path,
                                            char* mime_type,
                                            size_t buffer_size) {
    if (!file_path || !mime_type || buffer_size == 0)
        return UVHTTP_ERROR_INVALID_PARAM;

    const char* extension = get_file_extension(file_path);

    /* Single lookup path: linear scan over mime_types[] */
    for (int i = 0; mime_types[i].extension; i++) {
        if (strcasecmp(extension, mime_types[i].extension) == 0) {
            if (uvhttp_safe_strncpy(mime_type, mime_types[i].mime_type,
                                    buffer_size) != 0) {
                UVHTTP_LOG_ERROR("Failed to copy MIME type: %s",
                                 mime_types[i].mime_type);
            }
            return UVHTTP_OK;
        }
    }

    /* defaultMIMEtype */
    if (uvhttp_safe_strncpy(mime_type, "application/octet-stream",
                            buffer_size) != 0) {
        UVHTTP_LOG_ERROR("Failed to copy default MIME type");
    }

    return 0;
}

/**
 * readfilecontent
 */
static char* read_file_content(const char* file_path, size_t* file_size) {
    if (!file_path || !file_size)
        return NULL;

    /* Open and size the same descriptor: a path that is swapped for a symlink
     * between resolve_safe_path() and this call cannot be followed. */
    int fd = open(file_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        return NULL;
    }

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        close(fd);
        return NULL;
    }

    *file_size = (size_t)st.st_size;

    /* allocate memory and read file */
    char* content = uvhttp_alloc(*file_size ? *file_size : 1);
    if (!content) {
        close(fd);
        uvhttp_handle_memory_failure("file_content", NULL, NULL);
        return NULL;
    }

    size_t bytes_read = 0;
    while (bytes_read < *file_size) {
        ssize_t n = read(fd, content + bytes_read, *file_size - bytes_read);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;
        bytes_read += (size_t)n;
    }
    close(fd);

    if (bytes_read != *file_size) {
        uvhttp_free(content);
        return NULL;
    }

    return content;
}

/**
 * send file in chunks (for large files when sendfile is not available)
 * - avoids loading entire file into memory
 * - uses fixed-size chunks to balance memory and performance
 */
static int send_file_chunked(const char* file_path, size_t file_size,
                             time_t last_modified, uvhttp_response_t* response,
                             const char* etag, const char* safe_path,
                             size_t offset, size_t length) {
    if (!file_path || !response)
        return UVHTTP_ERROR_INVALID_PARAM;

    /* open file without following a final symlink: the path was canonicalized
     * earlier, so a symlink here means it changed under us */
    int fd = open(file_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        return UVHTTP_ERROR_NOT_FOUND;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return UVHTTP_ERROR_NOT_FOUND;
    }
    FILE* file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        return UVHTTP_ERROR_IO_ERROR;
    }

    /* allocate chunk buffer */
    char* chunk_buffer = uvhttp_alloc(UVHTTP_FILE_CHUNK_SIZE);
    if (!chunk_buffer) {
        fclose(file);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    /* serve only the requested window */
    int partial = (offset != 0) || (length != file_size);
    if (fseek(file, (long)offset, SEEK_SET) != 0) {
        uvhttp_free(chunk_buffer);
        fclose(file);
        return UVHTTP_ERROR_IO_ERROR;
    }

    /* set response headers (only once) */
    uvhttp_static_set_response_headers(response, safe_path, length,
                                       last_modified, etag);
    uvhttp_response_set_header(response, "Accept-Ranges", "bytes");
    if (partial) {
        char content_range[64];
        snprintf(content_range, sizeof(content_range), "bytes %zu-%zu/%zu",
                 offset, offset + length - 1, file_size);
        uvhttp_response_set_header(response, "Content-Range", content_range);
    }
    uvhttp_response_set_status(response, partial ? 206 : 200);

    /* send headers first */
    char* response_data = NULL;
    size_t response_length = 0;
    uvhttp_error_t err =
        uvhttp_response_build_data(response, &response_data, &response_length);

    if (err != UVHTTP_OK) {
        uvhttp_free(chunk_buffer);
        fclose(file);
        return err;
    }

    /* send headers with NULL response to avoid connection restart */
    err = uvhttp_response_send_raw(response_data, response_length,
                                   response->client, NULL);
    uvhttp_free(response_data);

    if (err != UVHTTP_OK) {
        uvhttp_free(chunk_buffer);
        fclose(file);
        return err;
    }

    /* send file in chunks */
    size_t bytes_sent = 0;
    while (bytes_sent < length) {
        size_t bytes_to_read = UVHTTP_FILE_CHUNK_SIZE;
        size_t remaining = length - bytes_sent;

        if (bytes_to_read > remaining) {
            bytes_to_read = remaining;
        }

        size_t bytes_read = fread(chunk_buffer, 1, bytes_to_read, file);
        if (bytes_read != bytes_to_read) {
            uvhttp_free(chunk_buffer);
            fclose(file);
            return UVHTTP_ERROR_IO_ERROR;
        }

        /* send chunk with NULL response to avoid connection restart */
        err = uvhttp_response_send_raw(chunk_buffer, bytes_read,
                                       response->client, NULL);
        if (err != UVHTTP_OK) {
            uvhttp_free(chunk_buffer);
            fclose(file);
            return err;
        }

        bytes_sent += bytes_read;
    }

    /* cleanup */
    uvhttp_free(chunk_buffer);
    fclose(file);

    return UVHTTP_OK;
}

/**
 * getfileinfo
 */
static int get_file_info(const char* file_path, size_t* file_size,
                         time_t* last_modified) {
    if (!file_path)
        return -1;

    struct stat st;
    if (stat(file_path, &st) != 0) {
        return -1;
    }

    if (!S_ISREG(st.st_mode)) {
        return -1; /* not a regular file */
    }

    if (file_size)
        *file_size = st.st_size;
    if (last_modified)
        *last_modified = st.st_mtime;

    return 0;
}
/**
 * directory entry structure
 */
typedef struct {
    char name[256];
    size_t size;
    time_t mtime;
    int is_dir;
} dir_entry_t;

/**
 * collect directory entry info (single pass — eliminates TOCTOU between
 * size calculation and collection). Returns a malloc'd array the caller
 * must uvhttp_free.
 */
static dir_entry_t* collect_dir_entries(const char* dir_path,
                                        size_t* actual_count) {
    /* O_NOFOLLOW/O_DIRECTORY: the path was canonicalized earlier, so a final
     * symlink here means it changed under us. fdopendir takes the fd. */
    int fd = open(dir_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        return NULL;
    }
    DIR* dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return NULL;
    }

    /* first calculate entry count */
    size_t entry_count = 0;
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0) {
            continue;
        }
        entry_count++;
    }

    /* allocatememory */
    dir_entry_t* entries = uvhttp_alloc(entry_count * sizeof(dir_entry_t));
    if (!entries) {
        closedir(dir);
        return NULL;
    }

    /* collect entry info */
    rewinddir(dir);
    *actual_count = 0;

    while ((entry = readdir(dir)) != NULL && *actual_count < entry_count) {
        if (strcmp(entry->d_name, ".") == 0) {
            continue;
        }

        dir_entry_t* dir_entry = &entries[*actual_count];
        /* use safe string copy, auto-truncate if file name too long */
        uvhttp_safe_strncpy(dir_entry->name, entry->d_name,
                            sizeof(dir_entry->name));

        /* getfileinfo */
        char full_path[UVHTTP_MAX_FILE_PATH_SIZE];
        int written = snprintf(full_path, sizeof(full_path), "%s/%s", dir_path,
                               entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(full_path)) {
            continue;
        }

        struct stat st;
        if (stat(full_path, &st) == 0) {
            dir_entry->size = st.st_size;
            dir_entry->mtime = st.st_mtime;
            dir_entry->is_dir = S_ISDIR(st.st_mode);
        } else {
            dir_entry->size = 0;
            dir_entry->mtime = 0;
            dir_entry->is_dir = 0;
        }

        (*actual_count)++;
    }

    closedir(dir);
    return entries;
}

/**
 * Compare directory entries for sorting (directories first, then by name)
 */
static int compare_dir_entries(const void* a, const void* b) {
    const dir_entry_t* entry_a = (const dir_entry_t*)a;
    const dir_entry_t* entry_b = (const dir_entry_t*)b;

    /* directories first */
    if (entry_a->is_dir && !entry_b->is_dir) {
        return -1;
    }
    if (!entry_a->is_dir && entry_b->is_dir) {
        return 1;
    }

    /* sort by name for same type */
    return strcmp(entry_a->name, entry_b->name);
}

/**
 * sort directory entry using qsort for O(n log n) performance
 */
static void sort_dir_entries(dir_entry_t* entries, size_t count) {
    qsort(entries, count, sizeof(dir_entry_t), compare_dir_entries);
}

/**
 * generate directory list HTML
 */
/* Capacity left for the next snprintf. snprintf returns the length it would
 * have written, so after a truncated write offset can exceed buffer_size and
 * buffer_size - offset would wrap to a huge size (heap overflow). */
static size_t remaining_capacity(size_t buffer_size, size_t offset) {
    return offset < buffer_size ? buffer_size - offset : 0;
}

static char* generate_directory_listing(const char* dir_path,
                                        const char* request_path) {
    if (!dir_path || !request_path) {
        return NULL;
    }

    /* Collect entries FIRST (single readdir pass), then compute buffer
     * from actual data. Eliminates TOCTOU between the old two-pass
     * size-then-collect and fixes buffer underestimation: each file name
     * appears twice in the HTML (href + text), each char expands up to
     * 6× via html_escape, plus fixed tag overhead. */
    size_t actual_count = 0;
    dir_entry_t* entries = collect_dir_entries(dir_path, &actual_count);
    if (!entries) {
        return NULL;
    }

    /* Compute buffer from actual entries: base HTML + 2×6×name + overhead */
    size_t buffer_size = UVHTTP_DIR_LISTING_BUFFER_SIZE;
    for (size_t i = 0; i < actual_count; i++) {
        buffer_size +=
            2 * 6 * strlen(entries[i].name) + UVHTTP_DIR_ENTRY_HTML_OVERHEAD;
    }

    char* html = uvhttp_alloc(buffer_size);
    if (!html) {
        uvhttp_free(entries);
        return NULL;
    }
    /* startgenerateHTML. The request path is attacker-controlled and appears
     * in the title and the heading, so it gets the same HTML escaping as the
     * entry names below: raw, it is reflected XSS ("/<script>/"). */
    char escaped_path[UVHTTP_MAX_PATH_SIZE * 6];
    html_escape(escaped_path, request_path, sizeof(escaped_path));

    size_t offset = 0;
    offset +=
        snprintf(html + offset, remaining_capacity(buffer_size, offset),
                 "<!DOCTYPE html>\n"
                 "<html>\n"
                 "<head>\n"
                 "<meta charset=\"UTF-8\">\n"
                 "<title>Directory listing for %s</title>\n"
                 "<style>\n"
                 "body { font-family: Arial, sans-serif; margin: 20px; }\n"
                 "h1 { color: #333; }\n"
                 "table { border-collapse: collapse; width: 100%%; }\n"
                 "th, td { text-align: left; padding: 8px; border-bottom: 1px "
                 "solid #ddd; }\n"
                 "th { background-color: #f2f2f2; }\n"
                 "a { text-decoration: none; color: #0066cc; }\n"
                 "a:hover { text-decoration: underline; }\n"
                 ".dir { font-weight: bold; }\n"
                 ".size { text-align: right; color: #666; }\n"
                 "</style>\n"
                 "</head>\n"
                 "<body>\n"
                 "<h1>Directory listing for %s</h1>\n"
                 "<table>\n"
                 "<tr><th>Name</th><th>Size</th><th>Modified</th></tr>\n",
                 escaped_path, escaped_path);

    /* add parent directory link */
    if (strcmp(request_path, "/") != 0) {
        offset += snprintf(html + offset, remaining_capacity(buffer_size, offset),
                           "<tr><td><a href=\"../\">../</a></td><td "
                           "class=\"dir\">-</td><td>-</td></tr>\n");
    }

    /* sort entry */
    sort_dir_entries(entries, actual_count);

    /* generate HTML table rows */
    for (size_t i = 0; i < actual_count; i++) {
        dir_entry_t* dir_entry = &entries[i];

        /* format modification time */
        char time_str[64];
        if (dir_entry->mtime > 0) {
            struct tm* tm_info = localtime(&dir_entry->mtime);
            strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm_info);
        } else {
            time_str[0] = '-';
            time_str[1] = '\0';
        }

        /* HTML-escape the visible text and percent-encode the href; the raw
         * file name must never reach the markup unescaped. */
        char escaped_name[UVHTTP_MAX_FILE_PATH_SIZE * 6];
        char escaped_href[UVHTTP_MAX_FILE_PATH_SIZE * 3];
        html_escape(escaped_name, dir_entry->name, sizeof(escaped_name));
        url_path_escape(escaped_href, dir_entry->name, sizeof(escaped_href));

        /* generate table row */
        if (dir_entry->is_dir) {
            offset += snprintf(
                html + offset, remaining_capacity(buffer_size, offset),
                "<tr><td><a href=\"%s/\" class=\"dir\">%s/</a></td><td "
                "class=\"dir\">-</td><td>%s</td></tr>\n",
                escaped_href, escaped_name, time_str);
        } else {
            offset += snprintf(html + offset, remaining_capacity(buffer_size, offset),
                               "<tr><td><a href=\"%s\">%s</a></td><td "
                               "class=\"size\">%zu</td><td>%s</td></tr>\n",
                               escaped_href, escaped_name, dir_entry->size,
                               time_str);
        }
    }

    /* completeHTML */
    snprintf(html + offset, remaining_capacity(buffer_size, offset),
             "</table>\n"
             "<p style=\"margin-top: 20px; color: #666; font-size: small;\">"
             "%zu entries total"
             "</p>\n"
             "</body>\n"
             "</html>",
             actual_count);

    /* clean */
    uvhttp_free(entries);

    UVHTTP_LOG_DEBUG("Generated directory listing for %s (%zu entries)",
                     request_path, actual_count);

    return html;
}

/**
 * generateETagvalue
 */
uvhttp_result_t uvhttp_static_generate_etag(const char* file_path,
                                            time_t last_modified,
                                            size_t file_size, char* etag,
                                            size_t buffer_size) {
    if (!file_path || !etag || buffer_size == 0)
        return UVHTTP_ERROR_INVALID_PARAM;

    /* simple ETag generate: file size - modification time */
    snprintf(etag, buffer_size, "\"%zu-%ld\"", file_size, (long)last_modified);

    return UVHTTP_OK;
}

/**
 * set static file related response headers
 */
uvhttp_result_t uvhttp_static_set_response_headers(void* response,
                                                   const char* file_path,
                                                   size_t file_size,
                                                   time_t last_modified,
                                                   const char* etag) {
    if (!response || !file_path)
        return UVHTTP_ERROR_INVALID_PARAM;

    /* setContent-Type — strip .gz suffix for pre-compressed files */
    char mime_path[UVHTTP_MAX_FILE_PATH_SIZE];
    const char* mime_source = file_path;
    int is_precompressed = 0;
    size_t path_len = strlen(file_path);
    if (path_len > 3 && strcmp(file_path + path_len - 3, ".gz") == 0) {
        /* for .gz files, use the original file's MIME type and add
         * Content-Encoding: gzip. The .gz suffix is stripped for MIME lookup.
         */
        size_t base_len = path_len - 3;
        if (base_len < sizeof(mime_path)) {
            memcpy(mime_path, file_path, base_len);
            mime_path[base_len] = '\0';
            mime_source = mime_path;
            is_precompressed = 1;
        }
    }

    char mime_type[UVHTTP_MAX_HEADER_VALUE_SIZE];
    if (uvhttp_static_get_mime_type(mime_source, mime_type,
                                    sizeof(mime_type)) == 0) {
        uvhttp_response_set_header(response, "Content-Type", mime_type);
    }

    /* set Content-Encoding for pre-compressed files */
    if (is_precompressed) {
        uvhttp_response_set_header(response, "Content-Encoding", "gzip");
    }

    /* setContent-Length */
    char content_length[32];
    snprintf(content_length, sizeof(content_length), "%zu", file_size);
    uvhttp_response_set_header(response, "Content-Length", content_length);

    /* setLast-Modified */
    if (last_modified > 0) {
        char time_str[64];
        strftime(time_str, sizeof(time_str), "%a, %d %b %Y %H:%M:%S GMT",
                 gmtime(&last_modified));
        uvhttp_response_set_header(response, "Last-Modified", time_str);
    }

    /* setETag */
    if (etag && *etag) {
        uvhttp_response_set_header(response, "ETag", etag);
    }

    /* setCache-Control */
    uvhttp_response_set_header(
        response, "Cache-Control",
        "public, max-age=" UVHTTP_STRINGIFY(UVHTTP_CACHE_DEFAULT_TTL));

    return UVHTTP_OK;
}

/* RFC 9110 §15.4.5: a 304 must carry the validators the corresponding 200
 * would have sent, otherwise the client cannot refresh its cached copy. */
static void set_304_validators(void* response, const char* etag,
                               time_t last_modified) {
    if (etag && *etag) {
        uvhttp_response_set_header(response, "ETag", etag);
    }
    if (last_modified > 0) {
        char time_str[64];
        strftime(time_str, sizeof(time_str), "%a, %d %b %Y %H:%M:%S GMT",
                 gmtime(&last_modified));
        uvhttp_response_set_header(response, "Last-Modified", time_str);
    }
    uvhttp_response_set_header(
        response, "Cache-Control",
        "public, max-age=" UVHTTP_STRINGIFY(UVHTTP_CACHE_DEFAULT_TTL));
}

/**
 * checkconditionrequest(If-None-Match, If-Modified-Since)
 */
/* Parse one decimal number; returns 0 on overflow or no digits. */
static int parse_size(const char** pp, size_t* out, int* have) {
    const char* p = *pp;
    size_t v = 0;
    *have = 0;
    while (*p >= '0' && *p <= '9') {
        size_t d = (size_t)(*p - '0');
        if (v > (SIZE_MAX - d) / 10) {
            return 0;
        }
        v = v * 10 + d;
        *have = 1;
        p++;
    }
    *pp = p;
    *out = v;
    return 1;
}

uvhttp_range_result_t uvhttp_static_parse_range(
    const char* range_header, const char* if_range, const char* etag,
    time_t last_modified, size_t file_size, size_t* offset, size_t* length) {
    if (!range_header || !offset || !length) {
        return UVHTTP_RANGE_NONE;
    }

    /* If-Range: apply the range only when the validator still matches.
     * ETags need a strong match (a weak validator never satisfies If-Range);
     * a date matches only the exact Last-Modified second. */
    if (if_range && *if_range) {
        int matches = 0;
        if (if_range[0] == '"' ||
            (if_range[0] == 'W' && if_range[1] == '/')) {
            matches = etag && strcmp(if_range, etag) == 0 &&
                      strncmp(etag, "W/", 2) != 0;
        } else {
            time_t t;
            matches = last_modified > 0 &&
                      uvhttp_parse_http_date(if_range, &t) &&
                      t == last_modified;
        }
        if (!matches) {
            return UVHTTP_RANGE_NONE;
        }
    }

    if (strncasecmp(range_header, "bytes=", 6) != 0) {
        return UVHTTP_RANGE_NONE;
    }
    const char* p = range_header + 6;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (strchr(p, ',')) {
        return UVHTTP_RANGE_NONE; /* multiple ranges: RFC allows ignoring */
    }

    size_t start = 0;
    size_t end = 0;
    int have_start = 0;
    int have_end = 0;
    if (!parse_size(&p, &start, &have_start) || *p != '-') {
        return UVHTTP_RANGE_NONE;
    }
    p++;
    if (!parse_size(&p, &end, &have_end)) {
        return UVHTTP_RANGE_NONE;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p != '\0' || (!have_start && !have_end)) {
        return UVHTTP_RANGE_NONE;
    }

    if (file_size == 0) {
        return UVHTTP_RANGE_UNSATISFIABLE;
    }
    if (!have_start) {
        /* suffix-byte-range-spec: the last N bytes */
        if (end == 0) {
            return UVHTTP_RANGE_UNSATISFIABLE;
        }
        *length = end > file_size ? file_size : end;
        *offset = file_size - *length;
        return UVHTTP_RANGE_SATISFIABLE;
    }
    if (start >= file_size) {
        return UVHTTP_RANGE_UNSATISFIABLE;
    }
    if (!have_end || end >= file_size) {
        end = file_size - 1;
    }
    if (end < start) {
        return UVHTTP_RANGE_NONE; /* invalid range: ignore it */
    }
    *offset = start;
    *length = end - start + 1;
    return UVHTTP_RANGE_SATISFIABLE;
}

/* RFC 9110 §13.1.2: a matching If-None-Match is 304 for GET/HEAD but a
 * failed precondition (412) for any other method. Returns 0 when the
 * request's conditionals pass. */
static int conditional_status(uvhttp_request_t* request, const char* etag,
                              time_t last_modified) {
    if (!uvhttp_request_is_not_modified(request, etag, last_modified)) {
        return 0;
    }
    return (request->method == UVHTTP_GET || request->method == UVHTTP_HEAD)
               ? 304
               : 412;
}

int uvhttp_static_check_conditional_request(void* request, const char* etag,
                                            time_t last_modified) {
    /* Kept for source compatibility with uvhttp_static.h; the logic lives in
     * the always-compiled conditional module (shared with dynamic handlers). */
    return uvhttp_request_is_not_modified((uvhttp_request_t*)request, etag,
                                          last_modified);
}

/* RFC 9110 §13.2.2 evaluation order, first two steps: If-Match (strong
 * comparison, "*" matches any current representation) and, when If-Match is
 * absent, If-Unmodified-Since. Returns 1 when the precondition fails (412). */
static int precondition_failed(uvhttp_request_t* request, const char* etag,
                               time_t last_modified) {
    const char* if_match = uvhttp_request_get_header(request, "If-Match");
    if (if_match) {
        const char* p = if_match;
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (*p == '*') {
            return 0; /* any current representation matches */
        }
        size_t etag_len = etag ? strlen(etag) : 0;
        int etag_strong = etag_len > 0 && strncmp(etag, "W/", 2) != 0;
        const char* cur = if_match;
        while (*cur) {
            while (*cur == ' ' || *cur == ',' || *cur == '\t') {
                cur++;
            }
            const char* start = cur;
            int in_quotes = 0;
            while (*cur) {
                if (*cur == '"') {
                    in_quotes = !in_quotes;
                } else if (*cur == ',' && !in_quotes) {
                    break;
                }
                cur++;
            }
            const char* end = cur;
            while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
                end--;
            }
            size_t len = (size_t)(end - start);
            /* Strong comparison: a weak tag on either side never matches. */
            if (etag_strong && len == etag_len &&
                strncmp(start, etag, len) == 0 &&
                !(len >= 2 && start[0] == 'W' && start[1] == '/')) {
                return 0;
            }
        }
        return 1;
    }

    const char* ius =
        uvhttp_request_get_header(request, "If-Unmodified-Since");
    if (ius && last_modified > 0) {
        time_t t;
        if (uvhttp_parse_http_date(ius, &t) && last_modified > t) {
            return 1;
        }
    }
    return 0;
}

/**
 * create static file service context
 */
uvhttp_error_t uvhttp_static_create(const uvhttp_static_config_t* config,
                                    uvhttp_static_context_t** context) {
    if (!context) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    /* Failure must leave a defined value in the out parameter. */
    *context = NULL;
    if (!config) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    uvhttp_static_context_t* ctx =
        uvhttp_alloc(sizeof(uvhttp_static_context_t));
    if (!ctx) {
        uvhttp_handle_memory_failure("static_context", NULL, NULL);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    memset(ctx, 0, sizeof(uvhttp_static_context_t));

    /* copyconfig */
    memcpy(&ctx->config, config, sizeof(uvhttp_static_config_t));

    /* 0 means "use the built-in default" for the file-size limit */
    if (ctx->config.max_file_size == 0) {
        ctx->config.max_file_size = UVHTTP_STATIC_MAX_FILE_SIZE;
    }

    /* createLRUcache */
    uvhttp_error_t result = uvhttp_lru_cache_create(
        config->max_cache_size, /* maximum memory usage */
        ctx->config.max_cache_entries > 0
            ? ctx->config.max_cache_entries
            : UVHTTP_CACHE_DEFAULT_MAX_ENTRIES, /* maximum entries */
        config->cache_ttl,                      /* cacheTTL */
        &ctx->cache                             /* outputparameter */
    );

    if (result != UVHTTP_OK) {
        UVHTTP_LOG_ERROR("Failed to create LRU cache: %s",
                         uvhttp_error_string(result));
        uvhttp_free(ctx);
        return result;
    }

    /* keep the cache and the request path on the same limit */
    uvhttp_lru_cache_set_max_file_size(ctx->cache, ctx->config.max_file_size);

    *context = ctx;
    return UVHTTP_OK;
}

/**
 * release static file service context
 */
void uvhttp_static_free(uvhttp_static_context_t* ctx) {
    if (!ctx)
        return;

    if (ctx->cache) {
        uvhttp_lru_cache_free(ctx->cache);
    }

    uvhttp_free(ctx);
}

/* Percent-decode a URL path for filesystem lookup. '%2F' stays escaped:
 * RFC 3986 treats it as data inside a segment, and decoding it would turn a
 * file name into a path separator. '%00' cannot be a file name and is
 * rejected (the URL validator already refuses it). Returns 0 on success,
 * -1 when the result does not fit or contains %00. */
static int url_path_decode(const char* in, char* out, size_t out_size) {
    size_t o = 0;
    for (const char* p = in; *p; p++) {
        if (*p == '%' && *(p + 1) && *(p + 2) &&
            isxdigit((unsigned char)*(p + 1)) &&
            isxdigit((unsigned char)*(p + 2))) {
            int hi = isdigit((unsigned char)*(p + 1))
                         ? *(p + 1) - '0'
                         : (tolower((unsigned char)*(p + 1)) - 'a' + 10);
            int lo = isdigit((unsigned char)*(p + 2))
                         ? *(p + 2) - '0'
                         : (tolower((unsigned char)*(p + 2)) - 'a' + 10);
            int v = hi * 16 + lo;
            if (v == 0) {
                return -1;
            }
            if (v == '/') {
                if (o + 3 >= out_size) {
                    return -1;
                }
                memcpy(out + o, p, 3);
                o += 3;
                p += 2;
                continue;
            }
            if (o + 1 >= out_size) {
                return -1;
            }
            out[o++] = (char)v;
            p += 2;
            continue;
        }
        if (o + 1 >= out_size) {
            return -1;
        }
        out[o++] = *p;
    }
    out[o] = '\0';
    return 0;
}

/**
 * check if file path is safe (prevent path traversal attack)
 */
static int resolve_safe_path_validated(const char* root_dir,
                                       const char* validate_path,
                                       const char* file_path,
                                       char* resolved_path,
                                       size_t buffer_size) {
    if (!root_dir || !validate_path || !file_path || !resolved_path ||
        buffer_size == 0) {
        return 0;
    }

    /* verifyinputpath: the URL form, before percent-decoding */
    if (!uvhttp_validate_url_path(validate_path)) {
        return 0;
    }

    /* build complete path */
    int root_len = strlen(root_dir);
    int path_len = strlen(file_path);

    /* ensure path won't overflow buffer */
    if (root_len + path_len + 2 >= (int)buffer_size) {
        return 0;
    }

    /* use safe string operation to copy root directory */
    if (uvhttp_safe_strcpy(resolved_path, buffer_size, root_dir) != 0) {
        return 0;
    }

    /* add path separator (if needed) */
    if (root_len > 0 && root_dir[root_len - 1] != '/') {
        size_t current_len = strlen(resolved_path);
        if (current_len + 1 < buffer_size) {
            resolved_path[current_len] = '/';
            resolved_path[current_len + 1] = '\0';
        } else {
            return 0;
        }
    }

    /* processfilepath */
    const char* path_to_add = (file_path[0] == '/') ? file_path + 1 : file_path;
    size_t current_len = strlen(resolved_path);
    size_t add_len = strlen(path_to_add);

    if (current_len + add_len < buffer_size) {
        memcpy(resolved_path + current_len, path_to_add,
               add_len + 1);  // +1 for null terminator
    } else {
        return 0;
    }

    /* use realpath for path canonicalization, prevent path traversal attack */
    char realpath_buf[PATH_MAX];
    char* resolved = realpath(resolved_path, realpath_buf);

    if (!resolved) {
        /* path doesn't exist or is invalid */
        return 0;
    }

    /* also convert root directory to absolute path for comparison */
    char root_realpath_buf[PATH_MAX];
    char* root_resolved = realpath(root_dir, root_realpath_buf);
    if (!root_resolved) {
        /* root directory doesn't exist or is invalid */
        return 0;
    }

    /* ensure canonicalized path is within root directory */
    size_t root_dir_len = strlen(root_resolved);
    if (strncmp(resolved, root_resolved, root_dir_len) != 0) {
        /* path is not within root directory */
        return 0;
    }

    /* ensure path is under root directory (not root directory itself or parent
     * directory) */
    if (strlen(resolved) > root_dir_len && resolved[root_dir_len] != '/') {
        return 0;
    }

    /* copy canonicalized path back to output buffer */
    if (strlen(resolved) >= buffer_size) {
        return 0;
    }
    /* use safe string copy function */
    if (uvhttp_safe_strcpy(resolved_path, buffer_size, resolved) != 0) {
        return 0;
    }

    return 1;
}

int uvhttp_static_resolve_safe_path(const char* root_dir, const char* file_path,
                                    char* resolved_path, size_t buffer_size) {
    return resolve_safe_path_validated(root_dir, file_path, file_path,
                                       resolved_path, buffer_size);
}

/**
 * apply configured custom headers: "Name: value" lines separated by CRLF
 */
static void apply_custom_headers(uvhttp_response_t* response,
                                 const char* headers) {
    if (!response || !headers || !*headers) {
        return;
    }

    char buf[UVHTTP_MAX_HEADER_VALUE_SIZE];
    if (uvhttp_safe_strncpy(buf, headers, sizeof(buf)) != 0) {
        return;
    }

    char* line = buf;
    while (line && *line) {
        char* next = strstr(line, "\r\n");
        if (next) {
            *next = '\0';
        }

        char* colon = strchr(line, ':');
        if (colon && colon != line) {
            *colon = '\0';
            char* value = colon + 1;
            while (*value == ' ' || *value == '\t') {
                value++;
            }
            char* end = value + strlen(value);
            while (end > value && (end[-1] == ' ' || end[-1] == '\t')) {
                *--end = '\0';
            }
            if (*value) {
                uvhttp_response_set_header(response, line, value);
            }
        }

        line = next ? next + 2 : NULL;
    }
}

/**
 * main function to process static file request
 */
uvhttp_result_t uvhttp_static_handle_request(uvhttp_static_context_t* ctx,
                                             void* request, void* response) {
    if (!ctx || !request || !response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    const char* url = uvhttp_request_get_url(request);
    if (!url) {
        /* Handler owns the send: returning an error here would let the outer
         * dispatch overwrite the status with a generic 404. */
        uvhttp_send_error_response(response, 400, "Bad Request", NULL);
        return UVHTTP_OK;
    }

    /* parse URL path, remove query parameters */
    char clean_path[UVHTTP_MAX_PATH_SIZE];
    const char* query_start = strchr(url, '?');
    size_t path_len = query_start ? (size_t)(query_start - url) : strlen(url);

    if (path_len >= sizeof(clean_path)) {
        uvhttp_send_error_response(response, 414, "URI Too Long", NULL);
        return UVHTTP_OK;
    }

    /* use safe string copy */
    memcpy(clean_path, url, path_len);
    clean_path[path_len] = '\0';

    /* A request for "/" is resolved as the directory itself: the directory
     * branch below applies index_file and directory_listing. Mapping it to
     * index_file before resolution made both unreachable when the index was
     * absent - resolve_safe_path() requires an existing path, so the request
     * turned into a blanket 403. */

    /* build safe file path. The URL is validated in its encoded form and
     * decoded only for the filesystem lookup, so a file name with spaces or
     * non-ASCII bytes is reachable without weakening the traversal checks. */
    char decoded_path[UVHTTP_MAX_PATH_SIZE];
    if (url_path_decode(clean_path, decoded_path, sizeof(decoded_path)) != 0) {
        uvhttp_send_error_response(response, 414, "URI Too Long", NULL);
        return UVHTTP_OK;
    }
    char safe_path[UVHTTP_MAX_FILE_PATH_SIZE];
    if (!resolve_safe_path_validated(ctx->config.root_directory, clean_path,
                                     decoded_path, safe_path,
                                     sizeof(safe_path))) {
        /* Invalid (traversal) and nonexistent paths are indistinguishable here;
         * 404 avoids leaking which candidate paths exist under the root. */
        uvhttp_response_set_status(response, 404);
        return UVHTTP_ERROR_NOT_FOUND;
    }

    /* checkcache */
    uvhttp_lru_cache_entry_t* cache_entry = uvhttp_lru_cache_find(ctx->cache, safe_path);

    if (cache_entry) {
        /* The miss path negotiates a .gz sibling, so a cached response must
         * still advertise Vary even though the hit itself serves only one
         * variant; otherwise a shared cache could hand gzip bytes to a
         * client that never accepted them. */
        int vary = 0;
        size_t fp_len = strlen(cache_entry->file_path);
        if (fp_len > 3 &&
            strcmp(cache_entry->file_path + fp_len - 3, ".gz") == 0) {
            vary = 1;
        } else {
            char gz_path[UVHTTP_MAX_FILE_PATH_SIZE];
            struct stat gz_st;
            int n = snprintf(gz_path, sizeof(gz_path), "%s.gz",
                             cache_entry->file_path);
            vary = n > 0 && n < (int)sizeof(gz_path) &&
                   stat(gz_path, &gz_st) == 0;
        }
        if (vary) {
            uvhttp_response_set_header(response, "Vary", "Accept-Encoding");
        }
        /* send response from cache */
        if (precondition_failed(request, cache_entry->etag,
                                cache_entry->last_modified)) {
            uvhttp_response_set_status(response, 412);
            uvhttp_response_set_header(response, "Content-Type", "text/plain");
            uvhttp_response_send(response);
            return UVHTTP_OK;
        }
        int cond = conditional_status(request, cache_entry->etag,
                                      cache_entry->last_modified);
        if (cond) {
            uvhttp_response_set_status(response, cond);
            if (cond == 304) {
                set_304_validators(response, cache_entry->etag,
                                   cache_entry->last_modified);
            }
            apply_custom_headers(response, ctx->config.custom_headers);
        } else {
            size_t range_off = 0;
            size_t range_len = 0;
            uvhttp_range_result_t range_state = uvhttp_static_parse_range(
                uvhttp_request_get_header(request, "Range"),
                uvhttp_request_get_header(request, "If-Range"),
                cache_entry->etag, cache_entry->last_modified,
                cache_entry->content_length, &range_off, &range_len);
            if (range_state == UVHTTP_RANGE_UNSATISFIABLE) {
                char content_range[64];
                snprintf(content_range, sizeof(content_range), "bytes */%zu",
                         cache_entry->content_length);
                uvhttp_response_set_status(response, 416);
                uvhttp_response_set_header(response, "Content-Range",
                                           content_range);
                uvhttp_response_set_header(response, "Accept-Ranges", "bytes");
                apply_custom_headers(response, ctx->config.custom_headers);
            } else {
                int partial = range_state == UVHTTP_RANGE_SATISFIABLE;
                if (!partial) {
                    range_off = 0;
                    range_len = cache_entry->content_length;
                }
                uvhttp_static_set_response_headers(
                    response, cache_entry->file_path, range_len,
                    cache_entry->last_modified, cache_entry->etag);
                uvhttp_response_set_header(response, "Accept-Ranges", "bytes");
                if (partial) {
                    char content_range[64];
                    snprintf(content_range, sizeof(content_range),
                             "bytes %zu-%zu/%zu", range_off,
                             range_off + range_len - 1,
                             cache_entry->content_length);
                    uvhttp_response_set_header(response, "Content-Range",
                                               content_range);
                    uvhttp_response_set_status(response, 206);
                } else {
                    uvhttp_response_set_status(response, 200);
                }
                if (uvhttp_response_set_body(response,
                                             cache_entry->content + range_off,
                                             range_len) != UVHTTP_OK) {
                    uvhttp_send_error_response(response, 500,
                                               "Internal Server Error", NULL);
                    return UVHTTP_OK;
                }
                apply_custom_headers(response, ctx->config.custom_headers);
            }
        }
        uvhttp_response_send(response);
        return UVHTTP_OK;
    }

    /* cache miss, read file */
    size_t file_size;
    time_t last_modified;

    /* getfileinfo */
    if (get_file_info(safe_path, &file_size, &last_modified) != 0) {
        /* check if it's a directory */
        struct stat st;
        if (stat(safe_path, &st) == 0 && S_ISDIR(st.st_mode)) {
            /* A directory URL is canonical only with the trailing slash:
             * every href in the index/listing is relative to it. Redirect
             * before serving anything, keeping the query string. */
            size_t clean_len = strlen(clean_path);
            if (clean_len > 0 && clean_path[clean_len - 1] != '/') {
                const char* query = strchr(url, '?');
                char location[UVHTTP_MAX_PATH_SIZE + UVHTTP_MAX_URL_SIZE];
                int n = snprintf(location, sizeof(location), "%s/%s",
                                 clean_path, query ? query : "");
                if (n < 0 || (size_t)n >= sizeof(location)) {
                    uvhttp_send_error_response(response, 414, "URI Too Long",
                                               NULL);
                    return UVHTTP_OK;
                }
                uvhttp_response_set_status(response, 301);
                uvhttp_response_set_header(response, "Location", location);
                uvhttp_response_set_header(response, "Content-Type",
                                           "text/plain");
                uvhttp_response_send(response);
                return UVHTTP_OK;
            }
            if (ctx->config.enable_directory_listing) {
                /* generate directory list */
                char* dir_html =
                    generate_directory_listing(safe_path, clean_path);
                if (dir_html) {
                    uvhttp_response_set_status(response, 200);
                    uvhttp_response_set_header(response, "Content-Type",
                                               "text/html");
                    /* A listing larger than UVHTTP_MAX_BODY_SIZE is refused by
                     * set_body, and the ignored error used to go out as a 200
                     * with no body at all. It is not a server failure: the
                     * directory simply holds more than this server can list, so
                     * answer 404 like every other unservable path here (a 500
                     * would promise that retrying could work). */
                    uvhttp_error_t body_err = uvhttp_response_set_body(
                        response, dir_html, strlen(dir_html));
                    uvhttp_free(dir_html);
                    if (body_err != UVHTTP_OK) {
                        uvhttp_response_set_status(response, 404);
                        return UVHTTP_ERROR_NOT_FOUND;
                    }
                    apply_custom_headers(response, ctx->config.custom_headers);
                    /* Same contract as the cache and read paths: the handler
                     * owns the send; callers only translate the result. */
                    uvhttp_response_send(response);
                    return UVHTTP_OK;
                }
            }
            /* attemptaddindexfile */
            char index_path[UVHTTP_MAX_FILE_PATH_SIZE];
            int result = snprintf(index_path, sizeof(index_path), "%s/%s",
                                  safe_path, ctx->config.index_file);
            if (result >= (int)sizeof(index_path)) {
                uvhttp_send_error_response(response, 414, "URI Too Long", NULL);
                return UVHTTP_OK;
            }

            if (get_file_info(index_path, &file_size, &last_modified) == 0) {
                /* use safe string copy, auto-truncate if path too long */
                uvhttp_safe_strncpy(safe_path, index_path, sizeof(safe_path));
            } else {
                uvhttp_response_set_status(response, 404); /* Not Found */
                return UVHTTP_ERROR_NOT_FOUND;
            }
        } else {
            uvhttp_response_set_status(response, 404); /* Not Found */
            return UVHTTP_ERROR_NOT_FOUND;
        }
    }

    /* check file size limit to prevent DoS attacks */
    if (file_size > ctx->config.max_file_size) {
        UVHTTP_LOG_WARN("File too large: %s (size: %zu, limit: %zu)", safe_path,
                        file_size, ctx->config.max_file_size);
        uvhttp_send_error_response(response, 413, "Payload Too Large", NULL);
        return UVHTTP_OK;
    }

    /* check if a pre-compressed .gz version exists and client accepts gzip */
    int serving_gz = 0;
    char identity_path[UVHTTP_MAX_FILE_PATH_SIZE];
    uvhttp_safe_strncpy(identity_path, safe_path, sizeof(identity_path));
    if (file_size >= 512) { /* only precompress files >= 512 bytes */
        char gz_path[UVHTTP_MAX_FILE_PATH_SIZE];
        int ret = snprintf(gz_path, sizeof(gz_path), "%s.gz", safe_path);
        size_t gz_size;
        time_t gz_mtime;
        /* The .gz variant must obey the same limit as the original: switching
         * after the check above would bypass it. */
        if (ret > 0 && ret < (int)sizeof(gz_path) &&
            get_file_info(gz_path, &gz_size, &gz_mtime) == 0 && gz_size > 0 &&
            gz_size <= ctx->config.max_file_size) {
            /* Which representation is sent depends on Accept-Encoding, so a
             * shared cache must key on it whichever variant is chosen. */
            uvhttp_response_set_header(response, "Vary", "Accept-Encoding");
            const char* accept_encoding =
                uvhttp_request_get_header(request, "Accept-Encoding");
            if (accept_encoding &&
            uvhttp_accepts_content_coding(accept_encoding, "gzip")) {
                uvhttp_safe_strncpy(safe_path, gz_path, sizeof(safe_path));
                file_size = gz_size;
                last_modified = gz_mtime;
                serving_gz = 1;
            }
        }
    }

    /* for medium and large files (> 64KB), use sendfile zero-copy optimization
     * - performance optimization */
    if (file_size > UVHTTP_SENDFILE_MIN_FILE_SIZE) {
        /* getMIMEtype */
        char mime_type[UVHTTP_MAX_HEADER_VALUE_SIZE];
        uvhttp_static_get_mime_type(safe_path, mime_type, sizeof(mime_type));

        /* generateETag */
        char etag[UVHTTP_MAX_HEADER_VALUE_SIZE];
        uvhttp_static_generate_etag(safe_path, last_modified, file_size, etag,
                                    sizeof(etag));

        /* checkconditionrequest */
        if (precondition_failed(request, etag, last_modified)) {
            uvhttp_response_set_status(response, 412);
            uvhttp_response_set_header(response, "Content-Type", "text/plain");
            uvhttp_response_send(response);
            return UVHTTP_OK;
        }
        int cond = conditional_status(request, etag, last_modified);
        if (cond) {
            uvhttp_response_set_status(response, cond);
            if (cond == 304) {
                set_304_validators(response, etag, last_modified);
            }
            apply_custom_headers(response, ctx->config.custom_headers);
            uvhttp_response_send(response);
            return 0;
        }

        apply_custom_headers(response, ctx->config.custom_headers);

        /* Range (single byte range); 304 above already took precedence */
        size_t range_off = 0;
        size_t range_len = 0;
        uvhttp_range_result_t range_state = uvhttp_static_parse_range(
            uvhttp_request_get_header(request, "Range"),
            uvhttp_request_get_header(request, "If-Range"), etag,
            last_modified, file_size, &range_off, &range_len);
        if (range_state == UVHTTP_RANGE_UNSATISFIABLE) {
            char content_range[64];
            snprintf(content_range, sizeof(content_range), "bytes */%zu",
                     file_size);
            uvhttp_response_set_status(response, 416);
            uvhttp_response_set_header(response, "Content-Range",
                                       content_range);
            uvhttp_response_set_header(response, "Accept-Ranges", "bytes");
            uvhttp_response_send(response);
            return UVHTTP_OK;
        }
        if (range_state != UVHTTP_RANGE_SATISFIABLE) {
            range_off = 0;
            range_len = file_size;
        }

        /* use sendfile to send (pass config) */
        uvhttp_result_t sendfile_result = uvhttp_static_sendfile_with_config(
            safe_path, response, &ctx->config, range_off, range_len,
            serving_gz ? identity_path : NULL);
        if (sendfile_result != UVHTTP_OK) {
            UVHTTP_LOG_ERROR("sendfile failed: %s",
                             uvhttp_error_string(sendfile_result));
            /* fallback to chunked transfer for large files */
            /* chunked transfer avoids loading entire file into memory */
            int chunked_result = send_file_chunked(
                safe_path, file_size, last_modified, response, etag, safe_path,
                range_off, range_len);
            return chunked_result;
        } else {
            /* sendfilesuccess, return */
            return UVHTTP_OK;
        }
    }

    /* read file content (small file or fallback when sendfile fails) */
    char* file_content = read_file_content(safe_path, &file_size);
    if (!file_content) {
        uvhttp_send_error_response(response, 500, "Internal Server Error",
                                   NULL);
        return UVHTTP_OK;
    }

    /* getMIMEtype */
    char mime_type[UVHTTP_MAX_HEADER_VALUE_SIZE];
    uvhttp_static_get_mime_type(safe_path, mime_type, sizeof(mime_type));

    /* generateETag */
    char etag[UVHTTP_MAX_HEADER_VALUE_SIZE];
    uvhttp_static_generate_etag(safe_path, last_modified, file_size, etag,
                                sizeof(etag));

    /* checkconditionrequest */
    if (precondition_failed(request, etag, last_modified)) {
        uvhttp_response_set_status(response, 412);
        uvhttp_response_set_header(response, "Content-Type", "text/plain");
        uvhttp_response_send(response);
        return UVHTTP_OK;
    }
    int cond = conditional_status(request, etag, last_modified);
    if (cond) {
        uvhttp_free(file_content);
        uvhttp_response_set_status(response, cond);
        if (cond == 304) {
            set_304_validators(response, etag, last_modified);
        }
        apply_custom_headers(response, ctx->config.custom_headers);
        uvhttp_response_send(response);
        return UVHTTP_OK;
    }

    /* add to cache */
    if (uvhttp_lru_cache_put(ctx->cache, safe_path, file_content, file_size,
                             mime_type, last_modified, etag) != 0) {
        /* cache add failure, but still need to return content */
        uvhttp_log_safe_error(0, "static_cache", "Failed to cache file");
    }

    /* Range (single byte range); 304 above already took precedence */
    size_t range_off = 0;
    size_t range_len = 0;
    uvhttp_range_result_t range_state = uvhttp_static_parse_range(
        uvhttp_request_get_header(request, "Range"),
        uvhttp_request_get_header(request, "If-Range"), etag, last_modified,
        file_size, &range_off, &range_len);
    if (range_state == UVHTTP_RANGE_UNSATISFIABLE) {
        char content_range[64];
        snprintf(content_range, sizeof(content_range), "bytes */%zu",
                 file_size);
        uvhttp_free(file_content);
        uvhttp_response_set_status(response, 416);
        uvhttp_response_set_header(response, "Content-Range", content_range);
        uvhttp_response_set_header(response, "Accept-Ranges", "bytes");
        apply_custom_headers(response, ctx->config.custom_headers);
        uvhttp_response_send(response);
        return UVHTTP_OK;
    }
    int partial = range_state == UVHTTP_RANGE_SATISFIABLE;
    if (!partial) {
        range_off = 0;
        range_len = file_size;
    }

    /* sendresponse */
    uvhttp_static_set_response_headers(response, safe_path, range_len,
                                       last_modified, etag);
    uvhttp_response_set_header(response, "Accept-Ranges", "bytes");
    if (partial) {
        char content_range[64];
        snprintf(content_range, sizeof(content_range), "bytes %zu-%zu/%zu",
                 range_off, range_off + range_len - 1, file_size);
        uvhttp_response_set_header(response, "Content-Range", content_range);
        uvhttp_response_set_status(response, 206);
    } else {
        uvhttp_response_set_status(response, 200);
    }
    uvhttp_error_t body_err =
        uvhttp_response_set_body(response, file_content + range_off, range_len);

    /* cache_put and response_set_body both copy the content, so the
     * read_file_content buffer is owned by this function */
    uvhttp_free(file_content);

    if (body_err != UVHTTP_OK) {
        /* A 200 with no body looks like a truncated answer; the range was
         * satisfiable but we could not hold it (OOM, or a body limit below
         * the file size). */
        uvhttp_send_error_response(response, 500, "Internal Server Error",
                                   NULL);
        return UVHTTP_OK;
    }

    apply_custom_headers(response, ctx->config.custom_headers);
    uvhttp_response_send(response);

    return 0;
}

/**
 * cleanfilecache
 */
void uvhttp_static_clear_cache(uvhttp_static_context_t* ctx) {
    if (!ctx || !ctx->cache)
        return;

    uvhttp_lru_cache_clear(ctx->cache);
}

/**
 * getcachestatisticsinfo
 */
void uvhttp_static_get_cache_stats(uvhttp_static_context_t* ctx,
                                   size_t* total_memory_usage, int* entry_count,
                                   int* hit_count, int* miss_count,
                                   int* eviction_count) {
    if (!ctx || !ctx->cache) {
        if (total_memory_usage)
            *total_memory_usage = 0;
        if (entry_count)
            *entry_count = 0;
        if (hit_count)
            *hit_count = 0;
        if (miss_count)
            *miss_count = 0;
        if (eviction_count)
            *eviction_count = 0;
        return;
    }

    uvhttp_lru_cache_get_stats(ctx->cache, total_memory_usage, entry_count,
                               hit_count, miss_count, eviction_count);
}

/**
 * get cache hit rate
 */
double uvhttp_static_get_cache_hit_rate(uvhttp_static_context_t* ctx) {
    if (!ctx || !ctx->cache) {
        return 0.0;
    }

    size_t total_memory_usage;
    int entry_count, hit_count, miss_count, eviction_count;

    uvhttp_lru_cache_get_stats(ctx->cache, &total_memory_usage, &entry_count,
                               &hit_count, &miss_count, &eviction_count);

    if (hit_count + miss_count == 0) {
        return 0.0;
    }

    return (double)hit_count / (hit_count + miss_count) * 100.0;
}

/**
 * clean expired cache entry
 */
int uvhttp_static_cleanup_expired_cache(uvhttp_static_context_t* ctx) {
    if (!ctx || !ctx->cache) {
        return 0;
    }

    return uvhttp_lru_cache_cleanup_expired(ctx->cache);
}

/* ========== static file middleware implementation ========== */

/**

 * cache prewarm: preload specified file to cache

 */

uvhttp_result_t uvhttp_static_prewarm_cache(uvhttp_static_context_t* ctx,

                                            const char* file_path) {

    if (!ctx || !file_path) {

        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* build complete file path */

    char full_path[UVHTTP_MAX_FILE_PATH_SIZE];

    int result = snprintf(full_path, sizeof(full_path), "%s/%s",

                          ctx->config.root_directory, file_path);

    if (result >= (int)sizeof(full_path)) {

        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* check if file exists */
    struct stat st;
    if (stat(full_path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return UVHTTP_ERROR_NOT_FOUND;
    }

    /* getfileinfo */
    size_t file_size = (size_t)st.st_size;
    time_t last_modified = st.st_mtime;

    /* checkfilesizelimit */
    if (file_size > ctx->config.max_file_size) {
        UVHTTP_LOG_WARN("File too large for prewarming: %s (size: %zu)",
                        file_path, file_size);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* readfilecontent */
    char* file_content = read_file_content(full_path, &file_size);
    if (!file_content) {
        UVHTTP_LOG_ERROR("Failed to read file for prewarming: %s", file_path);
        return UVHTTP_ERROR_SERVER_INIT;
    }

    /* getMIMEtype */
    char mime_type[UVHTTP_MAX_HEADER_VALUE_SIZE];
    uvhttp_static_get_mime_type(full_path, mime_type, sizeof(mime_type));

    /* generateETag */
    char etag[UVHTTP_MAX_HEADER_VALUE_SIZE];
    uvhttp_static_generate_etag(full_path, last_modified, file_size, etag,
                                sizeof(etag));

    /* add to cache */
    /* uvhttp_lru_cache_put copies the content internally (it allocates
     * new_content and memcpy's, src/uvhttp_lru_cache.c:470-471) — it does NOT
     * take ownership of the caller's pointer. Releasing file_content only on
     * the failure path leaked the whole file buffer on every successful
     * prewarm. AddressSanitizer could not see this because STATIC_FILES
     * defaults to OFF, leaving uvhttp_static.c out of the ASan build entirely.
     */
    uvhttp_error_t cache_result =
        uvhttp_lru_cache_put(ctx->cache, full_path, file_content, file_size,
                             mime_type, last_modified, etag);
    uvhttp_free(file_content);
    if (cache_result != UVHTTP_OK) {
        UVHTTP_LOG_WARN("Failed to cache file for prewarming: %s", file_path);
        return cache_result;
    }

    UVHTTP_LOG_INFO("Prewarmed cache: %s (size: %zu)", file_path, file_size);
    return UVHTTP_OK;
}

/**
 * cache prewarm: preload all files in directory
 */
int uvhttp_static_prewarm_directory(uvhttp_static_context_t* ctx,
                                    const char* dir_path, int max_files) {
    if (!ctx || !dir_path) {
        UVHTTP_LOG_ERROR("Invalid parameters for directory prewarming");
        return -1;
    }

    if (!ctx->cache) {
        UVHTTP_LOG_ERROR("Cache not initialized for prewarming");
        return -1;
    }

    /* build complete directory path */
    char full_dir_path[UVHTTP_MAX_FILE_PATH_SIZE];
    int result = snprintf(full_dir_path, sizeof(full_dir_path), "%s/%s",
                          ctx->config.root_directory, dir_path);
    if (result >= (int)sizeof(full_dir_path)) {
        UVHTTP_LOG_ERROR("Directory path too long: %s", dir_path);
        return -1;
    }

    /* check if directory exists */
    struct stat st;
    if (stat(full_dir_path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        UVHTTP_LOG_ERROR("Directory not found: %s", dir_path);
        return -1;
    }

    /* opendirectory */
    DIR* dir = opendir(full_dir_path);
    if (!dir) {
        UVHTTP_LOG_ERROR("Failed to open directory: %s (errno: %d)", dir_path,
                         errno);
        return -1;
    }

    int prewarmed_count = 0;
    struct dirent* entry;

    while ((entry = readdir(dir)) != NULL) {
        /* skip . and .. */
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        /* skipdirectory */
        if (entry->d_type == DT_DIR) {
            continue;
        }

        /* checkfilecountlimit */
        if (max_files > 0 && prewarmed_count >= max_files) {
            UVHTTP_LOG_INFO("Reached max files limit for prewarming: %d",
                            max_files);
            break;
        }

        /* build relative path */
        char relative_path[UVHTTP_MAX_FILE_PATH_SIZE];
        result = snprintf(relative_path, sizeof(relative_path), "%s/%s",
                          dir_path, entry->d_name);
        if (result < 0 || result >= (int)sizeof(relative_path)) {
            UVHTTP_LOG_WARN("File path too long, skipping: %s/%s", dir_path,
                            entry->d_name);
            continue;
        }

        /* prewarmfile */
        if (uvhttp_static_prewarm_cache(ctx, relative_path) == UVHTTP_OK) {
            prewarmed_count++;
        } else {
            UVHTTP_LOG_WARN("Failed to prewarm file: %s", relative_path);
        }
    }

    closedir(dir);

    UVHTTP_LOG_INFO("Prewarmed directory: %s (%d files)", dir_path,
                    prewarmed_count);
    return prewarmed_count;
}

/* ============ zero-copy optimization: sendfile implementation ============ */

/* sendfile contextstructure */
typedef struct {
    uv_fs_t open_req;
    uv_fs_t sendfile_req;
    uv_fs_t close_req;
    uv_file in_fd;
    uvhttp_response_t* response;
    uv_loop_t* loop; /* event loop, outlives connection (response/client may
                        be freed on disconnect) */
    char* file_path;
    size_t file_size;
    size_t bytes_sent;
    int64_t offset;
    int completed;
    int timed_out;            /* timeout fired: defer free until the pending
                               * uv_fs_sendfile callback has run */
    int failed;               /* transfer ended early: the body is shorter than
                               * the declared Content-Length, so the connection
                               * must not be reused */
    uv_os_fd_t out_fd;        /* output file descriptor */
    uint64_t start_time;      /* start time (for timeout detection) */
    int retry_count;          /* retry count */
    int timeout_ms;           /* timeout time (milliseconds) */
    int max_retry;            /* maximum retry count */
    size_t chunk_size;        /* chunk size */
    int cork_enabled;         /* TCP_CORK enabled or not */
    uv_timer_t timeout_timer; /* timeout timer */
} sendfile_context_t;

/* sendfile default config (macro definition) - performance optimization */
#    define SENDFILE_DEFAULT_TIMEOUT_MS UVHTTP_SENDFILE_DEFAULT_TIMEOUT_MS
#    define SENDFILE_DEFAULT_MAX_RETRY UVHTTP_SENDFILE_DEFAULT_MAX_RETRY
#    define SENDFILE_DEFAULT_CHUNK_SIZE UVHTTP_SENDFILE_DEFAULT_CHUNK_SIZE
#    define SENDFILE_MIN_FILE_SIZE UVHTTP_SENDFILE_MIN_FILE_SIZE

/**
 * initialize sendfile context's config parameters
 *
 * @param ctx sendfile context
 * @param file_size filesize
 * @param config config parameter (can be NULL)
 */
static void init_sendfile_config(sendfile_context_t* ctx, size_t file_size,
                                 const uvhttp_static_config_t* config) {
    /* read sendfile parameters from config */
    if (config && config->sendfile_timeout_ms > 0) {
        ctx->timeout_ms = config->sendfile_timeout_ms;
    } else {
        ctx->timeout_ms = SENDFILE_DEFAULT_TIMEOUT_MS;
    }

    if (config && config->sendfile_max_retry > 0) {
        ctx->max_retry = config->sendfile_max_retry;
    } else {
        ctx->max_retry = SENDFILE_DEFAULT_MAX_RETRY;
    }

    if (config && config->sendfile_chunk_size > 0) {
        ctx->chunk_size = config->sendfile_chunk_size;
    } else {
        /* performance optimization: dynamically adjust chunk size based on file
         * size */
        if (file_size < UVHTTP_FILE_SIZE_SMALL) {
            /* small file (< 1MB): use smaller chunk, reduce memory usage */
            ctx->chunk_size = UVHTTP_CHUNK_SIZE_SMALL;
        } else if (file_size < UVHTTP_FILE_SIZE_MEDIUM) {
            /* medium file (1-10MB): use default chunk */
            ctx->chunk_size = SENDFILE_DEFAULT_CHUNK_SIZE;
        } else {
            /* large file (> 10MB): use larger chunk, reduce system call count
             */
            ctx->chunk_size = UVHTTP_CHUNK_SIZE_LARGE;
        }
    }
}

/* sendfile callbackfunction */
/* fileclosecallback */
static void on_file_close(uv_fs_t* req);

/* timeoutcallbackfunction */
static void on_sendfile_timeout(uv_timer_t* timer) {
    sendfile_context_t* ctx = (sendfile_context_t*)timer->data;

    if (!ctx || ctx->completed) {
        return;
    }

    UVHTTP_LOG_ERROR("sendfile timeout: %s (sent %zu/%zu bytes, elapsed %dms)",
                     ctx->file_path, ctx->bytes_sent, ctx->file_size,
                     ctx->timeout_ms);

    /* Mark complete and remember that cleanup must wait for the in-flight
     * sendfile callback. Freeing the context here would leave the pending
     * uv_fs_t->data and on_sendfile_complete dereferencing freed memory. */
    ctx->completed = 1;
    ctx->timed_out = 1;
    ctx->failed = 1;

    /* A sendfile stuck in the thread pool (blocked on a full socket) cannot be
     * cancelled. Wake it and flush what TCP_CORK is holding: the write then
     * fails, the pending callback runs, and on_file_close can close the
     * connection exactly once. */
    if (ctx->cork_enabled) {
        int cork = 0;
        setsockopt(ctx->out_fd, IPPROTO_TCP, TCP_CORK, &cork, sizeof(cork));
        ctx->cork_enabled = 0;
    }
    shutdown(ctx->out_fd, SHUT_WR);

    /* stop timer */
    uv_timer_stop(timer);
    uv_close((uv_handle_t*)timer, NULL);

    /* Cancel the pending fs request. libuv still invokes its callback with
     * UV_ECANCELED; that callback closes the file and frees ctx. If the
     * request already completed, uv_cancel fails and the pending callback
     * does the same. Either way exactly one cleanup path remains. */
    (void)uv_cancel((uv_req_t*)&ctx->sendfile_req);
}

/* The header block was sent with response=NULL precisely so its write
 * completion would not restart HTTP reads. This is the single terminal point
 * for every sendfile transfer (success, error, timeout), so it is the one
 * place that may now hand the connection back to the HTTP state machine —
 * after the last body chunk is on the wire, never before. */
static void sendfile_finish_connection(uvhttp_response_t* resp, int failed) {
    if (!resp || !resp->client || !resp->client->data) {
        return;
    }
    uvhttp_connection_t* conn = (uvhttp_connection_t*)resp->client->data;
    /* A failed transfer already put a Content-Length on the wire but cannot
     * deliver the rest of the body. Reusing the connection would desync the
     * client, so failures close it just like Connection: close. */
    if (failed || !resp->keepalive) {
        uvhttp_connection_close(conn);
    }
#    if UVHTTP_FEATURE_WEBSOCKET
    else if (!conn->is_websocket) {
#    else
    else {
#    endif
        uvhttp_connection_schedule_restart_read(conn);
    }
}

/* sendfile callbackfunction */
/* fileclosecallback */
static void on_file_close(uv_fs_t* req) {
    sendfile_context_t* ctx = (sendfile_context_t*)req->data;

    if (req->result < 0) {
        UVHTTP_LOG_ERROR("Failed to close file: %s", uv_strerror(req->result));
    }

    uv_fs_req_cleanup(req);

    /* releasecontextmemory */
    if (ctx) {
        sendfile_finish_connection(ctx->response, ctx->failed);
        if (ctx->file_path) {
            uvhttp_free(ctx->file_path);
            ctx->file_path = NULL;
        }
        uvhttp_free(ctx);
    }
}

/* sendfile callbackfunction */
static void on_sendfile_complete(uv_fs_t* req) {
    sendfile_context_t* ctx = (sendfile_context_t*)req->data;

    if (!ctx) {
        return;
    }
    if (ctx->timed_out) {
        /* The timeout already declared the transfer finished. This is the
         * last callback holding a reference to ctx, so close the fd and let
         * on_file_close release it. Must not touch ctx fields after the
         * close request is issued. */
        uv_fs_req_cleanup(req);
        uv_fs_close(ctx->loop, &ctx->close_req, ctx->in_fd, on_file_close);
        return;
    }
    if (ctx->completed) {
        return;
    }

    /* getevent loop */
    uv_loop_t* loop = ctx->loop;

    /* stop timeout timer (if still running) */
    if (!uv_is_closing((uv_handle_t*)&ctx->timeout_timer)) {
        uv_timer_stop(&ctx->timeout_timer);
        uv_close((uv_handle_t*)&ctx->timeout_timer, NULL);
    }

    /* check if send complete or error */
    if (req->result < 0) {
        UVHTTP_LOG_ERROR("sendfile failed: %s", uv_strerror(req->result));

        /* check if can retry */
        if (ctx->retry_count < ctx->max_retry &&
            (req->result == UV_EINTR || req->result == UV_EAGAIN)) {
            ctx->retry_count++;
            UVHTTP_LOG_INFO("Retrying sendfile: %s (attempt %d/%d)",
                            ctx->file_path, ctx->retry_count, ctx->max_retry);

            /* retrysend */
            size_t remaining = ctx->file_size - ctx->offset;
            size_t chunk_size =
                (remaining > ctx->chunk_size) ? ctx->chunk_size : remaining;

            uv_fs_req_cleanup(req);
            int resend_result = uv_fs_sendfile(
                loop, &ctx->sendfile_req, ctx->out_fd, ctx->in_fd, ctx->offset,
                chunk_size, on_sendfile_complete);
            /* socket may be closed (client disconnect): sync failure means no
             * callback will fire, so release ctx via on_file_close */
            if (resend_result < 0) {
                ctx->failed = 1;
                uv_fs_close(loop, &ctx->close_req, ctx->in_fd, on_file_close);
                return;
            }
            return;
        }

        /* send failure, close file and clean */
        ctx->failed = 1;
        uv_fs_req_cleanup(req);
        uv_fs_close(loop, &ctx->close_req, ctx->in_fd, on_file_close);
        return;
    }

    ctx->bytes_sent += req->result;
    ctx->offset += req->result;

    /* check if send complete */
    if (ctx->offset >= (int64_t)ctx->file_size) {
        /* stop timeout timer */
        if (!uv_is_closing((uv_handle_t*)&ctx->timeout_timer)) {
            uv_timer_stop(&ctx->timeout_timer);
            uv_close((uv_handle_t*)&ctx->timeout_timer, NULL);
        }

        /* closefile */
        uv_fs_req_cleanup(req);
        uv_fs_close(loop, &ctx->close_req, ctx->in_fd, on_file_close);

        /* mark complete */
        ctx->completed = 1;

        /* performance optimization: disable TCP_CORK to send buffered data */
        if (ctx->cork_enabled) {
            int cork = 0;
            setsockopt(ctx->out_fd, IPPROTO_TCP, TCP_CORK, &cork, sizeof(cork));
            ctx->cork_enabled = 0;
        }

        UVHTTP_LOG_INFO("sendfile completed: %s (%zu bytes)", ctx->file_path,
                        ctx->bytes_sent);
    } else {
        /* continue sending remaining data */
        size_t remaining = ctx->file_size - ctx->offset;
        size_t chunk_size =
            (remaining > ctx->chunk_size) ? ctx->chunk_size : remaining;

        uv_fs_req_cleanup(req);
        int resend_result =
            uv_fs_sendfile(loop, &ctx->sendfile_req, ctx->out_fd, ctx->in_fd,
                           ctx->offset, chunk_size, on_sendfile_complete);
        /* socket may be closed (client disconnect): sync failure means no
         * callback will fire, so release ctx via on_file_close */
        if (resend_result < 0) {
            ctx->failed = 1;
            uv_fs_close(loop, &ctx->close_req, ctx->in_fd, on_file_close);
            return;
        }

        /* restart timeout timer */
        if (!uv_is_closing((uv_handle_t*)&ctx->timeout_timer)) {
            uv_timer_start(&ctx->timeout_timer, on_sendfile_timeout,
                           ctx->timeout_ms, 0);
        }
    }
}

/**
 * set sendfile configparameter
 */
uvhttp_error_t uvhttp_static_set_sendfile_config(uvhttp_static_context_t* ctx,
                                                 int timeout_ms, int max_retry,
                                                 size_t chunk_size) {
    if (!ctx) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* set config value (0 means use default value) */
    if (timeout_ms > 0) {
        ctx->config.sendfile_timeout_ms = timeout_ms;
    }
    if (max_retry > 0) {
        ctx->config.sendfile_max_retry = max_retry;
    }
    if (chunk_size > 0) {
        ctx->config.sendfile_chunk_size = chunk_size;
    }

    return UVHTTP_OK;
}

/**
 * set maximum file size limit
 */
uvhttp_error_t uvhttp_static_set_max_file_size(uvhttp_static_context_t* ctx,
                                               size_t max_file_size) {
    if (!ctx) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* set config value (0 means use default value from
     * UVHTTP_STATIC_MAX_FILE_SIZE) */
    if (max_file_size > 0) {
        ctx->config.max_file_size = max_file_size;
    } else {
        ctx->config.max_file_size = UVHTTP_STATIC_MAX_FILE_SIZE;
    }

    return UVHTTP_OK;
}

/**
 * set cache configuration
 */
uvhttp_error_t uvhttp_static_set_cache_config(uvhttp_static_context_t* ctx,
                                              size_t max_cache_size,
                                              int max_entries, int cache_ttl) {
    if (!ctx) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* update config values (0 means no change) */
    if (max_cache_size > 0) {
        ctx->config.max_cache_size = max_cache_size;
        uvhttp_lru_cache_set_max_memory_usage(ctx->cache, max_cache_size);
    }
    if (max_entries > 0) {
        ctx->config.max_cache_entries = max_entries;
        uvhttp_lru_cache_set_max_entries(ctx->cache, max_entries);
    }
    /* cache_ttl < 0 means no change; 0 is a real value (never expire) and
     * must reach the cache, not be swallowed by the no-change sentinel. */
    if (cache_ttl >= 0) {
        ctx->config.cache_ttl = cache_ttl;
        uvhttp_lru_cache_set_cache_ttl(ctx->cache, cache_ttl);
    }

    return UVHTTP_OK;
}

/* internal function: sendfile with config */
static uvhttp_result_t uvhttp_static_sendfile_with_config(
    const char* file_path, void* response, const uvhttp_static_config_t* config,
    size_t offset, size_t length, const char* mime_path) {
    /* Reject NULL arguments before open()/dereferences: open(NULL) is
     * undefined behavior (glibc returns EFAULT, other libcs may crash) and a
     * NULL response was only "safe" because that open failed first. */
    if (!file_path || !response) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    uvhttp_response_t* resp = (uvhttp_response_t*)response;
    int partial = 1; /* offset/length are finalised after fstat */
    char content_range[64];

    /* Open once and derive the size from the descriptor: stat() followed by
     * open() races with a symlink swapped in after realpath verification.
     * O_NOFOLLOW rejects a symlink at the final component. */
    int fd = open(file_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        UVHTTP_LOG_ERROR("Failed to open file: %s", file_path);
        return UVHTTP_ERROR_NOT_FOUND;
    }

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        UVHTTP_LOG_ERROR("Not a regular file: %s", file_path);
        close(fd);
        return UVHTTP_ERROR_NOT_FOUND;
    }

    size_t file_size = (size_t)st.st_size;

    /* strategy selection */
    if (file_size < UVHTTP_STATIC_SMALL_FILE_THRESHOLD) {
        /* small file: use optimized system call (open + read + close), avoid
         * stdio overhead */
        UVHTTP_LOG_DEBUG(
            "Small file detected, using optimized I/O: %s (%zu bytes)",
            file_path, file_size);

        /* fd is already open */

        /* readfilecontent: only the requested window (Range) */
        char* buffer = (char*)uvhttp_alloc(length + 1);
        if (!buffer) {
            close(fd);
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }

        if (lseek(fd, (off_t)offset, SEEK_SET) < 0) {
            close(fd);
            uvhttp_free(buffer);
            return UVHTTP_ERROR_RESPONSE_SEND;
        }
        ssize_t bytes_read = read(fd, buffer, length);
        close(fd);

        if (bytes_read < 0) {
            UVHTTP_LOG_ERROR("Failed to read file: %s", file_path);
            uvhttp_free(buffer);
            return UVHTTP_ERROR_RESPONSE_SEND;
        }

        /* setresponse */
        char mime_type[UVHTTP_MAX_HEADER_VALUE_SIZE];
        uvhttp_static_get_mime_type(mime_path ? mime_path : file_path,
                                    mime_type, sizeof(mime_type));

        partial = (offset != 0) || (length != file_size);
        uvhttp_response_set_status(resp, partial ? 206 : 200);
        uvhttp_response_set_header(resp, "Content-Type", mime_type);
        if (mime_path) {
            /* The file on disk is the pre-compressed .gz variant; the MIME
             * type above describes the decoded representation. */
            uvhttp_response_set_header(resp, "Content-Encoding", "gzip");
        }
        uvhttp_response_set_header(resp, "Accept-Ranges", "bytes");
        if (partial) {
            snprintf(content_range, sizeof(content_range), "bytes %zu-%zu/%zu",
                     offset, offset + (size_t)bytes_read - 1, file_size);
            uvhttp_response_set_header(resp, "Content-Range", content_range);
        }
        uvhttp_response_set_body(resp, buffer, (size_t)bytes_read);

        uvhttp_free(buffer);
        return UVHTTP_OK;
    } else {
        /* Medium and large files use the same chunked sendfile path;
         * init_sendfile_config picks the chunk size from the file size. */
        /* medium file: use chunked async sendfile (same as large file) */
        UVHTTP_LOG_DEBUG("Sendfile transfer: %s (%zu bytes)",
                         file_path, file_size);

        /* getevent loop */
        uv_loop_t* loop = uv_handle_get_loop((uv_handle_t*)resp->client);

        /* create sendfile context */
        sendfile_context_t* ctx =
            (sendfile_context_t*)uvhttp_alloc(sizeof(sendfile_context_t));
        if (!ctx) {
            close(fd);
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }

        memset(ctx, 0, sizeof(sendfile_context_t));
        ctx->response = resp;
        ctx->loop = loop;
        ctx->file_size = length;
        ctx->offset = (int64_t)offset;
        ctx->bytes_sent = 0;
        ctx->completed = 0;
        ctx->start_time = uv_now(loop);
        ctx->retry_count = 0;
        ctx->sendfile_req.data = ctx; /* setcallbackdata */
        ctx->close_req.data = ctx;    /* on_file_close releases ctx via this */
        ctx->cork_enabled = 0;        /* initialize as disabled */

        /* initializeconfigparameter */
        init_sendfile_config(ctx, length, config);

        /* allocatefilepathmemory */
        size_t path_len = strlen(file_path);
        ctx->file_path = (char*)uvhttp_alloc(path_len + 1);
        if (!ctx->file_path) {
            close(fd);
            uvhttp_free(ctx);
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }
        memcpy(ctx->file_path, file_path, path_len);
        ctx->file_path[path_len] = '\0';

        /* get output file descriptor */
        int fd_result = uv_fileno((uv_handle_t*)resp->client, &ctx->out_fd);
        if (fd_result < 0) {
            UVHTTP_LOG_ERROR("Failed to get client fd: %s",
                             uv_strerror(fd_result));
            close(fd);
            uvhttp_free(ctx->file_path);
            uvhttp_free(ctx);
            return UVHTTP_ERROR_SERVER_INIT;
        }

        /* reuse the descriptor already opened above */
        ctx->in_fd = fd;

        /* getMIMEtype */
        char mime_type[UVHTTP_MAX_HEADER_VALUE_SIZE];
        uvhttp_static_get_mime_type(mime_path ? mime_path : file_path,
                                    mime_type, sizeof(mime_type));

        char content_length[64];
        snprintf(content_length, sizeof(content_length), "%zu", length);

        partial = (offset != 0) || (length != file_size);
        uvhttp_response_set_status(resp, partial ? 206 : 200);
        uvhttp_response_set_header(resp, "Content-Type", mime_type);
        if (mime_path) {
            uvhttp_response_set_header(resp, "Content-Encoding", "gzip");
        }
        uvhttp_response_set_header(resp, "Content-Length", content_length);
        uvhttp_response_set_header(resp, "Accept-Ranges", "bytes");
        if (partial) {
            snprintf(content_range, sizeof(content_range), "bytes %zu-%zu/%zu",
                     offset, offset + length - 1, file_size);
            uvhttp_response_set_header(resp, "Content-Range", content_range);
        }

        /* The body is streamed asynchronously after these headers. HTTP reads
         * are NOT implicitly stopped when a request is parsed, so without
         * this pause a second request arriving mid-transfer is parsed while
         * parsing_complete is still set (and hits the pipeline guard), or its
         * response is written between sendfile chunks. Pause here; the idle
         * handle scheduled by on_file_close resets parser state and resumes
         * reads once the last body byte has been written. */
        if (resp->client &&
            ((uv_stream_t*)resp->client)->type == UV_TCP) {
            uv_read_stop((uv_stream_t*)resp->client);
        }

        /* build response header data */
        char* header_data = NULL;
        size_t header_length = 0;
        uvhttp_error_t build_result =
            uvhttp_response_build_data(resp, &header_data, &header_length);
        if (build_result != UVHTTP_OK) {
            UVHTTP_LOG_ERROR("Failed to build response headers: %s",
                             uvhttp_error_string(build_result));
            ctx->failed = 1;
            uv_fs_close(loop, &ctx->close_req, ctx->in_fd, on_file_close);
            return build_result;
        }

        /* send response headers (using send_raw, don't mark response as
         * complete) */
        /* response=NULL: the header write's completion must NOT restart HTTP
         * reads. sendfile streams the body afterwards; restarting here lets
         * a pipelined second request be dispatched and interleaved into the
         * middle of this body. on_file_close hands the connection back once
         * the last chunk is written. */
        uvhttp_error_t send_result = uvhttp_response_send_raw(
            header_data, header_length, resp->client, NULL);
        uvhttp_free(header_data); /* release built response header data */

        if (send_result != UVHTTP_OK) {
            UVHTTP_LOG_ERROR("Failed to send response headers: %s",
                             uvhttp_error_string(send_result));
            ctx->failed = 1;
            uv_fs_close(loop, &ctx->close_req, ctx->in_fd, on_file_close);
            return send_result;
        }

        /* HEAD: Content-Length was built from the real file size, but no body
         * bytes may follow. Close the descriptor through the normal terminal
         * path so the connection is handed back exactly once. */
        if (resp->head_request) {
            uv_fs_close(loop, &ctx->close_req, ctx->in_fd, on_file_close);
            return UVHTTP_OK;
        }

        /* performance optimization: enable TCP_CORK to optimize large file
         * transmission */
        int cork = 1;
        setsockopt(ctx->out_fd, IPPROTO_TCP, TCP_CORK, &cork, sizeof(cork));
        ctx->cork_enabled = 1;

        /* initialize timeout timer */
        int timer_result = uv_timer_init(loop, &ctx->timeout_timer);
        if (timer_result != 0) {
            UVHTTP_LOG_ERROR("Failed to init timeout timer: %s",
                             uv_strerror(timer_result));
            sendfile_finish_connection(resp, 1);
            close(ctx->in_fd);
            uvhttp_free(ctx->file_path);
            uvhttp_free(ctx);
            return UVHTTP_ERROR_SERVER_INIT;
        }
        ctx->timeout_timer.data = ctx;

        /* start chunked sendfile (send config's chunk size each time) */
        size_t chunk_size = ctx->chunk_size;

        uv_timer_start(&ctx->timeout_timer, on_sendfile_timeout,
                       ctx->timeout_ms, 0);

        int sendfile_result =
            uv_fs_sendfile(loop, &ctx->sendfile_req, ctx->out_fd, ctx->in_fd,
                           ctx->offset, chunk_size, on_sendfile_complete);

        /* check if sendfile failed synchronously or no data */
        if (sendfile_result < 0) {
            UVHTTP_LOG_ERROR("Failed to start sendfile: %s",
                             uv_strerror(sendfile_result));
            /* clean resources */
            uv_timer_stop(&ctx->timeout_timer);
            uv_close((uv_handle_t*)&ctx->timeout_timer, NULL);
            ctx->failed = 1;
            /* on_file_close (close_req.data == ctx) frees file_path + ctx */
            uv_fs_close(loop, &ctx->close_req, ctx->in_fd, on_file_close);
            return UVHTTP_ERROR_RESPONSE_SEND;
        }

        return UVHTTP_OK;

    }
}

/* zero-copy send static file (mixed strategy) - use default config */
uvhttp_result_t uvhttp_static_sendfile(const char* file_path, void* response) {
    /* call internal function, use NULL config (use default value);
     * offset 0 + length 0 means "the whole file" */
    return uvhttp_static_sendfile_with_config(file_path, response, NULL, 0, 0,
                                              NULL);
}

#endif /* UVHTTP_FEATURE_STATIC_FILES */
