/*
 * UVHTTP connection close path tests
 *
 * Why a dedicated test: three branches of uvhttp_connection_close
 * (src/uvhttp_connection.c:940) were never executed by the existing tests:
 *
 *   1. **Idempotent re-entry guard** (:947-949) - when state==CLOSING and
 *      close_pending>0, return immediately. The code comment explicitly
 *        "A second close previously reset close_pending to 0 here, discarding
 *         the in-flight count so on_handle_close would underflow past 0 and
 *         never free the connection (leak)."
 *      existing tests either close only once or (e.g.
 *      test_connection_timeout_callback.cpp:107) deliberately drop ownership
 *      after the callback already closed the connection, to avoid a second
 *      close - which happens to bypass this guard.
 *
 *   2. **The else branch of each of the three handles** (`else if
 * (uv_is_closing(...))` at :965/971/980 -> already_closing++) - in the
 * existing close tests all three handles were not mid-close, so the
 * positive if(!uv_is_closing) branch always ran.
 *
 *   3. **Synchronous free fallback** (:993) - when close_pending==0 and
 *      already_closing==0, call free_resources directly (the case where all
 *      handles are already mid-close).
 *
 * on_handle_close (:924) does `conn->close_pending--`, so the correctness
 * of 1 and 2 directly decides whether connections leak or underflow -
 * lcov showed all 8 functions in this file at zero coverage.
 */

#include <gtest/gtest.h>

extern "C" {
#include "uvhttp_connection.h"
#include "uvhttp_server.h"
}

#include <string.h>
#include <uv.h>

class ConnectionClose : public ::testing::Test {
   protected:
    uv_loop_t loop_{};
    uvhttp_server_t* server_ = nullptr;
    uvhttp_connection_t* conn_ = nullptr;

    void SetUp() override {
        ASSERT_EQ(uv_loop_init(&loop_), 0);
        ASSERT_EQ(uvhttp_server_new(&loop_, &server_), UVHTTP_OK);
        ASSERT_NE(server_, nullptr);
        ASSERT_EQ(uvhttp_connection_new(server_, &conn_), UVHTTP_OK);
        ASSERT_NE(conn_, nullptr);
    }

    /* Drain so the close callbacks land. conn_ is freed afterwards; the test must not touch it again. */
    void Drain() {
        uv_run(&loop_, UV_RUN_DEFAULT);
        conn_ = nullptr;
    }

    void TearDown() override {
        if (conn_) {
            /* A connection that was not closed: close it, then drain */
            uvhttp_connection_close(conn_);
            uv_run(&loop_, UV_RUN_DEFAULT);
            conn_ = nullptr;
        }
        if (server_) {
            uvhttp_server_free(server_);
            server_ = nullptr;
        }
        uv_run(&loop_, UV_RUN_DEFAULT);
        uv_loop_close(&loop_);
    }
};

/* ========== Branch 1: idempotent re-entry guard ========== */

/* Close again while a close is in progress: it must return immediately and
 * must not reset close_pending. If the guard fails, close_pending is reset
 * to 0 and the three handles are closed again; the three on_handle_close
 * callbacks then each decrement, underflowing to a negative value - the
 * connection is never freed (leak). */
TEST_F(ConnectionClose, SecondCloseWhileInProgressDoesNotResetPending) {
    uvhttp_connection_close(conn_);
    ASSERT_EQ(conn_->state, UVHTTP_CONN_STATE_CLOSING);
    const int pending_after_first = conn_->close_pending;
    ASSERT_GT(pending_after_first, 0) << "the first close should register the pending handle count";

    /* Second close: should be stopped by the idempotent guard */
    uvhttp_connection_close(conn_);

    EXPECT_EQ(conn_->close_pending, pending_after_first)
        << "re-entrant close must not reset close_pending (resetting makes the -- "
           "in on_handle_close underflow and the connection is never freed - the very leak this guard fixed)";

    Drain();
}

