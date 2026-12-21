/*
 * Custom-allocator interface (UVHTTP_ALLOCATOR_TYPE=2).
 *
 * Verifies that every uvhttp_alloc/free/realloc/calloc call from embedder code
 * routes to the four uvhttp_custom_* functions the application implements.
 * This is the contract a user relies on when plugging in a memory pool.
 *
 * Scope note: this binary's library sources are compiled with the tree's
 * allocator type, so this test covers the embedder side (the inline wrappers,
 * which are per-translation-unit). A full TYPE=2 library build is a CI
 * configuration, not a unit test.
 */

#include <cstddef>
#include <cstdlib>

/* Force the custom branch for this translation unit only. The tree may be
 * built with another allocator type; the wrappers are inline and per-TU, so
 * this cannot affect the linked library. */
#undef UVHTTP_ALLOCATOR_TYPE
#define UVHTTP_ALLOCATOR_TYPE 2

namespace {
struct Counters {
    int alloc = 0;
    int free_calls = 0;
    int realloc_calls = 0;
    int calloc_calls = 0;
    int live = 0;
};
Counters g_counters;

/* Fault injection: -1 means unlimited, 0 fails the next allocation, n > 0
 * allows n more allocations before failing. Once the budget is exhausted every
 * allocation fails until it is reset, so an error path cannot accidentally
 * recover halfway. */
int g_alloc_budget = -1;

bool alloc_should_fail() {
    if (g_alloc_budget < 0) {
        return false;
    }
    if (g_alloc_budget == 0) {
        return true;
    }
    g_alloc_budget--;
    return false;
}
}  // namespace

extern "C" {
void* uvhttp_custom_alloc(size_t size) {
    if (alloc_should_fail()) {
        return nullptr;
    }
    g_counters.alloc++;
    g_counters.live++;
    return std::malloc(size);
}

void uvhttp_custom_free(void* ptr) {
    g_counters.free_calls++;
    if (ptr) {
        g_counters.live--;
    }
    std::free(ptr);
}

void* uvhttp_custom_realloc(void* ptr, size_t size) {
    g_counters.realloc_calls++;
    return std::realloc(ptr, size);
}

void* uvhttp_custom_calloc(size_t nmemb, size_t size) {
    if (alloc_should_fail()) {
        return nullptr;
    }
    g_counters.calloc_calls++;
    g_counters.live++;
    return std::calloc(nmemb, size);
}
}

#include "uvhttp_allocator.h"
#include "uvhttp_context.h"

#include <gtest/gtest.h>

TEST(CustomAllocator, SelectsCustomBranch) {
    EXPECT_EQ(UVHTTP_ALLOCATOR_TYPE, 2);
    EXPECT_STREQ(uvhttp_allocator_name(), "custom");
}

TEST(CustomAllocator, RoutesAllFourFunctions) {
    const Counters before = g_counters;

    void* p = uvhttp_alloc(64);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(g_counters.alloc, before.alloc + 1);

    p = uvhttp_realloc(p, 128);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(g_counters.realloc_calls, before.realloc_calls + 1);

    uvhttp_free(p);
    EXPECT_EQ(g_counters.free_calls, before.free_calls + 1);

    void* c = uvhttp_calloc(4, 8);
    ASSERT_NE(c, nullptr);
    EXPECT_EQ(g_counters.calloc_calls, before.calloc_calls + 1);
    uvhttp_free(c);
    EXPECT_EQ(g_counters.free_calls, before.free_calls + 2);
}

TEST(CustomAllocator, FreeAcceptsNull) {
    const Counters before = g_counters;
    uvhttp_free(nullptr);
    EXPECT_EQ(g_counters.free_calls, before.free_calls + 1);
    /* free(NULL) must not disturb the live count. */
    EXPECT_EQ(g_counters.live, before.live);
}

TEST(CustomAllocator, LiveCountBalances) {
    int live_before = g_counters.live;
    void* a = uvhttp_alloc(16);
    void* b = uvhttp_calloc(2, 16);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(g_counters.live, live_before + 2);
    uvhttp_free(a);
    uvhttp_free(b);
    EXPECT_EQ(g_counters.live, live_before);
}

/* uvhttp_context_init calls three sub-initializers whose failures were
 * ignored: it returned UVHTTP_OK and set initialized=1 even when nothing
 * could be allocated. Only a full TYPE=2 library build routes the library's
 * own allocations through the budget above, so this case is compiled only
 * there (CMake passes UVHTTP_TREE_ALLOCATOR_TYPE). */
#if defined(UVHTTP_TREE_ALLOCATOR_TYPE) && UVHTTP_TREE_ALLOCATOR_TYPE == 2
TEST(CustomAllocator, ContextInitReportsSubInitFailure) {
    uv_loop_t loop;
    ASSERT_EQ(uv_loop_init(&loop), 0);

    uvhttp_context_t* ctx = nullptr;
    ASSERT_EQ(uvhttp_context_create(&loop, &ctx), UVHTTP_OK);
    ASSERT_NE(ctx, nullptr);

    g_alloc_budget = 0; /* fail the very next allocation */
    uvhttp_error_t err = uvhttp_context_init(ctx);
    g_alloc_budget = -1;

    EXPECT_NE(err, UVHTTP_OK) << "子初始化失败不能报告成功";
    EXPECT_EQ(ctx->initialized, 0) << "失败时不能置 initialized";
    EXPECT_EQ(ctx->tls_initialized, 0);
    EXPECT_EQ(ctx->ws_drbg_initialized, 0);
    EXPECT_EQ(ctx->current_config, nullptr);

    uvhttp_context_destroy(ctx);
    uv_loop_close(&loop);
}
#endif /* UVHTTP_TREE_ALLOCATOR_TYPE == 2 */
