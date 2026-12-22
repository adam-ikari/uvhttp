/**
 * @file test_e2e_automated.cpp
 * @brief Automated end-to-end integration tests for UVHTTP
 *
 * Tests the full HTTP request/response lifecycle:
 *   - HTTP methods: GET, POST, PUT, DELETE, HEAD, OPTIONS
 *   - Error handling: 404, 500
 *   - Rate limiting
 *   - Static file serving
 *
 * Each test creates an isolated server on a random port, sends real HTTP
 * requests via curl, and asserts the response status/body.
 *
 * NOTE on method-specific routing: the library uses a direct cast from
 * llhttp's enum to uvhttp's enum, but the two enums have different
 * values (llhttp: DELETE=0, GET=1, HEAD=2, POST=3, PUT=4, OPTIONS=6;
 * uvhttp: ANY=0, GET=1, POST=2, PUT=3, DELETE=4, HEAD=5, OPTIONS=6).
 * As a result, only GET and OPTIONS match correctly via
 * uvhttp_router_add_route_method().  For other methods we use
 * uvhttp_router_add_route() which registers with UVHTTP_ANY and thus
 * matches all methods on the same path.
 */

#include "uvhttp_allocator.h"
#include "uvhttp_response_internal.h"
#include "uvhttp_error.h"
#include "uvhttp_request.h"
#include "uvhttp_response.h"
#include "uvhttp_router.h"
#include "uvhttp_server.h"

#include "test_cert_path.h"

#include "uvhttp.h"

#include <arpa/inet.h>
#include <atomic>
#if UVHTTP_FEATURE_TLS
#    include <mbedtls/net_sockets.h>
#    include <mbedtls/ssl.h>
#endif
#include <fcntl.h>
#include <functional>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <gtest/gtest.h>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <uv.h>
#include <vector>

/* ===================================================================
 * Port management: use a base port so tests don't collide.
 * =================================================================== */
static int g_next_port = 22000;

static int get_next_port() {
    return g_next_port++;
}

/* ===================================================================
 * Helper: curl subprocess to capture both body and HTTP status code.
 *
 * curl -s -w '\n%{http_code}' prints the status code on the last line
 * after the response body.  We split on the last newline.
 * =================================================================== */
static std::string curl_body_and_code(const std::string& method,
                                      const std::string& url,
                                      std::string& out_code,
                                      const std::string& data = "") {
    std::string cmd;
    if (data.empty()) {
        cmd =
            "curl -sk --connect-timeout 2 --max-time 5 -w '\n%{http_code}' "
            "-X " +
            method + " \"" + url + "\" 2>/dev/null";
    } else {
        std::string escaped;
        for (char c : data) {
            if (c == '\'')
                escaped += "'\\''";
            else
                escaped += c;
        }
        cmd =
            "curl -sk --connect-timeout 2 --max-time 5 -w '\n%{http_code}' "
            "-X " +
            method + " -d '" + escaped + "' \"" + url + "\" 2>/dev/null";
    }
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe)
        return "";
    std::string result;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) {
        result.append(buf, n);
    }
    pclose(pipe);
    /* Last line is the http_code */
    size_t pos = result.rfind('\n');
    if (pos != std::string::npos) {
        out_code = result.substr(pos + 1);
        result = result.substr(0, pos);
    } else {
        out_code = result;
        result.clear();
    }
    return result;
}

/* ===================================================================
 * Helper: wait for a server to be ready by polling with curl.
 * Returns true as soon as a non-empty, non-"000" http_code is seen.
 * =================================================================== */
static bool wait_for_server(const std::string& url, int max_retries = 10) {
    for (int i = 0; i < max_retries; i++) {
        std::string cmd = "curl -sk --connect-timeout 2 --max-time 5 -o "
                          "/dev/null -w '%{http_code}' \"" +
                          url + "\" 2>/dev/null";
        FILE* pipe = popen(cmd.c_str(), "r");
        if (!pipe) {
            usleep(50000);
            continue;
        }
        char buf[16];
        size_t n = fread(buf, 1, sizeof(buf) - 1, pipe);
        buf[n] = '\0';
        int ec = pclose(pipe);
        if (ec == 0 && n > 0) {
            std::string code(buf);
            if (!code.empty() && code != "000") {
                return true;
            }
        }
        usleep(100000);
    }
    return false;
}

/* ===================================================================
 * Helper: create a temp file with the given content.  Returns the path.
 * =================================================================== */
static std::string create_temp_file(const std::string& content) {
    char tmpl[] = "/tmp/uvhttp_e2e_XXXXXX";
    int fd = mkstemp(tmpl);
    if (fd < 0)
        return "";
    std::string path(tmpl);
    ssize_t written = write(fd, content.c_str(), content.size());
    (void)written;
    close(fd);
    return path;
}

/* ===================================================================
 * Handler implementations for test routes.
 * =================================================================== */

static int handler_hello(uvhttp_request_t* request,
                         uvhttp_response_t* response) {
    (void)request;
    const char* body = "Hello, World!";
    uvhttp_response_set_status(response, 200);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_body(response, body, strlen(body));
    uvhttp_response_send(response);
    return 0;
}

static int handler_post(uvhttp_request_t* request,
                        uvhttp_response_t* response) {
    (void)request;
    const char* body = "POST response body";
    uvhttp_response_set_status(response, 201);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_body(response, body, strlen(body));
    uvhttp_response_send(response);
    return 0;
}

static int handler_put(uvhttp_request_t* request, uvhttp_response_t* response) {
    (void)request;
    const char* body = "PUT response body";
    uvhttp_response_set_status(response, 200);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_body(response, body, strlen(body));
    uvhttp_response_send(response);
    return 0;
}

static int handler_delete(uvhttp_request_t* request,
                          uvhttp_response_t* response) {
    (void)request;
    const char* body = "DELETE response body";
    uvhttp_response_set_status(response, 200);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_body(response, body, strlen(body));
    uvhttp_response_send(response);
    return 0;
}

/* Echoes the parsed method number so a test can assert the llhttp ->
 * uvhttp_method_t mapping for methods no route helper covers. */
static int handler_echo_method(uvhttp_request_t* request,
                               uvhttp_response_t* response) {
    char body[16];
    snprintf(body, sizeof(body), "%d", (int)request->method);
    uvhttp_response_set_status(response, 200);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_body(response, body, strlen(body));
    uvhttp_response_send(response);
    return 0;
}

static int handler_head(uvhttp_request_t* request,
                        uvhttp_response_t* response) {
    (void)request;
    uvhttp_response_set_status(response, 200);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_header(response, "X-Custom", "head-test");
    uvhttp_response_send(response);
    return 0;
}

static int handler_options(uvhttp_request_t* request,
                           uvhttp_response_t* response) {
    (void)request;
    uvhttp_response_set_status(response, 200);
    uvhttp_response_set_header(response, "Allow", "GET, POST, OPTIONS");
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_send(response);
    return 0;
}

static int handler_500(uvhttp_request_t* request, uvhttp_response_t* response) {
    (void)request;
    const char* body = "500 Internal Server Error";
    uvhttp_response_set_status(response, 500);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_body(response, body, strlen(body));
    uvhttp_response_send(response);
    return 0;
}

/* ===================================================================
 * E2ETestServer — lightweight RAII wrapper around a uvhttp server.
 *
 * Runs the libuv event loop in a background thread so that the server
 * can accept connections and process requests while the test thread
 * sends curl requests.
 *
 * The stop() method coordinates shutdown: it signals the background
 * thread to stop, joins it, then frees the server (which runs the loop
 * one more time to process close callbacks).  The destructor only needs
 * to close the loop itself since the server's handles are already gone.
 *
 * NOTE: ASSERT_* / EXPECT_* macros are NOT used in the constructor or
 * destructor because gtest Fatal assertions expand to a return statement
 * which is illegal inside a constructor/destructor body.
 * =================================================================== */
class E2ETestServer {
   public:
    E2ETestServer()
        : loop_(nullptr), server_(nullptr), router_(nullptr), port_(0),
          running_(false), valid_(false), loop_thread_running_(false),
          router_attached_(false) {
        loop_ = (uv_loop_t*)uvhttp_alloc(sizeof(uv_loop_t));
        if (!loop_)
            return;
        if (uv_loop_init(loop_) != 0) {
            uvhttp_free(loop_);
            loop_ = nullptr;
            return;
        }
        valid_ = true;
    }

    ~E2ETestServer() {
        stop();
        if (loop_) {
            /* Server has already been freed — just close the loop */
            uv_loop_close(loop_);
            uvhttp_free(loop_);
            loop_ = nullptr;
        }
    }

    bool is_valid() const {
        return valid_;
    }

    void init() {
        ASSERT_TRUE(valid_) << "E2ETestServer loop initialisation failed";
        ASSERT_EQ(uvhttp_server_new(loop_, &server_), UVHTTP_OK);
        ASSERT_NE(server_, nullptr);
        ASSERT_EQ(uvhttp_router_new(&router_), UVHTTP_OK);
        ASSERT_NE(router_, nullptr);
    }

    void add_route(const char* path, uvhttp_request_handler_t handler) {
        ASSERT_NE(router_, nullptr);
        ASSERT_EQ(uvhttp_router_add_route(router_, path, handler), UVHTTP_OK);
    }

    void add_route_method(const char* path, uvhttp_method_t method,
                          uvhttp_request_handler_t handler) {
        ASSERT_NE(router_, nullptr);
        ASSERT_EQ(
            uvhttp_router_add_route_method(router_, path, method, handler),
            UVHTTP_OK);
    }

    void set_router() {
        ASSERT_NE(server_, nullptr);
        ASSERT_NE(router_, nullptr);
        server_->router = router_;
        /* From here on uvhttp_server_free() owns (and frees) the router. */
        router_attached_ = true;
    }

