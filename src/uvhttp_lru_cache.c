/* UVHTTP LRU cache module implementation - based on uthash, single-threaded
 * version */

#if UVHTTP_FEATURE_STATIC_FILES

#    include "uvhttp_lru_cache.h"

#    include "uvhttp_allocator.h"
#    include "uvhttp_constants.h"
#    include "uvhttp_error.h"
#    include "uvhttp_error_handler.h"
#    include "uvhttp_error_helpers.h"
#    include "uvhttp_features.h"
#    include "uvhttp_logging.h"
#    include "uvhttp_utils.h"

#    include <stdlib.h>
#    include <string.h>
#    include <time.h>

/* Include uthash header file */
#    include "uthash.h"

/**
 * Set cache entry metadata (MIME type and ETag)
 */
static void set_cache_entry_metadata(uvhttp_lru_cache_entry_t* entry,
                                     const char* mime_type, const char* etag) {
    if (mime_type) {
        uvhttp_safe_strncpy(entry->mime_type, mime_type,
                            sizeof(entry->mime_type));
    } else {
        uvhttp_safe_strncpy(entry->mime_type, "application/octet-stream",
                            sizeof(entry->mime_type));
    }

    if (etag) {
        uvhttp_safe_strncpy(entry->etag, etag, sizeof(entry->etag));
    } else {
        entry->etag[0] = '\0';
    }
}

/**
 * Create LRU cache manager
 */
