/*
 * Shared test-teardown helper for libuv loops.
 *
 * uv_loop_close() returns UV_EBUSY while any request is still active, e.g. a
 * sendfile work item queued in libuv's threadpool. Freeing the loop at that
 * point races the worker thread, which still locks loop->wq_mutex to post its
 * completion (observed under TSAN in test_static_range: heap-use-after-free
 * in uv_mutex_lock). Drain until libuv reports the loop empty.
 */
#ifndef UVHTTP_TEST_LOOP_DRAIN_H
#define UVHTTP_TEST_LOOP_DRAIN_H

#include <unistd.h>
#include <uv.h>

/* Returns uv_loop_close()'s final result: 0 when the loop is closed and safe
 * to free, UV_EBUSY when pending work never completed (caller must not free
 * the loop in that case). */
inline int uvhttp_test_drain_and_close(uv_loop_t* loop) {
    int rc = uv_loop_close(loop);
    for (int i = 0; i < 1000 && rc == UV_EBUSY; ++i) {
        /* NOWAIT never blocks on idle handles; the 1 ms pause gives a worker
         * thread time to post its completion (bounded at ~1 s total). */
        uv_run(loop, UV_RUN_NOWAIT);
        usleep(1000);
        rc = uv_loop_close(loop);
    }
    return rc;
}

#endif /* UVHTTP_TEST_LOOP_DRAIN_H */
