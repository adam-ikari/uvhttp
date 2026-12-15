/*
 * uvhttp_server_free lifetime guarantee.
 *
 * Closing handles is asynchronous, and connection close callbacks dereference
 * conn->server. The server must therefore outlive every callback that may
 * still fire after uvhttp_server_free returns: its memory is released by the
 * last reference, not by the function itself.
 *
 * The observable contract asserted here: after free + draining the loop,
 * uv_loop_close succeeds (no EBUSY handle left) and no memory is leaked
 * (checked by ASan/LSan runs of this same test).
 */

#include <gtest/gtest.h>

#include "uvhttp_allocator.h"
#include "uvhttp_connection.h"
#include "uvhttp_error.h"
#include "uvhttp_server.h"

#include <string.h>
#include <uv.h>

namespace {

/* Runs the loop until nothing is active or pending, bounded for safety. */
void Drain(uv_loop_t* loop) {
    for (int i = 0; i < 10000; ++i) {
        if (uv_run(loop, UV_RUN_NOWAIT) == 0) {
            break;
        }
    }
}

}  // namespace

TEST(ServerFreeLifetimeTest, FreeWithDirectConnectionPendingIsSafe) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);
    uvhttp_server_t* server = nullptr;
    ASSERT_EQ(uvhttp_server_new(loop, &server), UVHTTP_OK);

    uvhttp_connection_t* conn = nullptr;
    ASSERT_EQ(uvhttp_connection_new(server, &conn), UVHTTP_OK);
    /* Start closing the connection, then free the server before the close
     * callbacks have run: the classic ordering that used to leave callbacks
     * pointing at freed server memory. */
    uvhttp_connection_free(conn);
    ASSERT_EQ(uvhttp_server_free(server), UVHTTP_OK);

    Drain(loop);
    /* EBUSY here means a handle still references the loop; a crash or an
     * ASan report means the server was freed too early. */
    ASSERT_EQ(uv_loop_close(loop), 0);
    uvhttp_free(loop);
}

TEST(ServerFreeLifetimeTest, FreeListeningServerWithoutStopIsSafe) {
    uv_loop_t* loop = uv_loop_new();
    ASSERT_NE(loop, nullptr);
    uvhttp_server_t* server = nullptr;
    ASSERT_EQ(uvhttp_server_new(loop, &server), UVHTTP_OK);
    ASSERT_EQ(uvhttp_server_listen(server, "127.0.0.1", 0), UVHTTP_OK);

    ASSERT_EQ(uvhttp_server_free(server), UVHTTP_OK);

    Drain(loop);
    ASSERT_EQ(uv_loop_close(loop), 0);
    uvhttp_free(loop);
}