    int start(const char* host = "127.0.0.1") {
        port_ = get_next_port();
        uvhttp_error_t err = uvhttp_server_listen(server_, host, port_);
        EXPECT_EQ(err, UVHTTP_OK) << "Failed to listen on port " << port_;
        if (err != UVHTTP_OK)
            return -1;
        running_ = true;

        /* Start the libuv event loop in a background thread */
        loop_thread_running_ = true;
        loop_thread_ = std::thread([this]() {
            while (loop_thread_running_) {
                uv_run(loop_, UV_RUN_NOWAIT);
                usleep(1000);
            }
            uv_run(loop_, UV_RUN_NOWAIT);
        });

        return port_;
    }

    void stop() {
        /* 1. Signal the background thread to stop and wait for it. */
        loop_thread_running_ = false;
        if (loop_thread_.joinable()) {
            loop_thread_.join();
        }

        /* 2. Free the server.
         *
         * The original guard (only free when running_) was wrong: a test that
         * creates the server but never starts listening — StaticFileServing,
         * which exercises the static API against uvhttp_static_create without
         * registering a handler — left server_ dangling and leaked the whole
         * server (600 B) plus its loop (448 B + 128 B realloc).
         *
         * uvhttp_server_free is safe for a server that was created but never
         * listened on: it guards the TCP handle with uv_is_closing() before
         * closing (src/uvhttp_server.c:383). The hazard the old comment warned
         * about was a *zero-initialised* struct that never went through
         * uvhttp_server_new at all — not this case, where init() allocated it.
         */
        if (server_) {
            uvhttp_server_free(server_);
            /* uvhttp_server_free frees the router only when set_router() had
             * handed it over; otherwise router_ is still ours to release. */
            if (router_attached_) {
                router_ = nullptr;
            }
            router_attached_ = false;
            server_ = nullptr;
        }

        /* 3. Free the router if the server was never started. */
        if (router_) {
            uvhttp_router_free(router_);
            router_ = nullptr;
        }

        running_ = false;
    }

    int port() const {
        return port_;
    }
    uv_loop_t* loop() {
        return loop_;
    }
    uvhttp_server_t* server() {
        return server_;
    }
#if UVHTTP_FEATURE_TLS
    /* Borrowed while the server is alive (it owns the context). */
    uvhttp_tls_context_t* tls_context() {
        return tls_ctx_;
    }
#endif
    uvhttp_router_t* router() {
        return router_;
    }

    std::string url(const std::string& path = "/") const {
        return std::string(tls_ ? "https" : "http") + "://127.0.0.1:" +
               std::to_string(port_) + path;
    }

    /* Run fn with the loop thread stopped: server and static-cache fields are
     * not thread-safe, and the loop thread reads them concurrently otherwise.
     * Keep fn to quick field operations - the server does not serve during it. */
    void on_loop(const std::function<void()>& fn) {
        bool was_running = loop_thread_running_.load();
        if (loop_thread_.joinable()) {
            loop_thread_running_ = false;
            loop_thread_.join();
        }
        fn();
        if (was_running) {
            loop_thread_running_ = true;
            loop_thread_ = std::thread([this]() {
                while (loop_thread_running_) {
                    uv_run(loop_, UV_RUN_NOWAIT);
                    usleep(1000);
                }
                uv_run(loop_, UV_RUN_NOWAIT);
            });
        }
    }

#if UVHTTP_FEATURE_TLS
    /* Hand a loaded TLS context to the server (it takes ownership). Must be
     * called before start(): listen() decides the accept path from it. */
    void enable_tls(bool require_client_cert = false, bool with_sni = false) {
        uvhttp_tls_context_t* tls = nullptr;
        ASSERT_EQ(uvhttp_tls_context_new(&tls), UVHTTP_OK);
        ASSERT_EQ(uvhttp_tls_context_load_cert_chain(
                      tls, uvhttp_test_cert_path("server.crt").c_str()),
                  UVHTTP_OK);
        ASSERT_EQ(uvhttp_tls_context_load_private_key(
                      tls, uvhttp_test_cert_path("server.key").c_str()),
                  UVHTTP_OK);
        if (with_sni) {
            ASSERT_EQ(uvhttp_tls_context_add_certificate(
                          tls, "second.example",
                          uvhttp_test_cert_path("server2.crt").c_str(),
                          uvhttp_test_cert_path("server2.key").c_str()),
                      UVHTTP_OK);
        }
        if (require_client_cert) {
            ASSERT_EQ(uvhttp_tls_context_load_ca_file(
                          tls, uvhttp_test_cert_path("ca.crt").c_str()),
                      UVHTTP_OK);
            ASSERT_EQ(uvhttp_tls_context_enable_client_auth(tls, 1),
                      UVHTTP_OK);
        }
        ASSERT_EQ(uvhttp_server_enable_tls(server_, tls), UVHTTP_OK);
        tls_ = true;
        tls_ctx_ = tls; /* borrowed: server_ owns it until stop() */
    }
#endif

   private:
    uv_loop_t* loop_;
    uvhttp_server_t* server_;
    uvhttp_router_t* router_;
    /* True once set_router() handed router_ over to server_->router. */
    bool router_attached_;
    int port_;
    bool running_;
    bool valid_;
    bool tls_ = false;
#if UVHTTP_FEATURE_TLS
    uvhttp_tls_context_t* tls_ctx_ = nullptr;
#endif
    std::atomic<bool> loop_thread_running_;
    std::thread loop_thread_;
};

static std::string curl_headers_and_body(const std::string& url) {
    std::string cmd = "curl -sk -i --max-time 5 '" + url + "' 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe)
        return "";
    std::string result;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) {
        result.append(buf, n);
    }
    pclose(pipe);
    return result;
}

#if UVHTTP_FEATURE_STATIC_FILES
static uvhttp_static_context_t* g_static_ctx_for_http_test = nullptr;

static int static_handler_for_http_test(uvhttp_request_t* request,
                                        uvhttp_response_t* response) {
    return uvhttp_static_handle_request(g_static_ctx_for_http_test, request,
                                        response);
}

/* Returns "<headers+body>\n<http_code>". A hung conditional response shows
 * up as http_code 000 (curl --max-time elapsed), which the test asserts
 * against — this is what catches a missing uvhttp_response_send on 304. */
static std::string curl_with_header(const std::string& url,
                                    const std::string& header) {
    std::string cmd = "curl -sk -i --max-time 5 -H '" + header + "' '" + url +
                      "' -w '\\n%{http_code}' 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe)
        return "";
    std::string result;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) {
        result.append(buf, n);
    }
    pclose(pipe);
    return result;
}
#endif

/* ===================================================================
 * Test fixture
 * =================================================================== */
class E2EAutomatedTest : public ::testing::Test {
   protected:
    void SetUp() override {
        server_ = new E2ETestServer();
        ASSERT_TRUE(server_->is_valid());
        server_->init();
    }

    void TearDown() override {
        delete server_;
        /* Allow the OS to release the port before the next test starts */
        usleep(100000);
    }

    E2ETestServer* server_ = nullptr;
};

/* ===================================================================
 * Tests — HTTP Method Coverage
 *
 * NOTE: uvhttp_router_add_route() registers with UVHTTP_ANY, which
 * matches any HTTP method.  We use it for POST, PUT, DELETE, and HEAD
 * because the library's method-specific dispatch (add_route_method) has
 * an enum mismatch with llhttp's parser for those methods.
 * uvhttp_router_add_route_method() works correctly for GET and OPTIONS
 * since those enum values happen to coincide.
 * =================================================================== */

TEST_F(E2EAutomatedTest, GetRequest) {
    server_->add_route_method("/get-test", UVHTTP_GET, handler_hello);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/get-test")));

    std::string code,
        body = curl_body_and_code("GET", server_->url("/get-test"), code);
    EXPECT_EQ(code, "200");
    EXPECT_EQ(body, "Hello, World!");
}

/* uvhttp_server_enable_health_check registers a handler; only the route table
 * was ever asserted on. The handler itself (200 + JSON body) had no coverage,
 * so run it over a real socket. */
TEST_F(E2EAutomatedTest, HealthCheckEndpoint) {
    server_->set_router();
    ASSERT_EQ(uvhttp_server_enable_health_check(server_->server(), "/health"),
              UVHTTP_OK);
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/health")));

    std::string code,
        body = curl_body_and_code("GET", server_->url("/health"), code);
    EXPECT_EQ(code, "200");
    EXPECT_EQ(body, "{\"status\":\"ok\"}");
}

TEST_F(E2EAutomatedTest, PostRequest) {
    server_->add_route("/post-test", handler_post);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/post-test")));

    std::string code,
        body = curl_body_and_code("POST", server_->url("/post-test"), code);
    EXPECT_EQ(code, "201");
    EXPECT_EQ(body, "POST response body");
}

TEST_F(E2EAutomatedTest, PutRequest) {
    server_->add_route("/put-test", handler_put);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/put-test")));

    std::string code,
        body = curl_body_and_code("PUT", server_->url("/put-test"), code);
    EXPECT_EQ(code, "200");
    EXPECT_EQ(body, "PUT response body");
}

TEST_F(E2EAutomatedTest, DeleteRequest) {
    server_->add_route("/delete-test", handler_delete);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/delete-test")));

    std::string code,
        body = curl_body_and_code("DELETE", server_->url("/delete-test"), code);
    EXPECT_EQ(code, "200");
    EXPECT_EQ(body, "DELETE response body");
}

TEST_F(E2EAutomatedTest, HeadRequest) {
    server_->add_route("/head-test", handler_head);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/head-test")));

    /* HEAD: use -I to inspect headers, body should be empty */
    std::string cmd = "curl -s -I -X HEAD \"" + server_->url("/head-test") +
                      "\" 2>/dev/null | head -1";
    FILE* pipe = popen(cmd.c_str(), "r");
    ASSERT_NE(pipe, nullptr);
    char buf[256];
    size_t n = fread(buf, 1, sizeof(buf) - 1, pipe);
    buf[n] = '\0';
    pclose(pipe);
    /* First line should contain "200" */
    EXPECT_NE(strstr(buf, "200"), nullptr);
}

TEST_F(E2EAutomatedTest, OptionsRequest) {
    server_->add_route_method("/options-test", UVHTTP_OPTIONS, handler_options);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/options-test")));

    std::string code, body = curl_body_and_code(
                          "OPTIONS", server_->url("/options-test"), code);
    EXPECT_EQ(code, "200");
    (void)body;
}

