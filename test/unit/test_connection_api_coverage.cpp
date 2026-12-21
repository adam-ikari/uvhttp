/* uvhttp_connection.c API coverage tests - exercise every public API function */

#include <gtest/gtest.h>
#include "uvhttp_connection.h"
#include "uvhttp_server.h"
#include "uvhttp_context.h"
#include "uvhttp_error.h"
#include "uvhttp_allocator.h"
#include <string.h>

/* Helper: create a server and loop */
static void create_server_and_loop(uv_loop_t** loop, uvhttp_server_t** server) {
    *loop = uv_loop_new();
    ASSERT_NE(*loop, nullptr);
    
    uvhttp_error_t result = uvhttp_server_new(*loop, server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(*server, nullptr);
}

/* Helper: destroy the server and loop */
static void destroy_server_and_loop(uvhttp_server_t* server, uv_loop_t* loop) {
    uvhttp_server_free(server);
    uv_loop_close(loop);
    uvhttp_free(loop);
}

/* Helper: run the event loop and close */
static void run_and_close(uvhttp_server_t* server, uvhttp_connection_t* conn, uv_loop_t* loop) {
    if (conn) {
        uvhttp_connection_close(conn);
        // Freed automatically by the on_handle_close callback
    }
    uvhttp_server_free(server);
    for (int i = 0; i < 20; i++) {
        uv_run(loop, UV_RUN_ONCE);
    }
    uv_loop_close(loop);
    uvhttp_free(loop);
}

/* ========== Test uvhttp_connection_new ========== */

TEST(UvhttpConnectionApiTest, ConnectionNewNullServer) {
    uvhttp_connection_t* conn = nullptr;
    uvhttp_error_t result = uvhttp_connection_new(nullptr, &conn);
    EXPECT_NE(result, UVHTTP_OK);
    EXPECT_EQ(conn, nullptr);
}

TEST(UvhttpConnectionApiTest, ConnectionNewNullConn) {
    uv_loop_t* loop = nullptr;
    uvhttp_server_t* server = nullptr;
    create_server_and_loop(&loop, &server);
    
    uvhttp_error_t result = uvhttp_connection_new(server, nullptr);
    EXPECT_NE(result, UVHTTP_OK);
    
    destroy_server_and_loop(server, loop);
}

TEST(UvhttpConnectionApiTest, ConnectionNewValid) {
    uv_loop_t* loop = nullptr;
    uvhttp_server_t* server = nullptr;
    create_server_and_loop(&loop, &server);
    
    uvhttp_connection_t* conn = nullptr;
    uvhttp_error_t result = uvhttp_connection_new(server, &conn);
    EXPECT_EQ(result, UVHTTP_OK);
    EXPECT_NE(conn, nullptr);
    EXPECT_EQ(conn->server, server);
    
    uvhttp_connection_free(conn);
    destroy_server_and_loop(server, loop);
}

/* ========== Test uvhttp_connection_free ========== */

TEST(UvhttpConnectionApiTest, ConnectionFreeNull) {
    /* Must not crash */
    uvhttp_connection_free(nullptr);
}

TEST(UvhttpConnectionApiTest, ConnectionFreeValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

/* ========== Test uvhttp_connection_start ========== */

TEST(UvhttpConnectionApiTest, ConnectionStartNull) {
    uvhttp_error_t result = uvhttp_connection_start(nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpConnectionApiTest, ConnectionStartValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    /* Note: uvhttp_connection_start needs a valid libuv handle */
    /* Without a real network connection this test may fail */
    result = uvhttp_connection_start(conn);
    /* The result depends on internal state */
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

/* ========== Test uvhttp_connection_close ========== */

TEST(UvhttpConnectionApiTest, ConnectionCloseNull) {
    /* Must not crash */
    uvhttp_connection_close(nullptr);
}

TEST(UvhttpConnectionApiTest, ConnectionCloseValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    uvhttp_connection_close(conn);
    /* Run the event loop until all handles finish closing */
    for (int i = 0; i < 20; i++) {
        uv_run(server->loop, UV_RUN_ONCE);
    }
    /* Do not call uvhttp_connection_free manually; on_handle_close frees it */
    uvhttp_server_free(server);
}

/* ========== Test uvhttp_connection_restart_read ========== */

TEST(UvhttpConnectionApiTest, RestartReadNull) {
    uvhttp_error_t result = uvhttp_connection_restart_read(nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpConnectionApiTest, RestartReadValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    /* Note: uvhttp_connection_restart_read needs a valid libuv handle */
    /* Without a real network connection this test may fail */
    result = uvhttp_connection_restart_read(conn);
    /* The result depends on internal state */
    
    // Freed automatically by the on_handle_close callback
    uvhttp_server_free(server);
}

/* ========== Test uvhttp_connection_schedule_restart_read ========== */

TEST(UvhttpConnectionApiTest, ScheduleRestartReadNull) {
    uvhttp_error_t result = uvhttp_connection_schedule_restart_read(nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpConnectionApiTest, ScheduleRestartReadValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    result = uvhttp_connection_schedule_restart_read(conn);
    /* The result depends on internal state */

    /* Tear down via the library's close path so on_handle_close fires and
     * frees the connection. Manual uv_close with NULL callbacks previously
     * bypassed on_handle_close and leaked the connection. */
    uvhttp_connection_close(conn);

    /* Run the event loop until the close completes. on_handle_close frees conn during the run. */
    for (int i = 0; i < 20; i++) {
        uv_run(server->loop, UV_RUN_ONCE);
    }

    uvhttp_server_free(server);
}

/* ========== Test uvhttp_connection_start_tls_handshake ========== */
/* Note: this function is not implemented in uvhttp_connection.c; test skipped */

/* ========== Test uvhttp_connection_tls_read ========== */
/* Note: this function is not implemented in uvhttp_connection.c; test skipped */

/* ========== Test uvhttp_connection_tls_write ========== */

TEST(UvhttpConnectionApiTest, TlsWriteNullConn) {
    uvhttp_error_t result = uvhttp_connection_tls_write(nullptr, "test", 4);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpConnectionApiTest, TlsWriteNullData) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    result = uvhttp_connection_tls_write(conn, nullptr, 0);
    EXPECT_NE(result, UVHTTP_OK);
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

TEST(UvhttpConnectionApiTest, TlsWriteValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    const char* data = "test data";
    result = uvhttp_connection_tls_write(conn, data, strlen(data));
    /* The result depends on internal state */
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

/* ========== Test uvhttp_connection_tls_handshake_func ========== */

TEST(UvhttpConnectionApiTest, TlsHandshakeFuncNull) {
    uvhttp_error_t result = uvhttp_connection_tls_handshake_func(nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpConnectionApiTest, TlsHandshakeFuncValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    /* Note: needs a valid TLS context */
    result = uvhttp_connection_tls_handshake_func(conn);
    /* The result depends on internal state */
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

/* ========== Test uvhttp_connection_tls_cleanup ========== */
/* Note: this function is not implemented in uvhttp_connection.c; test skipped */

/* ========== Test uvhttp_connection_set_state ========== */

TEST(UvhttpConnectionApiTest, SetStateNull) {
    /* Must not crash */
    uvhttp_connection_set_state(nullptr, UVHTTP_CONN_STATE_NEW);
}

TEST(UvhttpConnectionApiTest, SetStateValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_NEW);
    EXPECT_EQ(conn->state, UVHTTP_CONN_STATE_NEW);
    
    uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_HTTP_READING);
    EXPECT_EQ(conn->state, UVHTTP_CONN_STATE_HTTP_READING);
    
    uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_HTTP_WRITING);
    EXPECT_EQ(conn->state, UVHTTP_CONN_STATE_HTTP_WRITING);
    
    uvhttp_connection_set_state(conn, UVHTTP_CONN_STATE_CLOSING);
    EXPECT_EQ(conn->state, UVHTTP_CONN_STATE_CLOSING);
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

/* ========== Test uvhttp_connection_get_state_string ========== */

TEST(UvhttpConnectionApiTest, GetStateString) {
    EXPECT_STREQ(uvhttp_connection_get_state_string(UVHTTP_CONN_STATE_NEW),
                 "NEW");
    EXPECT_STREQ(
        uvhttp_connection_get_state_string(UVHTTP_CONN_STATE_TLS_HANDSHAKE),
        "TLS_HANDSHAKE");
    EXPECT_STREQ(
        uvhttp_connection_get_state_string(UVHTTP_CONN_STATE_HTTP_READING),
        "HTTP_READING");
    EXPECT_STREQ(
        uvhttp_connection_get_state_string(UVHTTP_CONN_STATE_HTTP_PROCESSING),
        "HTTP_PROCESSING");
    EXPECT_STREQ(
        uvhttp_connection_get_state_string(UVHTTP_CONN_STATE_HTTP_WRITING),
        "HTTP_WRITING");
    EXPECT_STREQ(
        uvhttp_connection_get_state_string(UVHTTP_CONN_STATE_PROTOCOL_UPGRADED),
        "PROTOCOL_UPGRADED");
    EXPECT_STREQ(uvhttp_connection_get_state_string(UVHTTP_CONN_STATE_CLOSING),
                 "CLOSING");
    EXPECT_STREQ(
        uvhttp_connection_get_state_string((uvhttp_connection_state_t)99),
        "UNKNOWN");
}

/* ========== Test uvhttp_connection_start_timeout ========== */

TEST(UvhttpConnectionApiTest, StartTimeoutNull) {
    uvhttp_error_t result = uvhttp_connection_start_timeout(nullptr);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpConnectionApiTest, StartTimeoutValid) {
    uv_loop_t* loop = nullptr;
    uvhttp_server_t* server = nullptr;
    create_server_and_loop(&loop, &server);
    
    uvhttp_connection_t* conn = nullptr;
    uvhttp_error_t result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    result = uvhttp_connection_start_timeout(conn);
    /* The result depends on internal state */
    
    /* Close the connection; on_handle_close frees it automatically */
    uvhttp_connection_close(conn);
    
    /* Run the event loop several times until every handle is closed and freed */
    for (int i = 0; i < 20; i++) {
        uv_run(loop, UV_RUN_ONCE);
    }
    
    /* Do not call uvhttp_connection_free manually; on_handle_close handles it */
    destroy_server_and_loop(server, loop);
}

/* ========== Test uvhttp_connection_start_timeout_custom ========== */

TEST(UvhttpConnectionApiTest, StartTimeoutCustomNull) {
    uvhttp_error_t result = uvhttp_connection_start_timeout_custom(nullptr, 30);
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpConnectionApiTest, StartTimeoutCustomMin) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    result = uvhttp_connection_start_timeout_custom(conn, 5);
    /* The result depends on internal state */
    
    uvhttp_connection_close(conn);
    uv_run(uv_default_loop(), UV_RUN_NOWAIT);
    // Freed automatically by the on_handle_close callback
    uvhttp_server_free(server);
}

TEST(UvhttpConnectionApiTest, StartTimeoutCustomMax) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    result = uvhttp_connection_start_timeout_custom(conn, 300);
    /* The result depends on internal state */
    
    uvhttp_connection_close(conn);
    uv_run(uv_default_loop(), UV_RUN_NOWAIT);
    // Freed automatically by the on_handle_close callback
    uvhttp_server_free(server);
}

TEST(UvhttpConnectionApiTest, StartTimeoutCustomTooSmall) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    result = uvhttp_connection_start_timeout_custom(conn, 1);
    EXPECT_NE(result, UVHTTP_OK);
    
    uvhttp_connection_close(conn);
    uv_run(uv_default_loop(), UV_RUN_NOWAIT);
    // Freed automatically by the on_handle_close callback
    uvhttp_server_free(server);
}

TEST(UvhttpConnectionApiTest, StartTimeoutCustomTooLarge) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    result = uvhttp_connection_start_timeout_custom(conn, 1000);
    EXPECT_NE(result, UVHTTP_OK);
    
    uvhttp_connection_close(conn);
    uv_run(uv_default_loop(), UV_RUN_NOWAIT);
    // Freed automatically by the on_handle_close callback
    uvhttp_server_free(server);
}

/* ========== Test WebSocket handshake functions ========== */

TEST(UvhttpConnectionApiTest, HandleWebsocketHandshakeNull) {
    uvhttp_error_t result = uvhttp_connection_handle_websocket_handshake(nullptr, "test-key");
    EXPECT_NE(result, UVHTTP_OK);
}

TEST(UvhttpConnectionApiTest, HandleWebsocketHandshakeNullKey) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    result = uvhttp_connection_handle_websocket_handshake(conn, nullptr);
    /* The result depends on internal state */
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

TEST(UvhttpConnectionApiTest, HandleWebsocketHandshakeValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    const char* ws_key = "dGhlIHNhbXBsZSBub25jZQ==";
    result = uvhttp_connection_handle_websocket_handshake(conn, ws_key);
    /* The result depends on internal state */
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

/* ========== Test WebSocket switch function ========== */

TEST(UvhttpConnectionApiTest, SwitchToWebsocketNull) {
    /* Must not crash */
    uvhttp_connection_switch_to_websocket(nullptr);
}

TEST(UvhttpConnectionApiTest, SwitchToWebsocketValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    uvhttp_connection_switch_to_websocket(conn);
    /* Verify the state change */
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}

/* ========== Test WebSocket close function ========== */

TEST(UvhttpConnectionApiTest, WebsocketCloseNull) {
    /* Must not crash */
    uvhttp_connection_websocket_close(nullptr);
}

TEST(UvhttpConnectionApiTest, WebsocketCloseValid) {
    uvhttp_server_t* server = nullptr;
    uvhttp_error_t result = uvhttp_server_new(uv_default_loop(), &server);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(server, nullptr);
    
    uvhttp_connection_t* conn = nullptr;
    result = uvhttp_connection_new(server, &conn);
    ASSERT_EQ(result, UVHTTP_OK);
    ASSERT_NE(conn, nullptr);
    
    uvhttp_connection_websocket_close(conn);
    
    uvhttp_connection_free(conn);
    uvhttp_server_free(server);
}
/* mbedtls return codes are mapped to distinct uvhttp TLS errors: WANT_WRITE
 * and WANT_READ are retryable and drive the retry paths, anything else is a
 * handshake failure. A collapsed mapping would turn a retryable stall into a
 * fatal error (or hide a real failure as retryable). */
TEST(UvhttpConnectionApiTest, TlsMapHandshakeResult) {
#if UVHTTP_FEATURE_TLS
    EXPECT_EQ(uvhttp_tls_map_handshake_result(0), UVHTTP_OK);
    EXPECT_EQ(uvhttp_tls_map_handshake_result(MBEDTLS_ERR_SSL_WANT_WRITE),
              UVHTTP_ERROR_TLS_WANT_WRITE);
    EXPECT_EQ(uvhttp_tls_map_handshake_result(MBEDTLS_ERR_SSL_WANT_READ),
              UVHTTP_ERROR_TLS_WANT_READ);
    EXPECT_EQ(uvhttp_tls_map_handshake_result(MBEDTLS_ERR_SSL_BAD_INPUT_DATA),
              UVHTTP_ERROR_TLS_HANDSHAKE);
    EXPECT_NE(UVHTTP_ERROR_TLS_WANT_READ, UVHTTP_ERROR_TLS_WANT_WRITE);
#else
    GTEST_SKIP() << "TLS not compiled in";
#endif
}
