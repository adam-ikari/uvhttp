/*
 * UVHTTP compile-time middleware configuration example
 *
 * Shows how to configure a middleware pipeline with compile-time macros.
 *
 * Note: this example uses global variables to keep the code simple.
 * In production, prefer the libuv data pointer pattern or dependency
 * injection to manage application state.
 */

#include "uvhttp.h"
#include "uvhttp_middleware.h"
#include <cJSON.h>
#include <stdio.h>
#include <string.h>

/* ============ Middleware implementations ============ */

/* Logging middleware */
static int logging_middleware(uvhttp_request_t* req, uvhttp_response_t* resp, uvhttp_middleware_context_t* ctx) {
    (void)ctx;
    (void)resp;
    
    const char* method = uvhttp_request_get_method(req);
    const char* path = uvhttp_request_get_path(req);
    
    printf("[LOG] %s %s\n", method, path);
    
    return UVHTTP_MIDDLEWARE_CONTINUE;
}

/* Authentication middleware */
static int auth_middleware(uvhttp_request_t* req, uvhttp_response_t* resp, uvhttp_middleware_context_t* ctx) {
    (void)ctx;

    const char* auth = uvhttp_request_get_header(req, "Authorization");

    if (!auth || strcmp(auth, "Bearer secret-token") != 0) {
        // Build a JSON error response with cJSON
        cJSON* error_obj = cJSON_CreateObject();
        if (!error_obj) {



            const char* error = "{\"error\":\"Unauthorized\"}";

            uvhttp_respond_with_headers(resp, 401, (uvhttp_header_view_t[]){{"Content-Type", "application/json; charset=utf-8"}, {"WWW-Authenticate", "Bearer"}}, 2, error, strlen(error));
            return UVHTTP_MIDDLEWARE_STOP;
        }

        cJSON_AddStringToObject(error_obj, "error", "Unauthorized");
        cJSON_AddStringToObject(error_obj, "message", "Invalid authentication token");

        char* error_string = cJSON_PrintUnformatted(error_obj);
        cJSON_Delete(error_obj);

        if (!error_string) {



            const char* error = "{\"error\":\"Unauthorized\"}";

            uvhttp_respond_with_headers(resp, 401, (uvhttp_header_view_t[]){{"Content-Type", "application/json; charset=utf-8"}, {"WWW-Authenticate", "Bearer"}}, 2, error, strlen(error));
            return UVHTTP_MIDDLEWARE_STOP;
        }

        uvhttp_respond_with_headers(resp, 401, (uvhttp_header_view_t[]){{"Content-Type", "application/json; charset=utf-8"}, {"WWW-Authenticate", "Bearer"}}, 2, error_string, strlen(error_string));
        free(error_string);
        return UVHTTP_MIDDLEWARE_STOP;
    }

    return UVHTTP_MIDDLEWARE_CONTINUE;
}

/* CORS middleware */
static int cors_middleware(uvhttp_request_t* req, uvhttp_response_t* resp, uvhttp_middleware_context_t* ctx) {
    (void)ctx;
    (void)req;
    
    /* Header-only middleware: prepare the CORS headers without sending. */
    uvhttp_header_view_t cors_headers[] = {
        {"Access-Control-Allow-Origin", "*"},
        {"Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS"},
        {"Access-Control-Allow-Headers", "Content-Type, Authorization"}};
    uvhttp_response_prepare(resp, UVHTTP_STATUS_OK, cors_headers, 3, NULL, 0);
    
    return UVHTTP_MIDDLEWARE_CONTINUE;
}

/* ============ Request handlers ============ */

/* Public handler - only needs logging and CORS */
static int public_handler(uvhttp_request_t* req, uvhttp_response_t* resp) {
/* Configure the middleware pipeline at compile time */
    UVHTTP_EXECUTE_MIDDLEWARE(req, resp,
        logging_middleware,
        cors_middleware
    );

    // Build a JSON response with cJSON
    cJSON* json_obj = cJSON_CreateObject();
    if (!json_obj) {


        const char* error = "{\"error\":\"Failed to create JSON\"}";

        return uvhttp_respond(resp, 500, "application/json; charset=utf-8", error, strlen(error));
    }

    cJSON_AddStringToObject(json_obj, "message", "public access");

    char* json_string = cJSON_PrintUnformatted(json_obj);
    cJSON_Delete(json_obj);

    if (!json_string) {


        const char* error = "{\"error\":\"Failed to generate JSON\"}";

        return uvhttp_respond(resp, 500, "application/json; charset=utf-8", error, strlen(error));
    }

    int result = uvhttp_respond(resp, 200, "application/json; charset=utf-8", json_string, strlen(json_string));
    free(json_string);

    return result;
}

/* Protected handler - needs the full middleware pipeline */
static int protected_handler(uvhttp_request_t* req, uvhttp_response_t* resp) {
    /* Auth is a mandatory seam: use GUARD so this handler returns at once
     * when auth returns STOP, and business side effects such as the
     * cJSON construction below never happen. */
    UVHTTP_MIDDLEWARE_GUARD(req, resp,
        logging_middleware,
        auth_middleware,
        cors_middleware
    );

    // Build a JSON response with cJSON
    cJSON* json_obj = cJSON_CreateObject();
    if (!json_obj) {


        const char* error = "{\"error\":\"Failed to create JSON\"}";

        return uvhttp_respond(resp, 500, "application/json; charset=utf-8", error, strlen(error));
    }

    cJSON_AddStringToObject(json_obj, "message", "access granted");
    cJSON_AddStringToObject(json_obj, "data", "sensitive information");

    char* json_string = cJSON_PrintUnformatted(json_obj);
    cJSON_Delete(json_obj);

    if (!json_string) {


        const char* error = "{\"error\":\"Failed to generate JSON\"}";

        return uvhttp_respond(resp, 500, "application/json; charset=utf-8", error, strlen(error));
    }

    int result = uvhttp_respond(resp, 200, "application/json; charset=utf-8", json_string, strlen(json_string));
    free(json_string);

    return result;
}

/* ============ Main function ============ */

int main(void) {
    uv_loop_t* loop = uv_default_loop();
    uvhttp_server_t* server = NULL;
    uvhttp_router_t* router = NULL;
    
    uvhttp_error_t err;
    
/* Create the server */
    err = uvhttp_server_new(loop, &server);
    if (err != UVHTTP_OK || !server) {
        fprintf(stderr, "Failed to create server\n");
        return 1;
    }
    
/* Create the router */
    err = uvhttp_router_new(&router);
    if (err != UVHTTP_OK || !router) {
        fprintf(stderr, "Failed to create router\n");
        uvhttp_server_free(server);
        return 1;
    }
    
/* Add routes */
    uvhttp_router_add_route(router, "/public", public_handler);
    uvhttp_router_add_route(router, "/protected", protected_handler);
    
    uvhttp_server_take_router(server, router);
    uvhttp_server_listen(server, "0.0.0.0", 8082);
    
    printf("Server running at http://localhost:8082\n");
    printf("Test:\n");
    printf("  curl http://localhost:8082/public\n");
    printf("  curl http://localhost:8082/protected\n");
    printf("  curl -H 'Authorization: Bearer secret-token' http://localhost:8082/protected\n");
    
    uv_run(loop, UV_RUN_DEFAULT);
    
/* Clean up resources */
    uvhttp_server_free(server);
    
    return 0;
}