/* Repeated closes must likewise leave the counter alone */
TEST_F(ConnectionClose, RepeatedCloseDoesNotChangePending) {
    uvhttp_connection_close(conn_);
    const int pending_after_first = conn_->close_pending;
    ASSERT_GT(pending_after_first, 0);

    for (int i = 0; i < 5; i++) {
        uvhttp_connection_close(conn_);
        EXPECT_EQ(conn_->close_pending, pending_after_first)
            << "re-entrant close #" << (i + 1) << " disturbed close_pending";
    }

    Drain();
}

/* ========== Branch 2: handle already mid-close (already_closing) ========== */

/* Put timeout_timer into mid-close first, then call close: that handle goes
 * through already_closing++ and is not counted in close_pending, while the
 * other two handles are counted normally. */
TEST_F(ConnectionClose, AlreadyClosingHandleIsCountedSeparately) {
    ASSERT_FALSE(uv_is_closing((uv_handle_t*)&conn_->timeout_timer));
    /* This manual close is outside the library's accounting: its completion
     * must decrement close_pending, otherwise the connection is freed by the
     * other handles' callbacks while this one is still in libuv's closing
     * queue - an allocator-dependent use-after-free (mimalloc crashes,
     * glibc's tcache happens to keep the queue links intact). */
    uv_close((uv_handle_t*)&conn_->timeout_timer, [](uv_handle_t* h) {
        ((uvhttp_connection_t*)h->data)->close_pending--;
    });

    ASSERT_TRUE(uv_is_closing((uv_handle_t*)&conn_->timeout_timer))
        << "precondition: timeout_timer should be mid-close";

    uvhttp_connection_close(conn_);

    /* idle + tcp are counted in close_pending (the timer is not) */
    EXPECT_EQ(conn_->close_pending, 2)
        << "a timer already mid-close must not be counted in close_pending";

    /* Now account for the manual close so the drain can complete safely. */
    conn_->close_pending++;
    Drain();
}

/* Note: the trailing synchronous free fallback (src/uvhttp_connection.c:993
 * `if (close_pending == 0 && already_closing == 0) free_resources()`）
 * is unreachable under real libuv - as soon as any handle is mid-close,
 * already_closing is non-zero; and when no handle is mid-close,
 * uvhttp_connection_close necessarily calls uv_close on three of them and
 * raises close_pending to 3. The two conditions cannot hold at once.
 *
 * An early version tried to construct that state by manually uv_close-ing
 * all three handles, but then already_closing==3 rather than 0, so the
 * branch did not run; the manual closes also passed a nullptr callback, so
 * on_handle_close never fired and the connection had no release path -
 * ASan reported a 175 KB leak. The case was therefore removed: it tests a
 * defensive branch that is unreachable in a real run. */

/* ========== Branch 3: pre-close checks ========== */

TEST_F(ConnectionClose, NullConnectionIsSafeNoOp) {
    /* close returns void and returns on a null check in its first line -
     * passing NULL must not crash and must not affect the server's
     * connection counter. Compare counts to make a real assertion
     * (SUCCEED() is not an assertion). */
    const size_t before = server_->active_connections;
    uvhttp_connection_close(nullptr);
    EXPECT_EQ(server_->active_connections, before)
        << "close(NULL) must not touch the server counter";
    EXPECT_EQ(server_->active_connections, 0u)
        << "this fixture accepted no connections, so the counter should still be 0";
}

/* A connection never closed: close_pending should register all three handles */
TEST_F(ConnectionClose, FirstCloseRegistersAllThreeHandles) {
    ASSERT_EQ(conn_->close_pending, 0);
    uvhttp_connection_close(conn_);
    EXPECT_EQ(conn_->close_pending, 3)
        << "idle/timer/tcp should all be counted as pending";
    EXPECT_EQ(conn_->state, UVHTTP_CONN_STATE_CLOSING);
    Drain();
}