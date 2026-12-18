/**
 * UVHTTP Simple Server Example
 *
 * This is the simplest possible HTTP server using UVHTTP.
 * It demonstrates the basic setup and routing pattern on the
 * default libuv event loop, which the application owns.
 *
 * Build:
 *   gcc -o simple_server simple_server.c -I../include -L../build/dist/lib -luvhttp -luv
 *
 * Run:
 *   export LD_LIBRARY_PATH=../build/dist/lib:$LD_LIBRARY_PATH
 *   ./simple_server [port]     (default 8080)
 *
 * Test:
 *   curl http://localhost:8080/
 *   curl http://localhost:8080/hello
 *   curl http://localhost:8080/api/data
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uvhttp.h>
#include <uv.h>

/* The CMake build defines the real version; the fallback keeps the example
 * compilable when it is copied out and built by hand. */
#ifndef UVHTTP_VERSION_STRING
#    define UVHTTP_VERSION_STRING "dev"
#endif

/**
 * Handler for the root path "/"
 */
int root_handler(uvhttp_request_t* req, uvhttp_response_t* res) {
    (void)req;
    const char* body = "Welcome to UVHTTP Simple Server!\n"
                        "Try: /hello, /api/data";
    return uvhttp_respond_with_headers(
        res, 200,
        (uvhttp_header_view_t[]){{"Content-Type", "text/plain"},
                                 {"X-Powered-By", "UVHTTP/" UVHTTP_VERSION_STRING}},
        2, body, strlen(body));
}

/**
 * Handler for the "/hello" path
 */
int hello_handler(uvhttp_request_t* req, uvhttp_response_t* res) {
    (void)req;
    const char* body = "Hello, World!";
    return uvhttp_respond(res, 200, "text/plain", body, strlen(body));
}

/**
 * Handler for the "/api/data" path (JSON response)
 */
int api_data_handler(uvhttp_request_t* req, uvhttp_response_t* res) {
    (void)req;
    const char* body =
        "{"
        "  \"message\": \"Hello from UVHTTP\","
        "  \"version\": \"" UVHTTP_VERSION_STRING "\","
        "  \"status\": \"success\""
        "}";
    return uvhttp_respond(res, 200, "application/json", body, strlen(body));
}

/**
 * Main function - server setup and event loop
 *
 * Uses the default libuv loop: the application creates, runs and closes
 * it, and uvhttp_server_free() leaves it alone.
 */
int main(int argc, char* argv[]) {
    /* 8080 is a common default, so let the port be overridden -- otherwise
     * this example cannot run on a machine where anything else holds it. */
    int port = argc > 1 ? atoi(argv[1]) : 8080;

    // The event loop belongs to the application
    uv_loop_t* loop = uv_default_loop();

    // Create UVHTTP server on that loop
    uvhttp_server_t* server = NULL;
    if (uvhttp_server_new(loop, &server) != UVHTTP_OK) {
        fprintf(stderr, "Failed to create server\n");
        return 1;
    }

    // Create router
    uvhttp_router_t* router = NULL;
    if (uvhttp_router_new(&router) != UVHTTP_OK) {
        fprintf(stderr, "Failed to create router\n");
        uvhttp_server_free(server);
        return 1;
    }

    // Attach router to server
    uvhttp_server_take_router(server, router);

    // Add routes
    uvhttp_router_add_route(router, "/", root_handler);
    uvhttp_router_add_route(router, "/hello", hello_handler);
    uvhttp_router_add_route(router, "/api/data", api_data_handler);

    // Start listening on all interfaces
    int result = uvhttp_server_listen(server, "0.0.0.0", port);
    if (result != UVHTTP_OK) {
        fprintf(stderr, "Failed to start server: %s\n", uvhttp_error_string(result));
        uvhttp_server_free(server);
        return 1;
    }

    printf("UVHTTP Simple Server\n");
    printf("====================\n");
    printf("Listening on http://0.0.0.0:%d\n", port);
    printf("\n");
    printf("Available endpoints:\n");
    printf("  GET  /           - Welcome message\n");
    printf("  GET  /hello      - Hello World\n");
    printf("  GET  /api/data   - JSON response\n");
    printf("\n");
    printf("Press Ctrl+C to stop\n");

    // Run the event loop (blocking). uvhttp_server_listen() only binds and
    // arms the listener -- it does not run the loop -- and nothing else here
    // does, so without this the server prints its banner and exits.
    uv_run(loop, UV_RUN_DEFAULT);

    // Cleanup: the server releases its own resources, not the loop
    uvhttp_server_free(server);

    return 0;
}
