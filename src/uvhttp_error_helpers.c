/* UVHTTP Error Handling Helper Functions Implementation */

#include "uvhttp_error_helpers.h"

#include "uvhttp_allocator.h"
#include "uvhttp_config.h"
#include "uvhttp_error_handler.h"
#include "uvhttp_logging.h"
#include "uvhttp_utils.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Sensitive information keyword list */
static const char* sensitive_keywords[] = {
    "password", "passwd",     "secret",  "key",     "token",
    "auth",     "credential", "private", "session", NULL};

/**
 * Check if string contains sensitive information
 */
static int contains_sensitive_info(const char* str) {
    if (!str)
        return FALSE;

    /* Scan the WHOLE message (not a truncated prefix, which would let a
     * sensitive word beyond the first UVHTTP_ERROR_MESSAGE_BUFFER_SIZE bytes
     * bypass the filter) for whole-word occurrences of any sensitive keyword.
     * Word boundaries prevent false positives such as "key" inside "monkey"
     * or "auth" inside "author". */
    for (int i = 0; sensitive_keywords[i]; i++) {
        const char* kw = sensitive_keywords[i];
        size_t kwlen = strlen(kw);
        const char* p = str;
        while (*p) {
            size_t j = 0;
            while (j < kwlen && p[j] &&
                   tolower((unsigned char)p[j]) == (unsigned char)kw[j]) {
                j++;
            }
            if (j == kwlen) {
                int before_ok = (p == str) || !isalnum((unsigned char)p[-1]);
                int after_ok = !isalnum((unsigned char)p[kwlen]);
                if (before_ok && after_ok) {
                    return TRUE;
                }
            }
            p++;
        }
    }
    return FALSE;
}

void uvhttp_handle_memory_failure(const char* context,
                                  void (*cleanup_func)(void*),
                                  void* cleanup_data) {
    if (context) {
        UVHTTP_LOG_ERROR("Memory allocation failed in %s\n", context);
    }

    if (cleanup_func && cleanup_data) {
        cleanup_func(cleanup_data);
    }
}

void uvhttp_handle_write_error(uv_write_t* req, int status,
                               const char* context) {
    if (!req)
        return;

    char safe_msg[UVHTTP_ERROR_CONTEXT_BUFFER_SIZE];
    /* NOTE: do NOT use uv_strerror(status) here. For status values outside the
     * libuv errno map (this includes status==0 on the success path AND any
     * other non-mapped/internal code), uv_strerror falls through to
     * uv__unknown_err_code, which uv__strdup's "Unknown system error N" and
     * never frees it - a real leak observed under ASan. uv_strerror_r writes
     * the description into a caller-provided buffer and never allocates,
     * regardless of the status value. This mirrors the reasoning in
     * uvhttp_log_safe_error. */
    char err_desc[UVHTTP_ERROR_CONTEXT_BUFFER_SIZE];
    uv_strerror_r(status, err_desc, sizeof(err_desc));

    if (uvhttp_sanitize_error_message(err_desc, safe_msg, sizeof(safe_msg)) ==
        0) {
        UVHTTP_LOG_ERROR("Write error in %s: %s\n", context, safe_msg);
    } else {
        UVHTTP_LOG_ERROR("Write error in %s: (error %d)\n", context, status);
    }

    (void)context;
    uvhttp_free(req);
}

void uvhttp_log_safe_error(int error_code, const char* context,
                           const char* user_msg) {
    char safe_buffer[UVHTTP_ERROR_LOG_BUFFER_SIZE];
    /* Note: error_code is a UVHTTP error code and must be resolved with
     * uvhttp_error_string, not uv_strerror. For an unknown code (one that is
     * not a libuv errno), uv_strerror strdups "Unknown system error N" and
     * never frees it (a leak), and it also misreports UVHTTP codes as unknown
     * libuv system errors. uvhttp_error_string returns a static string
     * literal, with no allocation. */
    const char* error_desc =
        error_code ? uvhttp_error_string(error_code) : user_msg;

    if (uvhttp_sanitize_error_message(error_desc, safe_buffer,
                                      sizeof(safe_buffer)) == 0) {
        UVHTTP_LOG_ERROR("[%s] %s\n", context ? context : "unknown",
                         safe_buffer);
    } else {
        UVHTTP_LOG_ERROR("[%s] Error occurred (code: %d)\n",
                         context ? context : "unknown", error_code);
    }

    (void)context;
}

uvhttp_error_t uvhttp_sanitize_error_message(const char* message,
                                             char* safe_buffer,
                                             size_t buffer_size) {
    if (!message || !safe_buffer || buffer_size == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // Check if contains sensitive information
    if (contains_sensitive_info(message)) {
        snprintf(safe_buffer, buffer_size, "Sensitive information hidden");
        return UVHTTP_OK;
    }

    // Copy message, but limit length
    size_t msg_len = strlen(message);

    // Handle small buffer (buffer_size < 4)
    if (buffer_size < 4) {
        uvhttp_safe_strncpy(safe_buffer, message, buffer_size);
    } else if (msg_len >= buffer_size) {
        // Copy buffer_size - 4 characters, then add "..."
        size_t copy_len = buffer_size - 4;
        for (size_t i = 0; i < copy_len; i++) {
            safe_buffer[i] = message[i];
        }
        safe_buffer[copy_len] = '.';
        safe_buffer[copy_len + 1] = '.';
        safe_buffer[copy_len + 2] = '.';
        safe_buffer[buffer_size - 1] = '\0';
    } else {
        uvhttp_safe_strncpy(safe_buffer, message, buffer_size);
    }

    return UVHTTP_OK;
}