uvhttp_error_t uvhttp_lru_cache_create(size_t max_memory_usage, int max_entries,
                                       int cache_ttl, uvhttp_lru_cache_t** cache) {
    UVHTTP_LOG_DEBUG(
        "Creating LRU cache: max_memory=%zu, max_entries=%d, ttl=%d",
        max_memory_usage, max_entries, cache_ttl);

    if (!cache) {
        UVHTTP_LOG_ERROR(
            "Failed to create LRU cache: invalid output parameter");
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    /* Failure must leave a defined value in the out parameter. */
    *cache = NULL;

    if (max_memory_usage == 0) {
        UVHTTP_LOG_ERROR(
            "Failed to create LRU cache: max_memory_usage cannot be zero");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (max_entries <= 0) {
        UVHTTP_LOG_ERROR(
            "Failed to create LRU cache: max_entries must be positive");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    uvhttp_lru_cache_t* cache_ptr = uvhttp_alloc(sizeof(uvhttp_lru_cache_t));
    if (!cache_ptr) {
        UVHTTP_LOG_ERROR("Failed to create LRU cache: memory allocation error");
        uvhttp_handle_memory_failure("cache_manager", NULL, NULL);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    memset(cache_ptr, 0, sizeof(uvhttp_lru_cache_t));
    cache_ptr->max_memory_usage = max_memory_usage;
    cache_ptr->max_entries = max_entries;
    cache_ptr->cache_ttl = cache_ttl;
    cache_ptr->max_file_size = 1024 * 1024 * 1024; /* Default: 1GB */
    cache_ptr->batch_eviction_size = 2; /* Default: evict 2 entries per batch */
    cache_ptr->eviction_callback = NULL;
    cache_ptr->eviction_callback_data = NULL;
    cache_ptr->enable_priority_eviction = 0; /* Disabled by default */
    cache_ptr->min_priority_threshold = 128; /* Default threshold */

    /* Single-threaded version: no need to initialize lock */

    UVHTTP_LOG_INFO("LRU cache created successfully");
    *cache = cache_ptr;
    return UVHTTP_OK;
}

/**
 * Free cache entry
 */
static void free_cache_entry(uvhttp_lru_cache_entry_t* entry) {
    if (!entry)
        return;

    if (entry->content) {
        uvhttp_free(entry->content);
    }
    uvhttp_free(entry);
}

/**
 * Free LRU cache manager
 */
void uvhttp_lru_cache_free(uvhttp_lru_cache_t* cache) {
    if (!cache)
        return;

    UVHTTP_LOG_DEBUG("Freeing LRU cache: current entries=%d, memory usage=%zu",
                     cache->entry_count, cache->total_memory_usage);

    uvhttp_lru_cache_clear(cache);

    /* Single-threaded version: no need to destroy lock */

    uvhttp_free(cache);
    UVHTTP_LOG_DEBUG("LRU cache freed");
}

/**
 * Find cache entry - single-threaded version
 */
uvhttp_lru_cache_entry_t* uvhttp_lru_cache_find(uvhttp_lru_cache_t* cache,
                                     const char* file_path) {
    if (!cache || !file_path) {
        UVHTTP_LOG_WARN(
            "Invalid cache lookup parameters: cache=%p, file_path=%p", cache,
            file_path);
        return NULL;
    }

    UVHTTP_LOG_DEBUG("Looking up cache entry: %s", file_path);

    uvhttp_lru_cache_entry_t* entry = NULL;

    /* single-thread version: no need to add locks */

    HASH_FIND_STR(cache->hash_table, file_path, entry);

    if (entry) {
        /* check if expired */
        if (uvhttp_lru_cache_is_expired(entry, cache->cache_ttl)) {
            UVHTTP_LOG_DEBUG("Cache entry expired: %s", file_path);
            /* remove expired entry */
            uvhttp_lru_cache_remove(cache, file_path);
            cache->miss_count++;
            return NULL;
        }

        /* update access time and move to LRU header */
        entry->access_time = time(NULL);
        uvhttp_lru_cache_move_to_head(cache, entry);
        cache->hit_count++;
        UVHTTP_LOG_DEBUG("Cache hit: %s (size: %zu)", file_path,
                         entry->content_length);
        return entry;
    }

    cache->miss_count++;
    UVHTTP_LOG_DEBUG("Cache miss: %s", file_path);
    return NULL;
}

/**
 * move entry to LRU list header
 */
void uvhttp_lru_cache_move_to_head(uvhttp_lru_cache_t* cache,
                                   uvhttp_lru_cache_entry_t* entry) {
    if (!cache || !entry)
        return;

    /* if already header, no need to move */
    if (entry == cache->lru_head)
        return;

    /* check if entry is in list (prevent wild pointer) */
    if (entry->lru_prev == NULL && cache->lru_head != NULL) {
        /* entry not in list, directly add to header */
        entry->lru_prev = NULL;
        entry->lru_next = cache->lru_head;

        if (cache->lru_head) {
            cache->lru_head->lru_prev = entry;
        }

        cache->lru_head = entry;

        /* if list is null, tail also points to entry */
        if (!cache->lru_tail) {
            cache->lru_tail = entry;
        }
        return;
    }

    /* remove from current position */
    if (entry->lru_prev) {
        entry->lru_prev->lru_next = entry->lru_next;
    } else {
        /* entry is header */
        cache->lru_head = entry->lru_next;
    }

    if (entry->lru_next) {
        entry->lru_next->lru_prev = entry->lru_prev;
    } else {
        /* entry is tail */
        cache->lru_tail = entry->lru_prev;
    }

    /* move to header */
    entry->lru_prev = NULL;
    entry->lru_next = cache->lru_head;

    if (cache->lru_head) {
        cache->lru_head->lru_prev = entry;
    }

    cache->lru_head = entry;

    /* if list is null, tail also points to entry */
    if (!cache->lru_tail) {
        cache->lru_tail = entry;
    }
}

/**
 * remove entry from LRU list tail
 */
uvhttp_lru_cache_entry_t* uvhttp_lru_cache_remove_tail(uvhttp_lru_cache_t* cache) {
    if (!cache || !cache->lru_tail)
        return NULL;

    uvhttp_lru_cache_entry_t* entry = cache->lru_tail;

    /* update tail pointer */
    cache->lru_tail = entry->lru_prev;

    if (cache->lru_tail) {
        cache->lru_tail->lru_next = NULL;
    } else {
        /* list is null, header also set to null */
        cache->lru_head = NULL;
    }

    /* cleanlistpointer */
    entry->lru_prev = NULL;
    entry->lru_next = NULL;

    return entry;
}

/**
 * remove entry with lowest priority
 * Skips entries with priority >= min_priority_threshold
 */
uvhttp_lru_cache_entry_t* uvhttp_lru_cache_remove_lowest_priority(uvhttp_lru_cache_t* cache) {
    if (!cache || !cache->lru_tail)
        return NULL;

    uvhttp_lru_cache_entry_t* entry = cache->lru_tail;

    /* Find the lowest priority entry that can be evicted */
    while (entry) {
        /* Skip entries protected by priority threshold */
        if (cache->enable_priority_eviction &&
            entry->priority >= cache->min_priority_threshold) {
            entry = entry->lru_prev;
            continue;
        }

        /* Found an entry that can be evicted */
        break;
    }

    if (!entry) {
        /* All entries are protected by priority threshold */
        UVHTTP_LOG_DEBUG(
            "Cannot evict: all entries have priority >= threshold");
        return NULL;
    }

    /* Remove entry from LRU list */
    if (entry->lru_prev) {
        entry->lru_prev->lru_next = entry->lru_next;
    } else {
        /* Removing head */
        cache->lru_head = entry->lru_next;
    }

    if (entry->lru_next) {
        entry->lru_next->lru_prev = entry->lru_prev;
    } else {
        /* Removing tail */
        cache->lru_tail = entry->lru_prev;
    }

    /* Clean list pointers */
    entry->lru_prev = NULL;
    entry->lru_next = NULL;

    UVHTTP_LOG_DEBUG("Removed lowest priority entry: %s (priority: %d)",
                     entry->file_path, entry->priority);

    return entry;
}

/**
 * check if cache entry has expired
 */
/* time Mock function for testing (weak symbol) */
__attribute__((weak)) time_t get_current_time() {
    return time(NULL);
}

int uvhttp_lru_cache_is_expired(uvhttp_lru_cache_entry_t* entry, int cache_ttl) {
    if (!entry)
        return 1; /* NULL entry considered expired */
    if (cache_ttl <= 0)
        return 0; /* TTL of 0 means never expires */

    /* use get_current_time() to support Mock time system (for testing) */
    time_t now = get_current_time();
    return (now - entry->cache_time) > cache_ttl;
}

/**
 * add or update cache entry - single-thread version
 */
uvhttp_error_t uvhttp_lru_cache_put(uvhttp_lru_cache_t* cache,
                                    const char* file_path, char* content,
                                    size_t content_length,
                                    const char* mime_type, time_t last_modified,
                                    const char* etag) {
    if (!cache || !file_path || !content) {
        UVHTTP_LOG_WARN(
            "Invalid cache add parameters: cache=%p, file_path=%p, content=%p",
            cache, file_path, content);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* check if file size exceeds limit */
    if (content_length > cache->max_file_size) {
        UVHTTP_LOG_WARN("File size exceeds limit: %s (size: %zu, limit: %zu)",
                        file_path, content_length, cache->max_file_size);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* calculate memory usage, check integer overflow */
    if (content_length > SIZE_MAX - sizeof(uvhttp_lru_cache_entry_t)) {
        UVHTTP_LOG_ERROR(
            "Content length too large: %zu (causes integer overflow)",
            content_length);
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    size_t memory_usage = sizeof(uvhttp_lru_cache_entry_t) + content_length;

    /* Eviction below targets 90% of the budget; an entry that cannot fit an
     * empty cache at that target would only clear the cache and still fail.
     * Reject it before evicting anything. */
    double budget_target = (double)cache->max_memory_usage * 0.9;
    if (cache->max_memory_usage > 0 && (double)memory_usage > budget_target) {
        UVHTTP_LOG_ERROR("Entry exceeds cache budget: %s (%zu > %zu)",
                         file_path, memory_usage, (size_t)budget_target);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    UVHTTP_LOG_DEBUG("Adding cache entry: %s (size: %zu, type: %s)", file_path,
                     content_length, mime_type ? mime_type : "unknown");

    /* single-thread version: no need to add locks */

    /* check if need to evict entries - batch eviction optimization */
    int eviction_count = 0;
    int batch_size = cache->batch_eviction_size;

    while (
        (cache->max_memory_usage > 0 &&
         cache->total_memory_usage + memory_usage >
             cache->max_memory_usage * 0.9) ||
        (cache->max_entries > 0 && cache->entry_count >= cache->max_entries)) {

        /* if cache is null but still need to evict, it means cannot satisfy
         * condition, return error */
        if (!cache->lru_tail) {
            UVHTTP_LOG_ERROR("Cannot evict more entries: cache is empty but "
                             "still needs space");
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }

        /* batch evict multiple entries to reduce loop count */
        int evicted_this_batch = 0;
        for (int i = 0;
             i < batch_size && ((cache->max_memory_usage > 0 &&
                                 cache->total_memory_usage + memory_usage >
                                     cache->max_memory_usage * 0.9) ||
                                (cache->max_entries > 0 &&
                                 cache->entry_count >= cache->max_entries));
             i++) {

            /* Evict entry based on policy */
            uvhttp_lru_cache_entry_t* evicted;
            if (cache->enable_priority_eviction) {
                evicted = uvhttp_lru_cache_remove_lowest_priority(cache);
            } else {
                evicted = uvhttp_lru_cache_remove_tail(cache);
            }

            if (!evicted)
                break;

            UVHTTP_LOG_DEBUG(
                "Evicting cache entry: %s (freeing memory: %zu, priority: %d)",
                evicted->file_path, evicted->memory_usage, evicted->priority);

            /* Call eviction callback if set */
            if (cache->eviction_callback) {
                cache->eviction_callback(evicted,
                                         cache->eviction_callback_data);
            }

            /* remove from hash table */
            HASH_DEL(cache->hash_table, evicted);

            /* updatestatistics */
            cache->total_memory_usage -= evicted->memory_usage;
            cache->entry_count--;
            cache->eviction_count++;
            eviction_count++;
            evicted_this_batch++;

            /* releasememory */
            free_cache_entry(evicted);
        }

        /* If a full batch could not evict anything (e.g. every remaining
         * entry is protected by the priority threshold), the condition can
         * never be satisfied - stop instead of looping forever. */
        if (evicted_this_batch == 0) {
            UVHTTP_LOG_ERROR(
                "Cannot evict cache entries to make room: all remaining "
                "entries are protected by the priority threshold");
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }

        /* if still not enough space after one batch eviction, continue to next
         * batch */
        if (eviction_count > 0 && eviction_count % batch_size == 0) {
            UVHTTP_LOG_DEBUG(
                "Batch eviction completed: %d entries evicted so far",
                eviction_count);
        }
    }

    if (eviction_count > 0) {
        UVHTTP_LOG_INFO("Evicted %d cache entries (batch size: %d) to make "
                        "room for new entry",
                        eviction_count, batch_size);
    }

    /* find if already exists */
    uvhttp_lru_cache_entry_t* entry = NULL;
    HASH_FIND_STR(cache->hash_table, file_path, entry);

    /* Allocate and copy the new content BEFORE touching the existing entry:
     * an allocation failure here leaves the cache completely unchanged (no
     * dangling content pointer, no lost accounting). */
    char* new_content = (char*)uvhttp_alloc(content_length + 1);
    if (!new_content) {
        UVHTTP_LOG_ERROR("Failed to allocate content buffer: size=%zu",
                         content_length);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    memcpy(new_content, content, content_length);
    new_content[content_length] = '\0';

    if (entry) {
        /* update existing entry */
        UVHTTP_LOG_DEBUG(
            "Updating existing cache entry: %s (old size: %zu, new size: %zu)",
            file_path, entry->content_length, content_length);
        uvhttp_free(entry->content);
        entry->content = new_content;

        /* update memory usage */
        cache->total_memory_usage -= entry->memory_usage;
    } else {
        /* create new entry */
        entry = uvhttp_alloc(sizeof(uvhttp_lru_cache_entry_t));
        if (!entry) {
            UVHTTP_LOG_ERROR(
                "Failed to create cache entry: memory allocation error");
            uvhttp_handle_memory_failure("cache_entry", NULL, NULL);
            uvhttp_free(new_content);
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }

        memset(entry, 0, sizeof(uvhttp_lru_cache_entry_t));

        /* Set default priority */
        entry->priority = 0; /* Default: lowest priority */

        /* verify file path length, prevent buffer overflow */
        if (strlen(file_path) >= sizeof(entry->file_path)) {
            UVHTTP_LOG_ERROR("File path too long: %s (max: %zu)", file_path,
                             sizeof(entry->file_path) - 1);
            uvhttp_free(new_content);
            uvhttp_free(entry);
            return UVHTTP_ERROR_INVALID_PARAM;
        }

        uvhttp_safe_strncpy(entry->file_path, file_path,
                            sizeof(entry->file_path));

        /* initialize LRU list pointer */
        entry->lru_prev = NULL;
        entry->lru_next = NULL;

        /* content is fully populated before the entry becomes visible in the
         * hash table, so an OOM can never leave a NULL-content entry behind */
        entry->content = new_content;

        /* add to hash table */
        HASH_ADD_STR(cache->hash_table, file_path, entry);
        cache->entry_count++;

        UVHTTP_LOG_DEBUG("Created new cache entry: %s", file_path);
    }

    /* set entry content */
    entry->content_length = content_length;
    entry->memory_usage = memory_usage;
    entry->last_modified = last_modified;
    entry->access_time = get_current_time();
    entry->cache_time = entry->access_time;
    entry->is_compressed = 0;

    /* Set entry metadata */
    set_cache_entry_metadata(entry, mime_type, etag);

    /* update memory usage */
    cache->total_memory_usage += memory_usage;

    /* move to LRU header */
    uvhttp_lru_cache_move_to_head(cache, entry);

    UVHTTP_LOG_DEBUG(
        "Cache entry added successfully: %s (total memory: %zu, entries: %d)",
        file_path, cache->total_memory_usage, cache->entry_count);

    return UVHTTP_OK;
}

/**
 * delete cache entry - single-thread version
 */
uvhttp_error_t uvhttp_lru_cache_remove(uvhttp_lru_cache_t* cache,
                                       const char* file_path) {
    if (!cache || !file_path) {
        UVHTTP_LOG_WARN(
            "Invalid cache remove parameters: cache=%p, file_path=%p", cache,
            file_path);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    UVHTTP_LOG_DEBUG("Removing cache entry: %s", file_path);

    /* single-thread version: no need to add locks */

    uvhttp_lru_cache_entry_t* entry = NULL;
    HASH_FIND_STR(cache->hash_table, file_path, entry);

    if (!entry) {
        UVHTTP_LOG_WARN("Attempting to remove non-existent cache entry: %s",
                        file_path);
        return UVHTTP_ERROR_NOT_FOUND;
    }

    /* remove from hash table */
    HASH_DEL(cache->hash_table, entry);

    /* remove from LRU list */
    if (entry->lru_prev) {
        entry->lru_prev->lru_next = entry->lru_next;
    } else {
        cache->lru_head = entry->lru_next;
    }

    if (entry->lru_next) {
        entry->lru_next->lru_prev = entry->lru_prev;
    } else {
        cache->lru_tail = entry->lru_prev;
    }

    /* updatestatistics */
    cache->total_memory_usage -= entry->memory_usage;
    cache->entry_count--;

    UVHTTP_LOG_DEBUG("Cache entry removed successfully: %s (freed memory: %zu)",
                     file_path, entry->memory_usage);

    /* releasememory */
    free_cache_entry(entry);

    return UVHTTP_OK;
}

/**
 * clear all cache - single-thread version
 */
void uvhttp_lru_cache_clear(uvhttp_lru_cache_t* cache) {
    if (!cache)
        return;

    UVHTTP_LOG_INFO(
        "Clearing all cache entries: current entries=%d, total memory=%zu",
        cache->entry_count, cache->total_memory_usage);

    /* single-thread version: no need to add locks */

    /* Only read by the UVHTTP_LOG_INFO below; when logging is compiled out
     * these become dead stores, which newer clang rejects under -Werror. */
    UVHTTP_UNUSED int cleared_count = 0;
    UVHTTP_UNUSED size_t freed_memory = 0;

    uvhttp_lru_cache_entry_t *entry, *tmp;
    HASH_ITER(hh, cache->hash_table, entry, tmp) {
        HASH_DEL(cache->hash_table, entry);
        freed_memory += entry->memory_usage;
        free_cache_entry(entry);
        cleared_count++;
    }

    cache->hash_table = NULL;
    cache->lru_head = NULL;
    cache->lru_tail = NULL;
    cache->total_memory_usage = 0;
    cache->entry_count = 0;

    UVHTTP_LOG_INFO("Cache cleared: removed %d entries, freed %zu bytes",
                    cleared_count, freed_memory);
}

/**
 * get cache statistics info - single-thread version
 */
void uvhttp_lru_cache_get_stats(uvhttp_lru_cache_t* cache,
                                size_t* total_memory_usage, int* entry_count,
                                int* hit_count, int* miss_count,
                                int* eviction_count) {
    if (!cache)
        return;

    /* single-thread version: no need to add locks */

    if (total_memory_usage)
        *total_memory_usage = cache->total_memory_usage;
    if (entry_count)
        *entry_count = cache->entry_count;
    if (hit_count)
        *hit_count = cache->hit_count;
    if (miss_count)
        *miss_count = cache->miss_count;
    if (eviction_count)
        *eviction_count = cache->eviction_count;
}

/**
 * reset statistics info - single-thread version
 */
void uvhttp_lru_cache_reset_stats(uvhttp_lru_cache_t* cache) {
    if (!cache)
        return;

    /* single-thread version: no need to add locks */

    cache->hit_count = 0;
    cache->miss_count = 0;
    cache->eviction_count = 0;
}

/**
 * set maximum file size for cache
 *
 * The write point is the ONLY guard for this field: uvhttp_lru_cache_create
 * takes no max_file_size argument (it hardcodes a 1GB default), and put()
 * applies it as a hard cutoff (content_length > max_file_size, see the
 * "check if file size exceeds limit" branch). A zero written here therefore
 * bricks the cache - every later put returns UVHTTP_ERROR_INVALID_PARAM with
 * only a WARN as explanation - so it is rejected like the two setters above
 * instead of being written silently.
 */
void uvhttp_lru_cache_set_max_file_size(uvhttp_lru_cache_t* cache,
                                        size_t max_file_size) {
    if (!cache)
        return;

    if (max_file_size == 0) {
        UVHTTP_LOG_WARN(
            "Ignoring max_file_size=0 (put() would reject every entry)");
        return;
    }

    cache->max_file_size = max_file_size;
}

/**
 * set maximum memory usage for cache
 */
/* Range is enforced at the write point, not only at create time.
 * uvhttp_lru_cache_create rejects max_memory_usage == 0 ("cannot be zero"),
 * and the eviction path reads the limit as "enabled only when > 0". A setter
 * that accepted 0 therefore silently disabled the memory ceiling on a live
 * cache — a value create refuses to build in the first place. */
void uvhttp_lru_cache_set_max_memory_usage(uvhttp_lru_cache_t* cache,
                                           size_t max_memory_usage) {
    if (!cache)
        return;

    if (max_memory_usage == 0) {
        UVHTTP_LOG_WARN(
            "Ignoring max_memory_usage=0 (create rejects it; 0 would disable "
            "the memory ceiling)");
        return;
    }

    cache->max_memory_usage = max_memory_usage;
}

/**
 * set maximum entries for cache
 */
/* Same rule as create: max_entries must be positive. The eviction path
 * treats "> 0" as "limit enabled", so accepting 0 here would turn a bounded
 * cache into an unbounded one behind the caller's back. */
void uvhttp_lru_cache_set_max_entries(uvhttp_lru_cache_t* cache, int max_entries) {
    if (!cache)
        return;

    if (max_entries <= 0) {
        UVHTTP_LOG_WARN(
            "Ignoring max_entries=%d (must be positive, same rule as create)",
            max_entries);
        return;
    }

    cache->max_entries = max_entries;
}

/**
 * set cache TTL
 */
void uvhttp_lru_cache_set_cache_ttl(uvhttp_lru_cache_t* cache, int cache_ttl) {
    if (!cache)
        return;

    if (cache_ttl < 0) {
        UVHTTP_LOG_WARN(
            "Ignoring cache_ttl=%d (must be >= 0; 0 means never expire)",
            cache_ttl);
        return;
    }

    cache->cache_ttl = cache_ttl;
}

/**
 * set batch eviction size
 */
void uvhttp_lru_cache_set_batch_eviction_size(uvhttp_lru_cache_t* cache,
                                              int batch_size) {
    if (!cache)
        return;

    if (batch_size < 1) {
        UVHTTP_LOG_WARN(
            "Invalid batch eviction size: %d (must be >= 1), using default 2",
            batch_size);
        batch_size = 2;
    }

    cache->batch_eviction_size = batch_size;
    UVHTTP_LOG_INFO("Cache batch eviction size set to: %d", batch_size);
}

/**
 * clean expired entries - single-thread version
 */
int uvhttp_lru_cache_cleanup_expired(uvhttp_lru_cache_t* cache) {
    if (!cache || cache->cache_ttl <= 0)
        return 0;

    UVHTTP_LOG_DEBUG(
        "Starting cleanup of expired cache entries (TTL: %d seconds)",
        cache->cache_ttl);

    /* single-thread version: no need to add locks */

    int cleaned_count = 0;
    /* cleaned_count is returned below, so it is genuinely used; only the
     * memory total is log-only. */
    UVHTTP_UNUSED size_t freed_memory = 0;
    time_t now = get_current_time();

    uvhttp_lru_cache_entry_t* entry = cache->lru_tail;
    while (entry) {
        uvhttp_lru_cache_entry_t* next = entry->lru_prev;

        if ((now - entry->cache_time) > cache->cache_ttl) {
            UVHTTP_LOG_DEBUG(
                "Cleaning up expired entry: %s (expired %ld seconds ago)",
                entry->file_path, now - entry->cache_time);

            /* remove from hash table */
            HASH_DEL(cache->hash_table, entry);

            /* remove from LRU list */
            if (entry->lru_prev) {
                entry->lru_prev->lru_next = entry->lru_next;
            } else {
                cache->lru_tail = entry->lru_next;
            }

            if (entry->lru_next) {
                entry->lru_next->lru_prev = entry->lru_prev;
            } else {
                cache->lru_head = entry->lru_prev;
            }

            /* updatestatistics */
            cache->total_memory_usage -= entry->memory_usage;
            cache->entry_count--;
            cleaned_count++;
            freed_memory += entry->memory_usage;

            /* releasememory */
            free_cache_entry(entry);
        }

        entry = next;
    }

    if (cleaned_count > 0) {
        UVHTTP_LOG_INFO("Expired cache cleanup completed: removed %d entries, "
                        "freed %zu bytes",
                        cleaned_count, freed_memory);
    } else {
        UVHTTP_LOG_DEBUG("No expired cache entries found");
    }

    return cleaned_count;
}

/**
 * calculate cache hit rate - single-thread version
 */
double uvhttp_lru_cache_get_hit_rate(uvhttp_lru_cache_t* cache) {
    if (!cache || (cache->hit_count + cache->miss_count) == 0) {
        UVHTTP_LOG_DEBUG("Cache hit rate calculation: no statistics available");
        return 0.0;
    }

    /* single-thread version: no need to add locks */

    double hit_rate =
        (double)cache->hit_count / (cache->hit_count + cache->miss_count);

    UVHTTP_LOG_DEBUG("Cache hit rate: %.2f%% (hits: %d, misses: %d)",
                     hit_rate * 100, cache->hit_count, cache->miss_count);

    return hit_rate;
}

/**
 * set eviction callback
 */
void uvhttp_lru_cache_set_eviction_callback(
    uvhttp_lru_cache_t* cache,
    void (*callback)(uvhttp_lru_cache_entry_t* entry, void* user_data), void* user_data) {
    if (!cache) {
        UVHTTP_LOG_ERROR("Failed to set eviction callback: cache is NULL");
        return;
    }

    cache->eviction_callback = callback;
    cache->eviction_callback_data = user_data;

    UVHTTP_LOG_DEBUG("Eviction callback set");
}

/**
 * enable priority-based eviction
 */
void uvhttp_lru_cache_enable_priority_eviction(uvhttp_lru_cache_t* cache,
                                               int enable) {
    if (!cache) {
        UVHTTP_LOG_ERROR("Failed to enable priority eviction: cache is NULL");
        return;
    }

    cache->enable_priority_eviction = enable ? 1 : 0;

    UVHTTP_LOG_INFO("Priority-based eviction %s",
                    enable ? "enabled" : "disabled");
}

/**
 * set minimum priority threshold
 */
void uvhttp_lru_cache_set_min_priority_threshold(uvhttp_lru_cache_t* cache,
                                                 int threshold) {
    if (!cache) {
        UVHTTP_LOG_ERROR("Failed to set priority threshold: cache is NULL");
        return;
    }

    if (threshold < 0 || threshold > 255) {
        UVHTTP_LOG_ERROR("Invalid priority threshold: %d (must be 0-255)",
                         threshold);
        return;
    }

    cache->min_priority_threshold = threshold;

    UVHTTP_LOG_DEBUG("Priority threshold set to: %d", threshold);
}

/**
 * set entry priority
 */
uvhttp_error_t uvhttp_lru_cache_set_entry_priority(uvhttp_lru_cache_t* cache,
                                                   const char* file_path,
                                                   int priority) {
    if (!cache || !file_path) {
        UVHTTP_LOG_ERROR("Failed to set entry priority: invalid parameters");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (priority < 0 || priority > 255) {
        UVHTTP_LOG_ERROR("Invalid priority: %d (must be 0-255)", priority);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    uvhttp_lru_cache_entry_t* entry = uvhttp_lru_cache_find(cache, file_path);
    if (!entry) {
        UVHTTP_LOG_DEBUG("Entry not found for priority update: %s", file_path);
        return UVHTTP_ERROR_NOT_FOUND;
    }

    entry->priority = priority;

    /* Move to head to reflect priority change */
    uvhttp_lru_cache_move_to_head(cache, entry);

    UVHTTP_LOG_DEBUG("Entry priority updated: %s (%d)", file_path, priority);

    return UVHTTP_OK;
}

/**
 * get entry priority
 */
int uvhttp_lru_cache_get_entry_priority(uvhttp_lru_cache_t* cache,
                                        const char* file_path) {
    if (!cache || !file_path) {
        UVHTTP_LOG_ERROR("Failed to get entry priority: invalid parameters");
        return -1;
    }

    uvhttp_lru_cache_entry_t* entry = uvhttp_lru_cache_find(cache, file_path);
    if (!entry) {
        return -1;
    }

    return entry->priority;
}

/**
 * prewarm cache
 */
uvhttp_error_t uvhttp_lru_cache_prewarm(uvhttp_lru_cache_t* cache,
                                        const char* file_path, char* content,
                                        size_t content_length,
                                        const char* mime_type,
                                        time_t last_modified, const char* etag,
                                        int priority) {
    if (!cache || !file_path || !content) {
        UVHTTP_LOG_ERROR("Failed to prewarm cache: invalid parameters");
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (priority < 0 || priority > 255) {
        UVHTTP_LOG_ERROR("Invalid priority: %d (must be 0-255)", priority);
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Check if entry already exists */
    uvhttp_lru_cache_entry_t* existing = uvhttp_lru_cache_find(cache, file_path);
    if (existing) {
        /* Update existing entry with new priority */
        existing->priority = priority;
        uvhttp_lru_cache_move_to_head(cache, existing);
        UVHTTP_LOG_DEBUG("Prewarmed existing entry: %s (priority: %d)",
                         file_path, priority);
        return UVHTTP_OK;
    }

    /* Add new entry */
    uvhttp_error_t result =
        uvhttp_lru_cache_put(cache, file_path, content, content_length,
                             mime_type, last_modified, etag);
    if (result != UVHTTP_OK) {
        UVHTTP_LOG_ERROR("Failed to prewarm cache entry: %s", file_path);
        return result;
    }

    /* Set priority for new entry */
    uvhttp_lru_cache_set_entry_priority(cache, file_path, priority);

    UVHTTP_LOG_INFO("Prewarmed cache entry: %s (size: %zu, priority: %d)",
                    file_path, content_length, priority);

    return UVHTTP_OK;
}

/**
 * get cache configuration
 */
void uvhttp_lru_cache_get_config(uvhttp_lru_cache_t* cache,
                                 size_t* max_memory_usage, int* max_entries,
                                 int* cache_ttl, int* batch_eviction_size,
                                 int* enable_priority_eviction,
                                 int* min_priority_threshold) {
    if (!cache) {
        UVHTTP_LOG_ERROR("Failed to get cache config: cache is NULL");
        return;
    }

    if (max_memory_usage) {
        *max_memory_usage = cache->max_memory_usage;
    }
    if (max_entries) {
        *max_entries = cache->max_entries;
    }
    if (cache_ttl) {
        *cache_ttl = cache->cache_ttl;
    }
    if (batch_eviction_size) {
        *batch_eviction_size = cache->batch_eviction_size;
    }
    if (enable_priority_eviction) {
        *enable_priority_eviction = cache->enable_priority_eviction;
    }
    if (min_priority_threshold) {
        *min_priority_threshold = cache->min_priority_threshold;
    }
}

/**
 * force eviction
 */
int uvhttp_lru_cache_force_eviction(uvhttp_lru_cache_t* cache, int count) {
    if (!cache) {
        UVHTTP_LOG_ERROR("Failed to force eviction: cache is NULL");
        return 0;
    }

    if (count <= 0) {
        UVHTTP_LOG_ERROR("Invalid eviction count: %d", count);
        return 0;
    }

    int evicted = 0;
    for (int i = 0; i < count; i++) {
        uvhttp_lru_cache_entry_t* entry = uvhttp_lru_cache_remove_tail(cache);
        if (!entry) {
            UVHTTP_LOG_DEBUG("No more entries to evict");
            break;
        }

        /* Call eviction callback if set */
        if (cache->eviction_callback) {
            cache->eviction_callback(entry, cache->eviction_callback_data);
        }

        HASH_DEL(cache->hash_table, entry);
        cache->total_memory_usage -= entry->memory_usage;
        cache->entry_count--;
        cache->eviction_count++;

        free_cache_entry(entry);
        evicted++;
    }

    if (evicted > 0) {
        UVHTTP_LOG_INFO("Forced eviction completed: %d entries evicted",
                        evicted);
    }

    return evicted;
}

#endif /* UVHTTP_FEATURE_STATIC_FILES */