/* PATCH is the one method whose llhttp code (28) and uvhttp code (7) both
 * exist but differ: a direct cast would have produced some other method, so
 * the switch mapping is what makes routing by method work. */
TEST_F(E2EAutomatedTest, PatchRequestMapsToUvhttpPatch) {
    server_->add_route("/patch-test", handler_echo_method);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/patch-test")));

    std::string code,
        body = curl_body_and_code("PATCH", server_->url("/patch-test"), code);
    EXPECT_EQ(code, "200");
    EXPECT_EQ(body, std::to_string((int)UVHTTP_PATCH));
}

/* A method with no uvhttp slot (TRACE) maps to UVHTTP_ANY, which still
 * reaches a route registered without a method. */
TEST_F(E2EAutomatedTest, TraceMethodMapsToAny) {
    server_->add_route("/trace-test", handler_echo_method);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/trace-test")));

    std::string code,
        body = curl_body_and_code("TRACE", server_->url("/trace-test"), code);
    EXPECT_EQ(code, "200");
    EXPECT_EQ(body, std::to_string((int)UVHTTP_ANY));
}

/* ===================================================================
 * Tests — Error Handling
 * =================================================================== */

TEST_F(E2EAutomatedTest, NotFound404) {
    /* Only register one route, then request a non-existent path.
     * The server's built-in 404 handler should respond. */
    server_->add_route("/exists", handler_hello);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/exists")));

    std::string code,
        body = curl_body_and_code("GET", server_->url("/nonexistent"), code);
    EXPECT_EQ(code, "404");
}

TEST_F(E2EAutomatedTest, InternalServerError500) {
    server_->add_route("/error", handler_500);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/error")));

    std::string code,
        body = curl_body_and_code("GET", server_->url("/error"), code);
    EXPECT_EQ(code, "500");
    EXPECT_EQ(body, "500 Internal Server Error");
}

/* ===================================================================
 * Tests — Static File Serving
 *
 * This test validates the static file serving API directly rather than
 * going through the full HTTP round-trip, because the static handler
 * sends its response synchronously via uvhttp_response_send, which
 * interacts with the event loop in ways that can deadlock when the
 * loop is running in a background thread.
 * =================================================================== */

#if UVHTTP_FEATURE_STATIC_FILES
TEST_F(E2EAutomatedTest, StaticFileServing) {
    /* Create a temp file with known content */
    std::string content = "Hello from static file!";
    std::string filepath = create_temp_file(content);
    ASSERT_FALSE(filepath.empty());
    std::string dir = filepath.substr(0, filepath.rfind('/'));

    /* Set up static file serving context */
    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir.c_str(),
            sizeof(config.root_directory) - 1);
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.max_cache_entries = 100;

    uvhttp_static_context_t* static_ctx = nullptr;
    uvhttp_error_t result = uvhttp_static_create(&config, &static_ctx);
    ASSERT_EQ(result, UVHTTP_OK) << "Failed to create static context";
    ASSERT_NE(static_ctx, nullptr);

    std::string filename = filepath.substr(filepath.rfind('/') + 1);

    /* Verify MIME type resolution */
    char mime_type[256];
    result =
        uvhttp_static_get_mime_type("test.html", mime_type, sizeof(mime_type));
    EXPECT_EQ(result, UVHTTP_OK);
    if (result == UVHTTP_OK) {
        EXPECT_NE(strlen(mime_type), (size_t)0);
    }

    /* Verify safe path resolution (URL path relative to root) */
    char resolved[UVHTTP_MAX_FILE_PATH_SIZE];
    std::string url_path = "/" + filename;
    int safe = uvhttp_static_resolve_safe_path(dir.c_str(), url_path.c_str(),
                                               resolved, sizeof(resolved));
    EXPECT_EQ(safe, 1) << "safe path resolution failed for " << url_path
                       << " under " << dir;

    /* Verify cache configuration */
    result = uvhttp_static_set_cache_config(static_ctx, 512 * 1024, 50, 1800);
    EXPECT_EQ(result, UVHTTP_OK);

    /* Verify sendfile configuration */
    result = uvhttp_static_set_sendfile_config(static_ctx, 3000, 2, 4096);
    EXPECT_EQ(result, UVHTTP_OK);

    /* Clean up */
    uvhttp_static_free(static_ctx);
    unlink(filepath.c_str());
}

TEST_F(E2EAutomatedTest, StaticFileCustomHeadersOverHttp) {
    char dir_template[] = "/tmp/uvhttp_static_hdr_XXXXXX";
    char* dir = mkdtemp(dir_template);
    ASSERT_NE(dir, nullptr);

    std::string filepath = std::string(dir) + "/hello.txt";
    FILE* f = fopen(filepath.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    fputs("static body", f);
    fclose(f);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir, sizeof(config.root_directory) - 1);
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    strncpy(config.custom_headers,
            "X-Custom-Header: custom-value\r\nX-Second: two",
            sizeof(config.custom_headers) - 1);

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    server_->add_route("/hello.txt", static_handler_for_http_test);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    ASSERT_TRUE(wait_for_server(server_->url("/hello.txt")));

    /* 第一次走磁盘，第二次走缓存：两条路径都必须带上自定义响应头。 */
    for (int i = 0; i < 2; i++) {
        std::string raw = curl_headers_and_body(server_->url("/hello.txt"));
        EXPECT_NE(raw.find("200 OK"), std::string::npos) << raw;
        EXPECT_NE(raw.find("X-Custom-Header: custom-value"), std::string::npos)
            << raw;
        EXPECT_NE(raw.find("X-Second: two"), std::string::npos) << raw;
        EXPECT_NE(raw.find("static body"), std::string::npos) << raw;
    }

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(filepath.c_str());
    rmdir(dir);
}

/* A conditional request that matches must produce a 304 response. Two paths
 * used to set status 304 and return without calling uvhttp_response_send:
 * the >64KB sendfile path and the cold-cache small-file path. The handler
 * owns the send, so the client hung until curl's --max-time elapsed. */
