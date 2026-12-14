/*
 * Weak defaults for the custom-allocator hooks (UVHTTP_ALLOCATOR_TYPE=2).
 *
 * The interface in uvhttp_allocator.h lets an embedder implement its own
 * memory pool or allocator. These weak definitions keep the whole tree
 * buildable and testable in that mode: an embedder (or a test) that defines
 * the four functions strongly overrides them at link time.
 */

#include "uvhttp_allocator.h"

#include <stdlib.h>

#if UVHTTP_ALLOCATOR_TYPE == 2

#    if defined(__GNUC__) || defined(__clang__)
#        define UVHTTP_WEAK __attribute__((weak))
#    else
#        define UVHTTP_WEAK
#    endif

UVHTTP_WEAK void* uvhttp_custom_alloc(size_t size) {
    return malloc(size);
}

UVHTTP_WEAK void uvhttp_custom_free(void* ptr) {
    free(ptr);
}

UVHTTP_WEAK void* uvhttp_custom_realloc(void* ptr, size_t size) {
    return realloc(ptr, size);
}

UVHTTP_WEAK void* uvhttp_custom_calloc(size_t nmemb, size_t size) {
    return calloc(nmemb, size);
}

#endif /* UVHTTP_ALLOCATOR_TYPE == 2 */