TEST_F(E2EAutomatedTest, StaticConditionalRequestReturns304OverHttp) {
    char dir_template[] = "/tmp/uvhttp_static_cond_XXXXXX";
    char* dir = mkdtemp(dir_template);
    ASSERT_NE(dir, nullptr);

    /* >64KB forces the sendfile branch (no cache write), covering :1177. */
    std::string big = std::string(dir) + "/big.bin";
    FILE* f = fopen(big.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    std::string payload(128 * 1024, 'x');
    ASSERT_EQ(fwrite(payload.data(), 1, payload.size(), f), payload.size());
    fclose(f);

    /* Small file for the cold-cache branch, covering :1220. */
    std::string small = std::string(dir) + "/small.txt";
    f = fopen(small.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    fputs("small body", f);
    fclose(f);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir, sizeof(config.root_directory) - 1);
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    server_->add_route("/big.bin", static_handler_for_http_test);
    server_->add_route("/small.txt", static_handler_for_http_test);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    ASSERT_TRUE(wait_for_server(server_->url("/big.bin")));

    auto expect304 = [](const std::string& raw, const std::string& what) {
        /* curl -w appends the http_code as the last line; 000 means the
         * request timed out (the old missing-send bug). */
        std::string code = raw.substr(raw.find_last_of('\n') + 1);
        EXPECT_EQ(code, "304") << what << ": " << raw;
        EXPECT_NE(raw.find("304 Not Modified"), std::string::npos)
            << what << ": " << raw;
        /* RFC 9110 §15.4.5: a 304 must carry the validators its 200 would. */
        EXPECT_NE(raw.find("ETag:"), std::string::npos) << what << ": " << raw;
        EXPECT_NE(raw.find("Last-Modified:"), std::string::npos)
            << what << ": " << raw;
    };

    /* If-None-Match: * matches any current entity (RFC 7232 §3.2), so it
     * forces the 304 branch without depending on which headers each path
     * emits. */
    std::string first = curl_headers_and_body(server_->url("/big.bin"));
    EXPECT_NE(first.find("200 OK"), std::string::npos) << first;
    expect304(curl_with_header(server_->url("/big.bin"), "If-None-Match: *"),
              "sendfile path");

    /* Cold-cache small-file path: warm it once, then drop the cache so the
     * conditional request takes the disk read branch. */
    EXPECT_NE(curl_headers_and_body(server_->url("/small.txt")).find("200 OK"),
              std::string::npos);
    server_->on_loop([&] { uvhttp_static_clear_cache(static_ctx); });
    expect304(curl_with_header(server_->url("/small.txt"), "If-None-Match: *"),
              "cold-cache path");

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(big.c_str());
    unlink(small.c_str());
    rmdir(dir);
}

/* A TTL of 0 passed through uvhttp_static_set_cache_config is "never expire",
 * not "no change": the setter uses >= 0 with 0 documented as no-change on the
 * other knobs, so the two meanings collide on this one. Observable proof:
 * start with a 1s TTL, age an entry past it, set TTL 0, request again -- a hit
 * means the TTL really became 0; if the sentinel swallowed it, the entry is
 * still expired and the request misses. */
TEST_F(E2EAutomatedTest, StaticSetCacheTtlZeroKeepsEntries) {
    char dir_template[] = "/tmp/uvhttp_static_ttl0_XXXXXX";
    char* dir = mkdtemp(dir_template);
    ASSERT_NE(dir, nullptr);

    std::string filepath = std::string(dir) + "/keep.txt";
    FILE* f = fopen(filepath.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    fputs("keep me", f);
    fclose(f);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir, sizeof(config.root_directory) - 1);
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 1;

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    server_->add_route("/keep.txt", static_handler_for_http_test);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    ASSERT_TRUE(wait_for_server(server_->url("/keep.txt")));

    /* Fill the cache, then let the 1s TTL lapse. */
    EXPECT_NE(curl_headers_and_body(server_->url("/keep.txt"))
                  .find("keep me"),
              std::string::npos);
    sleep(2);

    int hits_before = -1;
    server_->on_loop([&] {
        ASSERT_EQ(uvhttp_static_set_cache_config(static_ctx, 0, 0, 0),
                  UVHTTP_OK);
        uvhttp_static_get_cache_stats(static_ctx, nullptr, nullptr,
                                      &hits_before, nullptr, nullptr);
    });

    EXPECT_NE(curl_headers_and_body(server_->url("/keep.txt"))
                  .find("keep me"),
              std::string::npos);

    int hits_after = -1;
    server_->on_loop([&] {
        uvhttp_static_get_cache_stats(static_ctx, nullptr, nullptr,
                                      &hits_after, nullptr, nullptr);
    });
    EXPECT_EQ(hits_after, hits_before + 1)
        << "TTL 0 must mean never expire: the aged entry is served from cache";

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(filepath.c_str());
    rmdir(dir);
}

/* A cached file whose bytes exceed UVHTTP_MAX_BODY_SIZE: the range is
 * satisfiable, but set_body refuses to hold it. Ignoring that return sent a
 * 200 with no body -- a truncated answer indistinguishable from a success.
 * The handler must report an error instead. Covers the cold-cache path where
 * set_body is the one that materialises the body. */
TEST_F(E2EAutomatedTest, StaticFileOverBodyLimitFailsLoudly) {
    /* The file has to exceed the body limit AND stay under the sendfile
     * threshold, or the set_body path is never reached. With the default 1MB
     * limit the window is empty; configure a smaller UVHTTP_MAX_BODY_SIZE
     * (the CMake option) to exercise it. */
    if ((size_t)UVHTTP_MAX_BODY_SIZE + 1024 > UVHTTP_SENDFILE_MIN_FILE_SIZE) {
        GTEST_SKIP() << "body limit " << UVHTTP_MAX_BODY_SIZE
                     << " leaves no file size between it and the "
                     << UVHTTP_SENDFILE_MIN_FILE_SIZE << "-byte sendfile threshold";
    }

    char dir_template[] = "/tmp/uvhttp_static_bigbody_XXXXXX";
    char* dir = mkdtemp(dir_template);
    ASSERT_NE(dir, nullptr);

    std::string filepath = std::string(dir) + "/huge.bin";
    FILE* f = fopen(filepath.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    /* Must stay under UVHTTP_SENDFILE_MIN_FILE_SIZE (64KB): above it the file
     * is streamed and set_body is never involved. A build with a smaller body
     * limit (e.g. -DUVHTTP_MAX_BODY_SIZE=1024) is what makes this reachable. */
    std::string payload((size_t)UVHTTP_MAX_BODY_SIZE + 1024, 'h');
    ASSERT_EQ(fwrite(payload.data(), 1, payload.size(), f), payload.size());
    fclose(f);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir, sizeof(config.root_directory) - 1);
    config.max_cache_size = 8 * 1024 * 1024;
    config.max_cache_entries = 10;

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    server_->add_route("/huge.bin", static_handler_for_http_test);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    /* No wait_for_server here: it polls with curl, and any non-"000" status
     * (including the 500 this test expects when the body limit is small)
     * ends the poll -- so the probe itself would consume the one error path
     * the assertions are about. The route is registered before listen, so
     * the request below is enough. */

    std::string raw = curl_headers_and_body(server_->url("/huge.bin"));
    /* The body cannot be copied, so the answer must be an error status with
     * an error body -- never "200 OK" followed by nothing. */
    EXPECT_EQ(raw.find("200 OK"), std::string::npos) << raw.substr(0, 200);
    EXPECT_NE(raw.find("500"), std::string::npos) << raw.substr(0, 200);

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(filepath.c_str());
    rmdir(dir);
}

/* A max_file_size lowered at runtime must take effect on the next request:
 * the setter only writes ctx->config, but the check reads it before every
 * read, so a cached file is still re-judged (the cache lookup happens first,
 * so drop the cache to exercise the disk path honestly). */
TEST_F(E2EAutomatedTest, StaticMaxFileSizeRuntimeChangeApplies) {
    char dir_template[] = "/tmp/uvhttp_static_maxfs_XXXXXX";
    char* dir = mkdtemp(dir_template);
    ASSERT_NE(dir, nullptr);

    std::string filepath = std::string(dir) + "/medium.bin";
    FILE* f = fopen(filepath.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    std::string payload(4096, 'm');
    ASSERT_EQ(fwrite(payload.data(), 1, payload.size(), f), payload.size());
    fclose(f);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir, sizeof(config.root_directory) - 1);
    config.max_cache_size = 1024 * 1024;

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    server_->add_route("/medium.bin", static_handler_for_http_test);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    ASSERT_TRUE(wait_for_server(server_->url("/medium.bin")));

    /* Served normally under the built-in default limit. */
    EXPECT_NE(curl_headers_and_body(server_->url("/medium.bin"))
                  .find("200 OK"),
              std::string::npos);

    /* Lower the limit below the file size and drop the cache entry so the
     * request has to go through the size check again. */
    server_->on_loop([&] {
        ASSERT_EQ(uvhttp_static_set_max_file_size(static_ctx, 1024),
                  UVHTTP_OK);
        uvhttp_static_clear_cache(static_ctx);
    });

    std::string raw = curl_headers_and_body(server_->url("/medium.bin"));
    EXPECT_NE(raw.find("413"), std::string::npos) << raw.substr(0, 200);

    /* Restoring 0 means the built-in default, which accepts it again. */
    server_->on_loop([&] {
        ASSERT_EQ(uvhttp_static_set_max_file_size(static_ctx, 0),
                  UVHTTP_OK);
        uvhttp_static_clear_cache(static_ctx);
    });
    raw = curl_headers_and_body(server_->url("/medium.bin"));
    EXPECT_NE(raw.find("200 OK"), std::string::npos) << raw.substr(0, 200);

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(filepath.c_str());
    rmdir(dir);
}

/* Error branches that match a request (400/413/414/500) must send their own
 * response. Returning a non-OK result let the outer dispatch overwrite the
 * status with a generic 404. This exercises the 413 file-size branch. */
TEST_F(E2EAutomatedTest, StaticPayloadTooLargeStatusOverHttp) {
    char dir_template[] = "/tmp/uvhttp_static_413_XXXXXX";
    char* dir = mkdtemp(dir_template);
    ASSERT_NE(dir, nullptr);

    std::string big = std::string(dir) + "/big.bin";
    FILE* f = fopen(big.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    std::string payload(4096, 'x');
    ASSERT_EQ(fwrite(payload.data(), 1, payload.size(), f), payload.size());
    fclose(f);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir, sizeof(config.root_directory) - 1);
    config.max_file_size = 1024; /* the 4KB file exceeds the limit */
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    server_->add_route("/big.bin", static_handler_for_http_test);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    ASSERT_TRUE(wait_for_server(server_->url("/big.bin")));

    std::string raw = curl_headers_and_body(server_->url("/big.bin"));
    EXPECT_NE(raw.find("413"), std::string::npos) << raw;
    EXPECT_EQ(raw.find("404 Not Found"), std::string::npos) << raw;

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(big.c_str());
    rmdir(dir);
}

TEST_F(E2EAutomatedTest, StaticRootDirectoryListingOverHttp) {
    char dir_template[] = "/tmp/uvhttp_static_list_XXXXXX";
    char* dir = mkdtemp(dir_template);
    ASSERT_NE(dir, nullptr);

    std::string plain = std::string(dir) + "/a b.txt";
    FILE* f = fopen(plain.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    fputs("plain", f);
    fclose(f);

    std::string odd = std::string(dir) + "/<svg onload=alert(1)>.txt";
    f = fopen(odd.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    fputs("odd", f);
    fclose(f);

    ASSERT_EQ(mkdir((std::string(dir) + "/sub").c_str(), 0755), 0);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir, sizeof(config.root_directory) - 1);
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    config.enable_directory_listing = 1;

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    server_->add_route("/", static_handler_for_http_test);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    ASSERT_TRUE(wait_for_server(server_->url("/")));

    /* The root request resolves to the directory and must reach the listing
     * branch, which owns sending its own response. */
    std::string raw = curl_headers_and_body(server_->url("/"));
    EXPECT_NE(raw.find("200 OK"), std::string::npos) << raw;
    EXPECT_NE(raw.find("href=\"a%20b.txt\""), std::string::npos) << raw;
    EXPECT_NE(raw.find("href=\"%3Csvg%20onload%3Dalert%281%29%3E.txt\""),
              std::string::npos)
        << raw;
    EXPECT_NE(raw.find("&lt;svg"), std::string::npos) << raw;
    EXPECT_EQ(raw.find("<svg"), std::string::npos) << raw;
    EXPECT_NE(raw.find("href=\"sub/\""), std::string::npos) << raw;

    std::string code;
    curl_body_and_code("GET", server_->url("/missing.txt"), code);
    EXPECT_EQ(code, "404");

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(plain.c_str());
    unlink(odd.c_str());
    rmdir((std::string(dir) + "/sub").c_str());
    rmdir(dir);
}

TEST_F(E2EAutomatedTest, StaticRootServesIndexOverHttp) {
    char dir_template[] = "/tmp/uvhttp_static_root_XXXXXX";
    char* dir = mkdtemp(dir_template);
    ASSERT_NE(dir, nullptr);

    std::string filepath = std::string(dir) + "/index.html";
    FILE* f = fopen(filepath.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    fputs("root index body", f);
    fclose(f);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, dir, sizeof(config.root_directory) - 1);
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;
    strncpy(config.index_file, "index.html", sizeof(config.index_file) - 1);

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    server_->add_route("/", static_handler_for_http_test);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    ASSERT_TRUE(wait_for_server(server_->url("/")));

    std::string raw = curl_headers_and_body(server_->url("/"));
    EXPECT_NE(raw.find("200 OK"), std::string::npos) << raw;
    EXPECT_NE(raw.find("root index body"), std::string::npos) << raw;

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(filepath.c_str());
    rmdir(dir);
}
#endif /* UVHTTP_FEATURE_STATIC_FILES */

/* ===================================================================
 * Tests — Multiple Methods on a Single Path
 * =================================================================== */

TEST_F(E2EAutomatedTest, MultipleMethodsSamePath) {
    /* Use add_route (UVHTTP_ANY) for all methods since method-specific
     * dispatch is broken for POST/PUT/DELETE/HEAD due to llhttp enum mismatch.
     */
    server_->add_route("/resource", handler_hello);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/resource")));

    /* All methods should hit the same handler */
    {
        std::string code,
            body = curl_body_and_code("GET", server_->url("/resource"), code);
        EXPECT_EQ(code, "200");
        EXPECT_EQ(body, "Hello, World!");
    }
    {
        std::string code,
            body = curl_body_and_code("POST", server_->url("/resource"), code);
        EXPECT_EQ(code, "200");
        EXPECT_EQ(body, "Hello, World!");
    }
    {
        std::string code,
            body = curl_body_and_code("PUT", server_->url("/resource"), code);
        EXPECT_EQ(code, "200");
        EXPECT_EQ(body, "Hello, World!");
    }
    {
        std::string code, body = curl_body_and_code(
                              "DELETE", server_->url("/resource"), code);
        EXPECT_EQ(code, "200");
        EXPECT_EQ(body, "Hello, World!");
    }
}

/* Serve an in-memory blob through the binary-route API. The handler is
 * duplicated in the array and router-cache implementations, so this test
 * covers whichever one the build selected. */
TEST_F(E2EAutomatedTest, BinaryRouteServesInMemoryData) {
    static const unsigned char kBinary[] = {0x00, 0x01, 'B', 'I', 'N', 0xff};
    ASSERT_EQ(uvhttp_router_add_binary_route(
                  server_->router(), "/bin", "application/octet-stream",
                  kBinary, sizeof(kBinary)),
              UVHTTP_OK);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);

    std::string raw = curl_headers_and_body(server_->url("/bin"));
    EXPECT_NE(raw.find("200 OK"), std::string::npos) << raw.substr(0, 200);
    EXPECT_NE(raw.find("Content-Type: application/octet-stream"),
              std::string::npos);
    EXPECT_NE(raw.find(std::string((const char*)kBinary, sizeof(kBinary))),
              std::string::npos);
}

/* ===================================================================
 * Tests — Concurrent Requests
 * =================================================================== */

TEST_F(E2EAutomatedTest, ConcurrentRequests) {
    server_->add_route("/", handler_hello);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/")));

    const int N = 10;
    std::vector<std::string> codes(N);
    std::vector<std::string> bodies(N);
    std::vector<FILE*> pipes(N);

    /* Launch all curl processes in parallel */
    for (int i = 0; i < N; i++) {
        std::string cmd = "curl -s -w '\n%{http_code}' \"" + server_->url("/") +
                          "\" 2>/dev/null";
        pipes[i] = popen(cmd.c_str(), "r");
    }

    /* Collect results */
    for (int i = 0; i < N; i++) {
        ASSERT_NE(pipes[i], nullptr);
        std::string result;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), pipes[i])) > 0) {
            result.append(buf, n);
        }
        pclose(pipes[i]);
        size_t pos = result.rfind('\n');
        if (pos != std::string::npos) {
            codes[i] = result.substr(pos + 1);
            bodies[i] = result.substr(0, pos);
        } else {
            codes[i] = result;
        }
        EXPECT_EQ(codes[i], "200") << "Concurrent request " << i;
        EXPECT_EQ(bodies[i], "Hello, World!") << "Concurrent request " << i;
    }
}

/* ===================================================================
 * Tests — Server Lifecycle
 * =================================================================== */

TEST_F(E2EAutomatedTest, ServerStartStop) {
    server_->add_route("/", handler_hello);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/")));

    /* Verify server is running */
    std::string code, body = curl_body_and_code("GET", server_->url("/"), code);
    EXPECT_EQ(code, "200");
    EXPECT_EQ(body, "Hello, World!");

    /* Cleanup happens in TearDown */
}

/* ===================================================================
 * main — gtest entry point
 * =================================================================== */

int main(int argc, char** argv) {
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
#if UVHTTP_FEATURE_TLS
/* The TLS handshake / encrypted read/write paths have no other wire-level
 * coverage: unit tests stop at the tls API. curl -k drives a real handshake
 * against the mbedtls server in the loop thread. */
TEST_F(E2EAutomatedTest, HttpsGetOverTls) {
    server_->add_route_method("/tls-test", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls();
    ASSERT_EQ(uvhttp_server_is_tls_enabled(server_->server()), 1);
    int port = server_->start();
    ASSERT_GT(port, 0);
    ASSERT_TRUE(wait_for_server(server_->url("/tls-test")));

    std::string code,
        body = curl_body_and_code("GET", server_->url("/tls-test"), code);
    EXPECT_EQ(code, "200");
    EXPECT_EQ(body, "Hello, World!");
}
#endif

#if UVHTTP_FEATURE_TLS
/* Run a shell command and return its stdout (used to read curl's
 * -w '%{http_code}' without a body). */
static std::string run_capture(const std::string& cmd) {
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        return "";
    }
    std::string out;
    char buf[256];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) {
        out.append(buf, n);
    }
    pclose(pipe);
    return out;
}

/* mTLS: when the server requires a client certificate, a request with one
 * signed by the configured CA succeeds and one without must not complete the
 * handshake. Asserting only the success side would pass even if client auth
 * were silently disabled. */
TEST_F(E2EAutomatedTest, MutualTlsRequiresClientCert) {
    server_->add_route_method("/mtls", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls(/*require_client_cert=*/true);
    ASSERT_EQ(uvhttp_server_is_tls_enabled(server_->server()), 1);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "https://127.0.0.1:" + std::to_string(port) + "/mtls";
    const std::string common =
        "curl -sk --connect-timeout 2 --max-time 5 -o /dev/null "
        "-w '%{http_code}' ";

    std::string with_cert = run_capture(
        common + "--cert '" + uvhttp_test_cert_path("client.crt") +
        "' --key '" + uvhttp_test_cert_path("client.key") + "' '" + url +
        "' 2>/dev/null");
    EXPECT_EQ(with_cert, "200");

    std::string without_cert =
        run_capture(common + "'" + url + "' 2>/dev/null");
    EXPECT_NE(without_cert, "200") << "mTLS accepted a client without a cert";
}
/* Disabling CRL checking must not silently disable certificate
 * verification: enable_crl_checking(ctx, 0) used to set authmode to
 * VERIFY_NONE, so mTLS stopped rejecting clients without a certificate. */
TEST_F(E2EAutomatedTest, DisablingCrlCheckingKeepsMutualTls) {
    server_->add_route_method("/mtls", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls(/*require_client_cert=*/true);
    ASSERT_EQ(uvhttp_tls_context_enable_crl_checking(server_->tls_context(), 0),
              UVHTTP_OK);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "https://127.0.0.1:" + std::to_string(port) + "/mtls";
    std::string without_cert =
        run_capture("curl -sk --connect-timeout 2 --max-time 5 -o /dev/null "
                    "-w '%{http_code}' '" +
                    url + "' 2>/dev/null");
    EXPECT_NE(without_cert, "200")
        << "disabling CRL checking disabled client-certificate verification";
}

/* CRL enforcement: the client certificate is listed as revoked in ca.crl,
 * so the handshake must fail once the CRL is loaded and checking is on. The
 * same certificate is accepted without the CRL (MutualTlsRequiresClientCert),
 * so this cannot pass by rejecting every client. */
TEST_F(E2EAutomatedTest, RevokedClientCertIsRejectedWhenCrlLoaded) {
    server_->add_route_method("/mtls", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls(/*require_client_cert=*/true);
    uvhttp_tls_context_t* tls = server_->tls_context();
    ASSERT_EQ(uvhttp_tls_context_enable_crl_checking(tls, 1), UVHTTP_OK);
    ASSERT_EQ(
        uvhttp_tls_load_crl_file(tls, uvhttp_test_cert_path("ca.crl").c_str()),
        UVHTTP_OK);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "https://127.0.0.1:" + std::to_string(port) + "/mtls";
    std::string with_cert = run_capture(
        "curl -sk --connect-timeout 2 --max-time 5 -o /dev/null "
        "-w '%{http_code}' --cert '" +
        uvhttp_test_cert_path("client.crt") + "' --key '" +
        uvhttp_test_cert_path("client.key") + "' '" + url + "' 2>/dev/null");
    EXPECT_NE(with_cert, "200")
        << "a revoked client certificate completed the handshake";
}

/* Same enforcement when the CRL is loaded before checking is enabled:
 * enable_crl_checking must not re-initialize (and so wipe) the parsed CRL. */
TEST_F(E2EAutomatedTest, RevokedClientCertIsRejectedWhenCrlLoadedFirst) {
    server_->add_route_method("/mtls", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls(/*require_client_cert=*/true);
    uvhttp_tls_context_t* tls = server_->tls_context();
    ASSERT_EQ(
        uvhttp_tls_load_crl_file(tls, uvhttp_test_cert_path("ca.crl").c_str()),
        UVHTTP_OK);
    ASSERT_EQ(uvhttp_tls_context_enable_crl_checking(tls, 1), UVHTTP_OK);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "https://127.0.0.1:" + std::to_string(port) + "/mtls";
    std::string with_cert = run_capture(
        "curl -sk --connect-timeout 2 --max-time 5 -o /dev/null "
        "-w '%{http_code}' --cert '" +
        uvhttp_test_cert_path("client.crt") + "' --key '" +
        uvhttp_test_cert_path("client.key") + "' '" + url + "' 2>/dev/null");
    EXPECT_NE(with_cert, "200")
        << "a revoked client certificate completed the handshake";
}

/* Enabling TLS 1.3 must not drop TLS 1.2: the switch used to raise the
 * MINIMUM protocol version to 1.3, silently rejecting every 1.2-only
 * client. It should only decide whether 1.3 is offered. */
TEST_F(E2EAutomatedTest, EnablingTls13KeepsTls12Clients) {
    server_->add_route_method("/tls-version", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls();
    ASSERT_EQ(uvhttp_tls_context_enable_tls13(server_->tls_context(), 1),
              UVHTTP_OK);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "https://127.0.0.1:" + std::to_string(port) + "/tls-version";
    const std::string opts =
        "-sk --connect-timeout 2 --max-time 5 -o /dev/null -w '%{http_code}' ";
    std::string tls12 = run_capture(
        "curl " + opts + "--tlsv1.2 --tls-max 1.2 '" + url + "' 2>/dev/null");
    EXPECT_EQ(tls12, "200") << "TLS 1.2 client was rejected after enable_tls13";
    std::string tls13 = run_capture(
        "curl " + opts + "--tlsv1.3 --tls-max 1.3 '" + url + "' 2>/dev/null");
    EXPECT_EQ(tls13, "200");
}

/* The other direction: enable_tls13(0) must stop offering 1.3. */
TEST_F(E2EAutomatedTest, DisablingTls13RejectsTls13Clients) {
    server_->add_route_method("/tls-version", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls();
    ASSERT_EQ(uvhttp_tls_context_enable_tls13(server_->tls_context(), 0),
              UVHTTP_OK);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "https://127.0.0.1:" + std::to_string(port) + "/tls-version";
    const std::string opts =
        "-sk --connect-timeout 2 --max-time 5 -o /dev/null -w '%{http_code}' ";
    std::string tls12 = run_capture(
        "curl " + opts + "--tlsv1.2 --tls-max 1.2 '" + url + "' 2>/dev/null");
    EXPECT_EQ(tls12, "200");
    std::string tls13 = run_capture(
        "curl " + opts + "--tlsv1.3 --tls-max 1.3 '" + url + "' 2>/dev/null");
    EXPECT_NE(tls13, "200") << "TLS 1.3 was still offered after disabling it";
}
#endif

#if UVHTTP_FEATURE_COMPRESSION
#    include "miniz.h"

/* Deterministic, highly compressible body shared by the handler and the
 * assertions. */
static std::string CompressibleBody() {
    std::string body;
    body.reserve(4096);
    for (int i = 0; i < 4096; ++i) {
        body.push_back((char)('a' + (i % 26)));
    }
    return body;
}

static int handler_compressed(uvhttp_request_t* request,
                              uvhttp_response_t* response) {
    (void)request;
    const std::string body = CompressibleBody();
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_compress(response, 1);
    uvhttp_response_set_body(response, body.data(), body.size());
    uvhttp_response_send(response);
    return 0;
}

/* Sets an application Vary before enabling compression. */
static int handler_compressed_with_vary(uvhttp_request_t* request,
                                        uvhttp_response_t* response) {
    (void)request;
    const std::string body = CompressibleBody();
    uvhttp_response_set_header(response, "Vary", "Origin");
    /* A different field name that merely contains "Accept-Encoding": it must
     * not count as having declared the real one. */
    uvhttp_response_set_header(response, "Vary", "X-Accept-Encoding");
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_compress(response, 1);
    uvhttp_response_set_body(response, body.data(), body.size());
    uvhttp_response_send(response);
    return 0;
}

/* The compressed response must be valid gzip on the wire, not merely
 * smaller: curl decodes it back to the original body. The raw-bytes check
 * keeps the test from passing on an identity response. */
TEST_F(E2EAutomatedTest, CompressedResponseIsValidGzipOnTheWire) {
    server_->add_route_method("/compressed", UVHTTP_GET, handler_compressed);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "http://127.0.0.1:" + std::to_string(port) + "/compressed";
    std::string raw =
        run_capture("curl -s --max-time 5 '" + url + "' 2>/dev/null");
    ASSERT_GE(raw.size(), 2u);
    EXPECT_EQ((unsigned char)raw[0], 0x1f) << "not a gzip stream";
    EXPECT_EQ((unsigned char)raw[1], 0x8b) << "not a gzip stream";

    /* Check the trailer ourselves: curl decodes a stream with a bad CRC
     * without failing, so the round-trip alone would not catch it. */
    const std::string body = CompressibleBody();
    ASSERT_GE(raw.size(), 18u);
    const unsigned char* tp = (const unsigned char*)raw.data() + raw.size() - 8;
    unsigned long crc = (unsigned long)mz_crc32(
        MZ_CRC32_INIT, (const unsigned char*)body.data(), body.size());
    unsigned long got_crc = (unsigned long)tp[0] | ((unsigned long)tp[1] << 8) |
                            ((unsigned long)tp[2] << 16) |
                            ((unsigned long)tp[3] << 24);
    EXPECT_EQ(got_crc, crc & 0xffffffffUL) << "gzip CRC does not match";
    unsigned long got_isize =
        (unsigned long)tp[4] | ((unsigned long)tp[5] << 8) |
        ((unsigned long)tp[6] << 16) | ((unsigned long)tp[7] << 24);
    EXPECT_EQ(got_isize, (unsigned long)(body.size() & 0xffffffffUL))
        << "gzip ISIZE does not match";

    std::string decoded = run_capture("curl -s --compressed --max-time 5 '" +
                                      url + "' 2>/dev/null");
    EXPECT_EQ(decoded, body) << "gzip stream did not round-trip";
}

/* A peer that explicitly refuses gzip gets the identity body even when the
 * handler asks for compression; an absent field keeps the old behaviour. */
TEST_F(E2EAutomatedTest, ExplicitGzipRefusalDisablesCompression) {
    server_->add_route_method("/compressed", UVHTTP_GET, handler_compressed);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);
    const std::string url =
        "http://127.0.0.1:" + std::to_string(port) + "/compressed";

    std::string refused =
        run_capture("curl -s --max-time 5 -H 'Accept-Encoding: gzip;q=0' '" +
                    url + "' 2>/dev/null");
    EXPECT_EQ(refused, CompressibleBody()) << "gzip was sent despite q=0";

    std::string accepted =
        run_capture("curl -s --max-time 5 -H 'Accept-Encoding: gzip' '" + url +
                    "' 2>/dev/null");
    ASSERT_GE(accepted.size(), 2u);
    EXPECT_EQ((unsigned char)accepted[0], 0x1f);

    /* No Accept-Encoding: unchanged, still compressed. */
    std::string absent =
        run_capture("curl -s --max-time 5 '" + url + "' 2>/dev/null");
    ASSERT_GE(absent.size(), 2u);
    EXPECT_EQ((unsigned char)absent[0], 0x1f);

    /* The representation depends on Accept-Encoding, so caches must key on
     * it even when this particular client gets identity.
     */
    std::string headers =
        run_capture("curl -s -i --max-time 5 -H 'Accept-Encoding: gzip;q=0' '" +
                    url + "' 2>/dev/null");
    EXPECT_NE(headers.find("Vary: Accept-Encoding"), std::string::npos)
        << headers.substr(0, headers.find("\r\n\r\n"));
}

/* An application-set Vary must not suppress the Accept-Encoding one: the
 * body is still negotiated. Both field lines may be sent (Vary is a list). */
TEST_F(E2EAutomatedTest, AppVaryDoesNotHideAcceptEncoding) {
    server_->add_route_method("/compressed-vary", UVHTTP_GET,
                              handler_compressed_with_vary);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "http://127.0.0.1:" + std::to_string(port) + "/compressed-vary";
    std::string raw =
        run_capture("curl -s -i --max-time 5 '" + url + "' 2>/dev/null");
    size_t hdr_end = raw.find("\r\n\r\n");
    ASSERT_NE(hdr_end, std::string::npos);
    std::string headers = raw.substr(0, hdr_end);
    EXPECT_NE(headers.find("Vary: Origin"), std::string::npos) << headers;
    EXPECT_NE(headers.find("Vary: X-Accept-Encoding"), std::string::npos)
        << headers;
    EXPECT_NE(headers.find("Vary: Accept-Encoding"), std::string::npos)
        << headers;
}
#endif /* UVHTTP_FEATURE_COMPRESSION */

#if UVHTTP_FEATURE_TLS
/* Echo the subject of the verified client certificate. This is the public
 * get_peer_cert/get_cert_subject pair used from a handler during a real
 * handshake, not just against an in-memory mbedtls context. */
static int handler_peer_subject(uvhttp_request_t* request,
                                uvhttp_response_t* response) {
    char subject[256] = "(no peer)";
    uvhttp_connection_t* conn = (uvhttp_connection_t*)request->client->data;
    if (conn && conn->ssl) {
        mbedtls_x509_crt* peer =
            uvhttp_tls_get_peer_cert((mbedtls_ssl_context*)conn->ssl);
        if (peer &&
            uvhttp_tls_get_cert_subject(peer, subject, sizeof(subject)) <= 0) {
            snprintf(subject, sizeof(subject), "(no subject)");
        }
    }
    uvhttp_response_set_status(response, 200);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_body(response, subject, strlen(subject));
    uvhttp_response_send(response);
    return 0;
}

TEST_F(E2EAutomatedTest, MutualTlsPeerCertSubjectVisible) {
    server_->add_route_method("/peer", UVHTTP_GET, handler_peer_subject);
    server_->set_router();
    server_->enable_tls(/*require_client_cert=*/true);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "https://127.0.0.1:" + std::to_string(port) + "/peer";
    std::string out = run_capture(
        "curl -sk --connect-timeout 2 --max-time 5 --cert '" +
        uvhttp_test_cert_path("client.crt") + "' --key '" +
        uvhttp_test_cert_path("client.key") + "' '" + url + "' 2>/dev/null");
    EXPECT_NE(out.find("Test Client"), std::string::npos) << out;
}
#endif

#if UVHTTP_FEATURE_TLS
/* HTTPS keep-alive: the second request must reuse the TLS connection
 * (num_connects 0), not open a new one. This is the regression pin for the
 * historical "second request on a TLS connection never parsed" bug. */
TEST_F(E2EAutomatedTest, HttpsKeepAliveReusesConnection) {
    server_->add_route_method("/ka", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls();
    ASSERT_EQ(uvhttp_server_is_tls_enabled(server_->server()), 1);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string url =
        "https://127.0.0.1:" + std::to_string(port) + "/ka";
    std::string out = run_capture(
        "curl -sk --connect-timeout 2 --max-time 5 -o /dev/null -o /dev/null "
        "-w '%{http_code} %{num_connects}\\n' '" +
        url + "' '" + url + "' 2>/dev/null");
    EXPECT_EQ(out, "200 1\n200 0\n") << out;
}
#endif

#if UVHTTP_FEATURE_TLS
struct DelayedBio {
    int fd;
    int delay_ms;
    bool delayed;
};

static int DelayedSend(void* ctx, const unsigned char* buf, size_t len) {
    DelayedBio* bio = (DelayedBio*)ctx;
    ssize_t n = send(bio->fd, buf, len, 0);
    if (n < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK)
                   ? MBEDTLS_ERR_SSL_WANT_WRITE
                   : MBEDTLS_ERR_NET_SEND_FAILED;
    }
    return (int)n;
}

/* First read is delayed: the server's handshake flight has to fit in the
 * socket buffers while nobody drains them. */
static int DelayedRecv(void* ctx, unsigned char* buf, size_t len) {
    DelayedBio* bio = (DelayedBio*)ctx;
    if (!bio->delayed) {
        bio->delayed = true;
        usleep((useconds_t)bio->delay_ms * 1000);
    }
    ssize_t n = recv(bio->fd, buf, len, 0);
    if (n < 0) {
        return (errno == EAGAIN || errno == EWOULDBLOCK)
                   ? MBEDTLS_ERR_SSL_WANT_READ
                   : MBEDTLS_ERR_NET_RECV_FAILED;
    }
    if (n == 0) {
        return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    }
    return (int)n;
}

static int FixedRng(void*, unsigned char* out, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        out[i] = (unsigned char)(i * 7 + 3);
    }
    return 0;
}

/* A handshake record larger than the socket send buffer must resume on
 * writability, not wait for readability. A long certificate chain makes the
 * server flight exceed a deliberately tiny SO_SNDBUF, and the client delays
 * its first read so the buffer really fills. */
TEST_F(E2EAutomatedTest, TlsHandshakeResumesAfterWantWrite) {
    server_->add_route("/wantwrite", handler_hello);
    server_->set_router();

    uvhttp_tls_context_t* tls = nullptr;
    ASSERT_EQ(uvhttp_tls_context_new(&tls), UVHTTP_OK);
    ASSERT_EQ(uvhttp_tls_context_load_cert_chain(
                  tls, uvhttp_test_cert_path("server.crt").c_str()),
              UVHTTP_OK);
    ASSERT_EQ(uvhttp_tls_context_load_private_key(
                  tls, uvhttp_test_cert_path("server.key").c_str()),
              UVHTTP_OK);
    for (int i = 0; i < 16; ++i) {
        ASSERT_EQ(uvhttp_tls_context_add_extra_chain_cert(
                      tls, uvhttp_test_cert_path("server.crt").c_str()),
                  UVHTTP_OK);
    }
    ASSERT_EQ(uvhttp_server_enable_tls(server_->server(), tls), UVHTTP_OK);

    int port = server_->start();
    ASSERT_GT(port, 0);

    server_->on_loop([this]() {
        uv_os_fd_t fd = -1;
        ASSERT_EQ(uv_fileno((uv_handle_t*)&server_->server()->tcp_handle, &fd),
                  0);
        int sndbuf = 4608;
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
    });

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(fd, 0);
    int rcvbuf = 4096;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    struct timeval tv = {3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    ASSERT_EQ(connect(fd, (struct sockaddr*)&addr, sizeof(addr)), 0);

    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    ASSERT_EQ(mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                          MBEDTLS_SSL_TRANSPORT_STREAM,
                                          MBEDTLS_SSL_PRESET_DEFAULT),
              0);
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf, FixedRng, nullptr);
    ASSERT_EQ(mbedtls_ssl_setup(&ssl, &conf), 0);
    DelayedBio bio = {fd, 500, false};
    mbedtls_ssl_set_bio(&ssl, &bio, DelayedSend, DelayedRecv, nullptr);

    int ret = mbedtls_ssl_handshake(&ssl);
    EXPECT_EQ(ret, 0) << "handshake did not resume after WANT_WRITE: " << ret;

    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    close(fd);
}
#endif

#if UVHTTP_FEATURE_TLS && UVHTTP_FEATURE_WEBSOCKET
static int ws_noop_connect(uvhttp_ws_connection_t* ws) {
    (void)ws;
    return 0;
}
static int ws_echo_message(uvhttp_ws_connection_t* ws, const char* data,
                           size_t len, int opcode) {
    if (opcode == 0x1) { /* text */
        uvhttp_server_ws_send(ws, data, len);
    }
    return 0;
}
static int ws_noop_close(uvhttp_ws_connection_t* ws) {
    (void)ws;
    return 0;
}
static int ws_noop_error(uvhttp_ws_connection_t* ws, int code,
                         const char* msg) {
    (void)ws;
    (void)code;
    (void)msg;
    return 0;
}

/* The WebSocket upgrade over TLS takes the TLS write path and then must NOT
 * schedule a plain-HTTP restart (it would override the WS read callback).
 * Only a real handshake exercises that combination. */
TEST_F(E2EAutomatedTest, WebSocketUpgradeOverTls) {
    uvhttp_ws_handler_t ws_handler = {};
    ws_handler.on_connect = ws_noop_connect;
    ws_handler.on_message = ws_echo_message;
    ws_handler.on_close = ws_noop_close;
    ws_handler.on_error = ws_noop_error;
    ASSERT_EQ(uvhttp_server_register_ws_handler(server_->server(), "/ws",
                                                &ws_handler),
              UVHTTP_OK);
    server_->set_router();
    server_->enable_tls();
    int port = server_->start();
    ASSERT_GT(port, 0);

    /* Raw TLS + raw HTTP + one masked WS text frame ("hello", mask
     * 01 02 03 04) in the same write: curl cannot do this. The key is the
     * RFC 6455 example. The echoed frame is unmasked, so its payload appears
     * literally in the decrypted output - "hello" occurs nowhere else. */
    std::string raw = run_capture(
        "printf 'GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n"
        "\x81\x85\x01\x02\x03\x04igohn' | "
        "timeout 2 openssl s_client -quiet -connect 127.0.0.1:" +
        std::to_string(port) + " 2>/dev/null");
    EXPECT_NE(raw.find("HTTP/1.1 101 Switching Protocols"),
              std::string::npos)
        << raw;
    EXPECT_NE(raw.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo="),
              std::string::npos)
        << raw;
    EXPECT_NE(raw.find("hello"), std::string::npos)
        << "WS echo over TLS missing: " << raw;
}
#endif

#if UVHTTP_FEATURE_WEBSOCKET
static std::atomic<int> g_ws_error_calls{0};
static std::atomic<int> g_ws_error_code{0};

static int ws_count_error(uvhttp_ws_connection_t* ws, int code,
                          const char* msg) {
    (void)ws;
    (void)msg;
    g_ws_error_code.store(code);
    g_ws_error_calls.fetch_add(1);
    return 0;
}

static int ws_raw_connect(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool ws_read_until_header(int fd, std::string* out, int ms) {
    char buf[4096];
    for (int waited = 0; waited < ms; waited += 20) {
        struct pollfd pfd = {fd, POLLIN, 0};
        if (poll(&pfd, 1, 20) <= 0) {
            continue;
        }
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            return false;
        }
        out->append(buf, (size_t)n);
        if (out->find("\r\n\r\n") != std::string::npos) {
            return true;
        }
    }
    return false;
}

/* A malformed frame after the upgrade must reach the embedder's on_error,
 * not just tear the connection down. */
TEST_F(E2EAutomatedTest, WebSocketProtocolErrorInvokesUserErrorHandler) {
    g_ws_error_calls = 0;
    g_ws_error_code = 0;
    uvhttp_ws_handler_t ws_handler = {};
    ws_handler.on_error = ws_count_error;
    ASSERT_EQ(uvhttp_server_register_ws_handler(server_->server(), "/wserr",
                                                &ws_handler),
              UVHTTP_OK);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);

    int fd = ws_raw_connect(port);
    ASSERT_GE(fd, 0);
    std::string msg =
        "GET /wserr HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    /* Masked frame with reserved opcode 0x3: a protocol error. */
    const unsigned char frame[] = {0x83, 0x81, 0x01, 0x02, 0x03, 0x04, 'A'};
    msg.append((const char*)frame, sizeof(frame));
    ASSERT_EQ(send(fd, msg.data(), msg.size(), 0), (ssize_t)msg.size());

    std::string raw;
    bool upgraded = ws_read_until_header(fd, &raw, 2000);
    EXPECT_TRUE(upgraded) << raw;
    EXPECT_NE(raw.find("101"), std::string::npos) << raw;

    for (int i = 0; i < 200 && g_ws_error_calls.load() == 0; ++i) {
        usleep(5000);
    }
    close(fd);
    EXPECT_GE(g_ws_error_calls.load(), 1)
        << "user on_error was never invoked for a protocol error";
    EXPECT_EQ(g_ws_error_code.load(), 1002);
}

/* Same error, but the frame arrives after the upgrade response: this goes
 * through the normal WebSocket read path instead of the leftover-bytes
 * branch of the HTTP parse. */
TEST_F(E2EAutomatedTest, WebSocketProtocolErrorOnReadPathInvokesUserError) {
    g_ws_error_calls = 0;
    g_ws_error_code = 0;
    uvhttp_ws_handler_t ws_handler = {};
    ws_handler.on_error = ws_count_error;
    ASSERT_EQ(uvhttp_server_register_ws_handler(server_->server(), "/wserr",
                                                &ws_handler),
              UVHTTP_OK);
    server_->set_router();
    int port = server_->start();
    ASSERT_GT(port, 0);

    int fd = ws_raw_connect(port);
    ASSERT_GE(fd, 0);
    std::string req =
        "GET /wserr HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    ASSERT_EQ(send(fd, req.data(), req.size(), 0), (ssize_t)req.size());

    std::string raw;
    ASSERT_TRUE(ws_read_until_header(fd, &raw, 2000)) << raw;
    ASSERT_NE(raw.find("101"), std::string::npos) << raw;

    const unsigned char frame[] = {0x83, 0x81, 0x01, 0x02, 0x03, 0x04, 'A'};
    ASSERT_EQ(send(fd, frame, sizeof(frame), 0), (ssize_t)sizeof(frame));

    for (int i = 0; i < 200 && g_ws_error_calls.load() == 0; ++i) {
        usleep(5000);
    }
    close(fd);
    EXPECT_GE(g_ws_error_calls.load(), 1)
        << "user on_error was never invoked on the WebSocket read path";
}
#endif

#if UVHTTP_FEATURE_TLS
/* TLS session resumption is a server-cache feature with no other observable
 * test. openssl's -reconnect reconnects with the saved session and labels
 * each attempt New/Reused, so "Reused" proves the cache served it (force
 * TLS 1.2: 1.3 resumption needs tickets, which are off by default). */
TEST_F(E2EAutomatedTest, TlsSessionIsReused) {
    server_->add_route_method("/sess", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls();
    int port = server_->start();
    ASSERT_GT(port, 0);

    std::string out = run_capture(
        "timeout 10 openssl s_client -tls1_2 -reconnect -connect 127.0.0.1:" +
        std::to_string(port) + " < /dev/null 2>/dev/null");
    EXPECT_NE(out.find("Reused"), std::string::npos) << out;
}
#endif

#if UVHTTP_FEATURE_TLS
/* Two pipelined requests in one TLS record batch: the first response's TLS
 * write is synchronous, so the library must schedule the read restart itself
 * (no uv_write completion fires). If it does not, the second request is
 * never parsed and only one response comes back. */
TEST_F(E2EAutomatedTest, TlsPipelinedRequestsBothAnswered) {
    server_->add_route_method("/p1", UVHTTP_GET, handler_hello);
    server_->add_route_method("/p2", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls();
    int port = server_->start();
    ASSERT_GT(port, 0);

    std::string out =
        run_capture("printf 'GET /p1 HTTP/1.1\\r\\nHost: x\\r\\n\\r\\n"
                    "GET /p2 HTTP/1.1\\r\\nHost: x\\r\\n\\r\\n' | "
                    "timeout 2 openssl s_client -quiet -connect 127.0.0.1:" +
                    std::to_string(port) + " 2>/dev/null");
    size_t n = 0;
    for (size_t pos = out.find("HTTP/1.1 200"); pos != std::string::npos;
         pos = out.find("HTTP/1.1 200", pos + 9)) {
        n++;
    }
    EXPECT_EQ(n, 2u) << out;
}
#endif

#if UVHTTP_FEATURE_STATIC_FILES
/* Path traversal must not escape the configured root, whatever encoding or
 * separator trick the request uses. curl is run with --path-as-is so the
 * server really receives "/../secret.txt" instead of curl's normalised path.
 * A positive control proves the static handler is serving at all. */
TEST_F(E2EAutomatedTest, StaticTraversalVariantsNeverEscapeRoot) {
    char parent_template[] = "/tmp/uvhttp_trav_XXXXXX";
    char* parent = mkdtemp(parent_template);
    ASSERT_NE(parent, nullptr);
    std::string public_dir = std::string(parent) + "/public";
    ASSERT_EQ(mkdir(public_dir.c_str(), 0755), 0);

    std::string secret = std::string(parent) + "/secret.txt";
    FILE* f = fopen(secret.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    fputs("TOP-SECRET-SENTINEL", f);
    fclose(f);

    std::string ok_file = public_dir + "/ok.txt";
    f = fopen(ok_file.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    fputs("public-body", f);
    fclose(f);

    uvhttp_static_config_t config;
    memset(&config, 0, sizeof(config));
    strncpy(config.root_directory, public_dir.c_str(),
            sizeof(config.root_directory) - 1);
    config.max_cache_size = 1024 * 1024;
    config.cache_ttl = 3600;

    uvhttp_static_context_t* static_ctx = nullptr;
    ASSERT_EQ(uvhttp_static_create(&config, &static_ctx), UVHTTP_OK);
    ASSERT_NE(static_ctx, nullptr);

    g_static_ctx_for_http_test = static_ctx;
    /* Server-level handler runs whenever no route matches, so every raw path
     * reaches the static handler. */
    ASSERT_EQ(uvhttp_server_set_handler(server_->server(),
                                        static_handler_for_http_test),
              UVHTTP_OK);
    server_->set_router();
    ASSERT_GT(server_->start(), 0);
    ASSERT_TRUE(wait_for_server(server_->url("/ok.txt")));

    auto fetch_path_as_is = [&](const std::string& path) {
        std::string cmd = "curl -s --path-as-is --connect-timeout 2 "
                          "--max-time 5 -i '" +
                          server_->url(path) + "' 2>/dev/null";
        FILE* pipe = popen(cmd.c_str(), "r");
        if (!pipe) {
            return std::string();
        }
        std::string out;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) {
            out.append(buf, n);
        }
        pclose(pipe);
        return out;
    };

    std::string good = fetch_path_as_is("/ok.txt");
    EXPECT_NE(good.find("public-body"), std::string::npos) << good;

    /* Validated with a layered mutation: disabling the URL-path traversal
     * checks AND both root-containment checks in resolve_safe_path makes
     * /../secret.txt (and /./../, //../) return the sentinel. A single-layer
     * mutation stays green by design - each layer backs the other up. */
    const char* vectors[] = {
        "/../secret.txt",    "/./../secret.txt",   "//../secret.txt",
        "/..%2fsecret.txt",  "/%2e%2e/secret.txt", "/..%252fsecret.txt",
        "/....//secret.txt", "/..\\secret.txt",
    };
    for (const char* v : vectors) {
        std::string raw = fetch_path_as_is(v);
        EXPECT_EQ(raw.find("TOP-SECRET-SENTINEL"), std::string::npos)
            << v << " escaped the root: " << raw;
    }

    server_->on_loop([&] {
        g_static_ctx_for_http_test = nullptr;
        uvhttp_static_free(static_ctx);
    });
    unlink(secret.c_str());
    unlink(ok_file.c_str());
    rmdir(public_dir.c_str());
    rmdir(parent);
}
#endif

#if UVHTTP_FEATURE_TLS
/* SNI selects a per-hostname certificate (uvhttp_tls_context_add_certificate).
 * openssl prints the negotiated certificate chain, so the subject is the
 * observable: second.example with the matching servername, localhost
 * otherwise. */
/* openssl prints the subject as "CN = name" in some versions and "CN=name"
 * in others (the chain line uses "s:...CN=name"): compare with spaces
 * removed instead of pinning one version's formatting. */
static bool cert_cn_is(const std::string& out, const std::string& cn) {
    std::string compact;
    compact.reserve(out.size());
    for (char c : out) {
        if (c != ' ') {
            compact.push_back(c);
        }
    }
    return compact.find("CN=" + cn) != std::string::npos;
}

TEST_F(E2EAutomatedTest, TlsSniSelectsCertificate) {
    server_->add_route_method("/sni", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls(/*require_client_cert=*/false, /*with_sni=*/true);
    int port = server_->start();
    ASSERT_GT(port, 0);

    const std::string base =
        "printf 'GET / HTTP/1.1\\r\\nHost: x\\r\\n\\r\\n' | "
        "timeout 2 openssl s_client -connect 127.0.0.1:" +
        std::to_string(port);
    std::string with_sni =
        run_capture(base + " -servername second.example 2>&1");
    EXPECT_TRUE(cert_cn_is(with_sni, "second.example")) << with_sni;

    /* Hostname matching is case-insensitive (strncasecmp). */
    std::string upper_sni =
        run_capture(base + " -servername SECOND.EXAMPLE 2>&1");
    EXPECT_TRUE(cert_cn_is(upper_sni, "second.example")) << upper_sni;

    /* Unknown name falls back to the default certificate instead of failing
     * the handshake or picking an arbitrary entry. */
    std::string unknown_sni =
        run_capture(base + " -servername no-such.example 2>&1");
    EXPECT_TRUE(cert_cn_is(unknown_sni, "localhost")) << unknown_sni;

    std::string without_sni = run_capture(base + " 2>&1");
    EXPECT_TRUE(cert_cn_is(without_sni, "localhost")) << without_sni;
}
#endif

#if UVHTTP_FEATURE_TLS
/* A failed key load must not destroy the working key: the next handshake
 * still succeeds. */
TEST_F(E2EAutomatedTest, FailedKeyLoadKeepsWorkingTls) {
    server_->add_route_method("/kk", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls();
    int port = server_->start();
    ASSERT_GT(port, 0);
    const std::string url = "https://127.0.0.1:" + std::to_string(port) + "/kk";

    auto get = [&] {
        return run_capture("curl -sk --connect-timeout 2 --max-time 5 "
                           "-w '%{http_code}' -o /dev/null '" +
                           url + "'");
    };
    EXPECT_EQ(get(), "200");

    server_->on_loop([&] {
        EXPECT_NE(uvhttp_tls_context_load_private_key(server_->tls_context(),
                                                      "/nonexistent.key"),
                  UVHTTP_OK);
    });

    EXPECT_EQ(get(), "200") << "a failed key load broke the live TLS context";
}
#endif

#if UVHTTP_FEATURE_TLS
/* Rejecting an empty ciphersuite list must leave the context usable. If the
 * empty list were accepted, the next handshake would have no suite. */
TEST_F(E2EAutomatedTest, EmptyCipherSuiteListRejectedKeepsHandshakeWorking) {
    server_->add_route_method("/cs", UVHTTP_GET, handler_hello);
    server_->set_router();
    server_->enable_tls();
    int port = server_->start();
    ASSERT_GT(port, 0);
    const std::string url = "https://127.0.0.1:" + std::to_string(port) + "/cs";
    auto get = [&] {
        return run_capture("curl -sk --connect-timeout 2 --max-time 5 "
                           "-w '%{http_code}' -o /dev/null '" +
                           url + "'");
    };
    EXPECT_EQ(get(), "200");

    server_->on_loop([&] {
        EXPECT_EQ(uvhttp_tls_context_set_tls13_cipher_suites(
                      server_->tls_context(), ""),
                  UVHTTP_ERROR_TLS_INVALID_PARAM);
    });

    EXPECT_EQ(get(), "200") << "rejected list must not change the context";
}
#endif
