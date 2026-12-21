#if !UVHTTP_FEATURE_ROUTER_CACHE
#    include "uvhttp_response_internal.h"
#    include "uvhttp_router.h"

#    include "uvhttp_allocator.h"
#    include "uvhttp_connection.h"
#    include "uvhttp_constants.h"
#    include "uvhttp_server.h"
#    include "uvhttp_static.h"
#    include "uvhttp_utils.h"

#    include <ctype.h>
#    include <stdio.h>
#    include <stdlib.h>
#    include <string.h>

/**
 * Router system hybrid mode threshold
 *
 * When route count reaches this threshold, automatically switch from array mode
 * to Trie mode for better performance.
 *
 * Selection criteria:
 * - Array mode: O(n) lookup, suitable for few routes (low memory, fast lookup)
 * - Trie mode: O(m) lookup (m is path depth), suitable for many routes (stable
 * lookup)
 * - Threshold 100: Based on performance testing, at this count both modes have
 *                  similar performance, but Trie mode remains stable as routes
 * increase
 *
 * Performance test results (1000 lookups):
 * - 50 routes: array 0.02ms, Trie 0.03ms
 * - 100 routes: array 0.04ms, Trie 0.04ms
 * - 200 routes: array 0.08ms, Trie 0.05ms
 * - 500 routes: array 0.20ms, Trie 0.06ms
 *
 * Note: If you need to adjust this value, please re-run performance tests to
 * verify
 */
#    define HYBRID_THRESHOLD 100 /* Route count threshold to switch to Trie */

/* Optimization: fast method parsing (using prefix matching) */
uvhttp_method_t uvhttp_method_from_string(const char* method) {
    if (!method || !method[0]) {
        return UVHTTP_ANY;
    }

    /* fast prefix match */
    switch (method[0]) {
    case 'G':
        return (method[1] == 'E' && method[2] == 'T' && method[3] == '\0')
                   ? UVHTTP_GET
                   : UVHTTP_ANY;
    case 'P':
        if (method[1] == 'O') {
            return (method[2] == 'S' && method[3] == 'T' && method[4] == '\0')
                       ? UVHTTP_POST
                       : UVHTTP_ANY;
        } else if (method[1] == 'U') {
            return (method[2] == 'T' && method[3] == '\0') ? UVHTTP_PUT
                                                           : UVHTTP_ANY;
        } else if (method[1] == 'A') {
            return (method[2] == 'T' && method[3] == 'C' && method[4] == 'H' &&
                    method[5] == '\0')
                       ? UVHTTP_PATCH
                       : UVHTTP_ANY;
        }
        return UVHTTP_ANY;
    case 'D':
        return (method[1] == 'E' && method[2] == 'L' && method[3] == 'E' &&
                method[4] == 'T' && method[5] == 'E' && method[6] == '\0')
                   ? UVHTTP_DELETE
                   : UVHTTP_ANY;
    case 'H':
        return (method[1] == 'E' && method[2] == 'A' && method[3] == 'D' &&
                method[4] == '\0')
                   ? UVHTTP_HEAD
                   : UVHTTP_ANY;
    case 'O':
        return (method[1] == 'P' && method[2] == 'T' && method[3] == 'I' &&
                method[4] == 'O' && method[5] == 'N' && method[6] == 'S' &&
                method[7] == '\0')
                   ? UVHTTP_OPTIONS
                   : UVHTTP_ANY;
    default:
        return UVHTTP_ANY;
    }
}

/* optimization: method to string conversion (using direct index) */
const char* uvhttp_method_to_string(uvhttp_method_t method) {
    /* use static constant array, avoid repeated string comparison */
    static const char* method_strings[] = {
        [UVHTTP_GET] = UVHTTP_METHOD_GET,
        [UVHTTP_POST] = UVHTTP_METHOD_POST,
        [UVHTTP_PUT] = UVHTTP_METHOD_PUT,
        [UVHTTP_DELETE] = UVHTTP_METHOD_DELETE,
        [UVHTTP_HEAD] = UVHTTP_METHOD_HEAD,
        [UVHTTP_OPTIONS] = UVHTTP_METHOD_OPTIONS,
        [UVHTTP_PATCH] = UVHTTP_METHOD_PATCH,
        [UVHTTP_ANY] = "ANY"};

    if (method >= 0 &&
        method < (int)(sizeof(method_strings) / sizeof(method_strings[0]))) {
        return method_strings[method];
    }
    return "UNKNOWN";
}

// create new router node - returns index into node pool
static uint32_t create_route_node(uvhttp_router_t* router) {
    if (router->node_pool_used >= router->node_pool_size) {
        // expand node pool
        uint32_t new_size = router->node_pool_size * 2;
        uvhttp_route_node_t* new_pool = uvhttp_realloc(
            router->node_pool, new_size * sizeof(uvhttp_route_node_t));
        if (!new_pool) {
            return UINT32_MAX;
        }

        // initialize newly added nodes
        for (uint32_t i = router->node_pool_size; i < new_size; i++) {
            memset(&new_pool[i], 0, sizeof(uvhttp_route_node_t));
        }

        router->node_pool = new_pool;
        router->node_pool_size = new_size;
    }

    return router->node_pool_used++;
}

// store a parameter name on its trie node (capped to the field size)
static void set_param_name(uvhttp_route_node_t* node, const char* name) {
    size_t name_len = strlen(name);
    if (name_len > sizeof(node->param_name_data) - 1) {
        name_len = sizeof(node->param_name_data) - 1;
    }
    memcpy(node->param_name_data, name, name_len);
    node->param_name_data[name_len] = '\0';
    node->param_name_len = (uint8_t)name_len;
}

// find or create child node - returns index into node pool
//
// A node is identified by (segment text, is_param). A leaf additionally holds
// a single method+handler, so when the new route ends here and the existing
// leaf serves a different method we create a sibling instead of reusing it:
// otherwise the later registration would silently overwrite the earlier one
// (the hash-table implementation keys entries by path+method and keeps both).
//
// A static segment longer than the 32-byte inline field is stored out of
// line: segment_len is 0 and segment_data holds a pointer to a heap copy.
static const char* long_segment_text(const uvhttp_route_node_t* node) {
    const char* stored = NULL;
    memcpy(&stored, node->segment_data, sizeof(stored));
    return stored;
}

static uint32_t find_or_create_child(uvhttp_router_t* router,
                                     uint32_t parent_index, const char* segment,
                                     int is_param, int is_final,
                                     uvhttp_method_t method) {
    uvhttp_route_node_t* parent = &router->node_pool[parent_index];

    // find existing child node
    for (size_t i = 0; i < parent->child_count; i++) {
        uint32_t child_index = parent->child_indices[i];
        uvhttp_route_node_t* child = &router->node_pool[child_index];
        if (child->is_param != is_param) {
            continue;
        }
        // Same shape (param vs param) with the same method is the same route:
        // report the existing node so the caller returns ALREADY_EXISTS
        // instead of registering an ambiguous twin whose winner depends on
        // traversal order.
        if (is_param && is_final && child->handler &&
            child->method == method) {
            return child_index;
        }
        if (!child->is_param && child->segment_len == 0) {
            const char* stored = long_segment_text(child);
            if (!stored || strcmp(stored, segment) != 0) {
                continue;
            }
        } else if (strncmp(child->segment_data, segment, child->segment_len) !=
                       0 ||
                   strlen(segment) != child->segment_len) {
            continue;
        }
        // Reuse a non-leaf node, or a leaf already serving this method (the
        // caller then reports ALREADY_EXISTS). A leaf of another method gets a
        // sibling so both stay routable.
        if (is_final && child->handler && child->method != method) {
            continue;
        }
        return child_index;
    }

    // create new child node
    if (parent->child_count >= 12) {
        return UINT32_MAX;
    }

    uint32_t child_index = create_route_node(router);
    if (child_index == UINT32_MAX) {
        return UINT32_MAX;
    }

    // create_route_node may uvhttp_realloc() the node pool to grow it, which
    // can move it to a new address and free the old block. Re-fetch parent
    // here so we never dereference a dangling pointer captured above.
    parent = &router->node_pool[parent_index];

    uvhttp_route_node_t* child = &router->node_pool[child_index];
    size_t seg_len = strlen(segment);
    if (seg_len <= sizeof(child->segment_data) - 1) {
        memcpy(child->segment_data, segment, seg_len);
        child->segment_len = (uint8_t)seg_len;
    } else {
        char* copy = (char*)uvhttp_alloc(seg_len + 1);
        if (!copy) {
            return UINT32_MAX;
        }
        memcpy(copy, segment, seg_len + 1);
        memcpy(child->segment_data, &copy, sizeof(copy));
        child->segment_len = 0;
    }
    child->is_param = is_param;

    parent->child_indices[parent->child_count++] = child_index;
    return child_index;
}

// parsepathparameter
static int parse_path_params(const char* path, uvhttp_param_t* params,
                             size_t* param_count) {
    if (!path || !params || !param_count) {
        return -1;
    }

    *param_count = 0;
    char path_copy[MAX_ROUTE_PATH_LEN];
    strncpy(path_copy, path, sizeof(path_copy) - 1);
    path_copy[sizeof(path_copy) - 1] = '\0';

    char* token = strtok(path_copy, "/");
    while (token && *param_count < MAX_PARAMS) {
        // check if parameter (starts with :)
        if (token[0] == ':') {
            char* colon = strchr(token + 1, ':');
            if (colon) {
                *colon = '\0';
                strncpy(params[*param_count].name, token + 1,
                        sizeof(params[*param_count].name) - 1);
                strncpy(params[*param_count].value, colon + 1,
                        sizeof(params[*param_count].value) - 1);
                params[*param_count]
                    .name[sizeof(params[*param_count].name) - 1] = '\0';
                params[*param_count]
                    .value[sizeof(params[*param_count].value) - 1] = '\0';
                (*param_count)++;
            }
        }
        token = strtok(NULL, "/");
    }

    return 0;
}

uvhttp_error_t uvhttp_router_new(uvhttp_router_t** router) {
    if (!router) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    *router = NULL;

    uvhttp_router_t* r = uvhttp_alloc(sizeof(uvhttp_router_t));

    if (!r) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    memset(r, 0, sizeof(uvhttp_router_t));

    // initializearrayrouter
    r->array_routes = uvhttp_calloc(HYBRID_THRESHOLD, sizeof(array_route_t));

    if (!r->array_routes) {
        uvhttp_free(r);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    r->array_capacity = HYBRID_THRESHOLD;

    // initialize node pool (for Trie)
    r->node_pool_size = 64;
    r->node_pool_used = 0;
    r->node_pool =
        uvhttp_calloc(r->node_pool_size, sizeof(uvhttp_route_node_t));

    if (!r->node_pool) {
        uvhttp_free(r->array_routes);
        uvhttp_free(r);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    // create root node
    r->root_index = create_route_node(r);
    if (r->root_index == UINT32_MAX) {
        uvhttp_free(r->node_pool);
        uvhttp_free(r->array_routes);
        uvhttp_free(r);
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    r->use_trie = 0; /* default use array router */

    *router = r;
    return UVHTTP_OK;
}

void uvhttp_router_free(uvhttp_router_t* router) {
    if (router) {
        if (router->node_pool) {
            /* static segments that did not fit the inline field are heap
             * copies, marked by segment_len == 0 */
            for (uint32_t i = 0; i < router->node_pool_used; i++) {
                uvhttp_route_node_t* node = &router->node_pool[i];
                if (!node->is_param && node->segment_len == 0) {
                    char* stored = NULL;
                    memcpy(&stored, node->segment_data, sizeof(stored));
                    uvhttp_free(stored);
                }
            }
            uvhttp_free(router->node_pool);
            router->node_pool = NULL;
        }
        if (router->array_routes) {
            uvhttp_free(router->array_routes);
            router->array_routes = NULL;
        }
        if (router->static_prefix) {
            uvhttp_free(router->static_prefix);
            router->static_prefix = NULL;
        }
        if (router->wildcard_routes) {
            uvhttp_free(router->wildcard_routes);
            router->wildcard_routes = NULL;
        }
        uvhttp_free(router);
    }
}

// arrayrouteradd
static uvhttp_error_t add_array_route(uvhttp_router_t* router, const char* path,
                                      uvhttp_method_t method,
                                      uvhttp_request_handler_t handler) {
    for (size_t i = 0; i < router->array_route_count; i++) {
        if (router->array_routes[i].method == method &&
            strcmp(router->array_routes[i].path, path) == 0) {
            return UVHTTP_ERROR_ALREADY_EXISTS;
        }
    }

    if (router->array_route_count >= router->array_capacity) {
        // expand array capacity
        size_t new_capacity = router->array_capacity * 2;
        array_route_t* new_routes = uvhttp_realloc(
            router->array_routes, new_capacity * sizeof(array_route_t));
        if (!new_routes) {
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }
        router->array_routes = new_routes;
        router->array_capacity = new_capacity;
    }

    array_route_t* route = &router->array_routes[router->array_route_count];
    strncpy(route->path, path, sizeof(route->path) - 1);
    route->path[sizeof(route->path) - 1] = '\0';
    route->method = method;
    route->handler = handler;
    router->array_route_count++;
    router->route_count++;

    return UVHTTP_OK;
}

// arrayrouterfind
static uvhttp_request_handler_t find_array_route(const uvhttp_router_t* router,
                                                 const char* path,
                                                 uvhttp_method_t method) {
    for (size_t i = 0; i < router->array_route_count; i++) {
        array_route_t* route = &router->array_routes[i];
        if (route->method == method || route->method == UVHTTP_ANY) {
            if (strcmp(route->path, path) == 0) {
                return route->handler;
            }
        }
    }
    return NULL;
}

/* Wildcard (trailing '*') routes live in their own list: they have the lowest
 * route priority and must survive an array -> trie migration unchanged. */
static uvhttp_error_t add_wildcard_route(uvhttp_router_t* router,
                                         const char* path,
                                         uvhttp_method_t method,
                                         uvhttp_request_handler_t handler) {
    for (size_t i = 0; i < router->wildcard_route_count; i++) {
        if (router->wildcard_routes[i].method == method &&
            strcmp(router->wildcard_routes[i].path, path) == 0) {
            return UVHTTP_ERROR_ALREADY_EXISTS;
        }
    }

    if (router->wildcard_route_count >= router->wildcard_capacity) {
        size_t new_capacity =
            router->wildcard_capacity ? router->wildcard_capacity * 2 : 4;
        array_route_t* new_routes = uvhttp_realloc(
            router->wildcard_routes, new_capacity * sizeof(array_route_t));
        if (!new_routes) {
            return UVHTTP_ERROR_OUT_OF_MEMORY;
        }
        router->wildcard_routes = new_routes;
        router->wildcard_capacity = new_capacity;
    }

    array_route_t* route =
        &router->wildcard_routes[router->wildcard_route_count];
    strncpy(route->path, path, sizeof(route->path) - 1);
    route->path[sizeof(route->path) - 1] = '\0';
    route->method = method;
    route->handler = handler;
    router->wildcard_route_count++;
    router->route_count++;

    return UVHTTP_OK;
}

/* Longest matching prefix wins; on equal prefixes a method-specific route
 * beats UVHTTP_ANY. Returns NULL when nothing matches. */
static uvhttp_request_handler_t find_wildcard_route(
    const uvhttp_router_t* router, const char* path, uvhttp_method_t method) {
    uvhttp_request_handler_t best = NULL;
    size_t best_prefix = 0;
    int best_specific = 0;
    size_t path_len = strlen(path);

    for (size_t i = 0; i < router->wildcard_route_count; i++) {
        const array_route_t* route = &router->wildcard_routes[i];
        if (route->method != method && route->method != UVHTTP_ANY) {
            continue;
        }
        /* The stored path ends with '*'; everything before it is the prefix. */
        size_t prefix_len = strlen(route->path) - 1;
        if (prefix_len > path_len ||
            strncmp(path, route->path, prefix_len) != 0) {
            continue;
        }
        int specific = route->method != UVHTTP_ANY;
        if (!best || prefix_len > best_prefix ||
            (prefix_len == best_prefix && specific && !best_specific)) {
            best = route->handler;
            best_prefix = prefix_len;
            best_specific = specific;
        }
    }
    return best;
}

// migrate array router to Trie
static uvhttp_error_t migrate_to_trie(uvhttp_router_t* router) {
    if (UVHTTP_LIKELY(router->use_trie)) {
        return UVHTTP_OK;  // already Trie pattern
    }

    // save array router pointer, release later
    array_route_t* old_routes = router->array_routes;
    size_t old_count = router->array_route_count;

    // migrate all array routers to Trie
    for (size_t i = 0; i < old_count; i++) {
        array_route_t* route = &old_routes[i];

        // build router tree
        uint32_t current_index = router->root_index;
        char path_copy[MAX_ROUTE_PATH_LEN];
        strncpy(path_copy, route->path, sizeof(path_copy) - 1);
        path_copy[sizeof(path_copy) - 1] = '\0';

        char* token = strtok(path_copy, "/");
        while (token) {
            char* next_token = strtok(NULL, "/");
            int is_param = (token[0] == ':');
            if (is_param) {
                token++;
            }

            uint32_t child_index =
                find_or_create_child(router, current_index, token, is_param,
                                     next_token == NULL, route->method);
            if (child_index == UINT32_MAX) {
                /* Migration is all-or-nothing: leave the array routes attached
                 * and use_trie at 0. The router keeps serving every route it
                 * already had; only the route that triggered migration fails.
                 *
                 * The trie nodes built so far stay in the pool unreferenced
                 * (use_trie is 0, so no lookup reaches them); they are neither
                 * freed nor reachable, so the pool grows monotonically until a
                 * migration succeeds or the router is freed. A retry re-walks
                 * the array from the root and find_or_create_child matches by
                 * segment name, so it reuses the nodes already there (traced
                 * by reading, not by a test - the failure here is the 12-child
                 * cap, which no route removal can relieve, so the
                 * "fail then succeed" transition has no test).
                 *
                 * Freeing or detaching old_routes here would destroy every
                 * previously registered route. */
                return UVHTTP_ERROR_OUT_OF_MEMORY;
            }

            if (is_param) {
                set_param_name(&router->node_pool[child_index], token);
            }
            current_index = child_index;

            token = next_token;
        }

        // sethandler
        uvhttp_route_node_t* current = &router->node_pool[current_index];
        current->method = route->method;
        current->handler = route->handler;
    }

    // switch to Trie pattern
    router->use_trie = 1;
    router->array_routes = NULL;
    router->array_route_count = 0;
    router->array_capacity = 0;

    // release old array router memory
    uvhttp_free(old_routes);

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_router_add_route(uvhttp_router_t* router,
                                       const char* path,
                                       uvhttp_request_handler_t handler) {
    return uvhttp_router_add_route_method(router, path, UVHTTP_ANY, handler);
}

uvhttp_error_t uvhttp_router_add_route_method(
    uvhttp_router_t* router, const char* path, uvhttp_method_t method,
    uvhttp_request_handler_t handler) {
    if (!router || !path || !handler) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (strlen(path) == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    if (strlen(path) >= MAX_ROUTE_PATH_LEN) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // check if path contains query string (not allowed)
    if (strchr(path, '?') != NULL) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* Trailing '*' is the prefix wildcard. It is matched separately from
     * exact/parameter routes, so reject forms this matcher does not express
     * instead of silently registering a route that can never match. */
    const char* star = strchr(path, '*');
    if (star) {
        if (star[1] != '\0' || strchr(path, ':') != NULL) {
            return UVHTTP_ERROR_INVALID_PARAM;
        }
        return add_wildcard_route(router, path, method, handler);
    }

    // a route with more param segments than MAX_PARAMS could never report
    // them all in uvhttp_route_match_t::params - reject it up front. Same for
    // a param name or a static segment longer than the trie node stores.
    size_t param_segments = 0;
    const char* segment = path;
    while (*segment) {
        while (*segment == '/') {
            segment++;
        }
        if (!*segment) {
            break;
        }
        const char* segment_end = segment;
        while (*segment_end && *segment_end != '/') {
            segment_end++;
        }
        size_t segment_len = (size_t)(segment_end - segment);
        if (*segment == ':') {
            param_segments++;
            if (segment_len - 1 > MAX_ROUTE_PARAM_NAME_LEN) {
                return UVHTTP_ERROR_INVALID_PARAM;
            }
        }
        segment = segment_end;
    }
    if (param_segments > MAX_PARAMS) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // check if contains path parameter
    int has_params = (strchr(path, ':') != NULL);

    // if has parameter or router count exceeds threshold, use Trie
    if (has_params || router->array_route_count >= HYBRID_THRESHOLD ||
        router->use_trie) {
        if (!router->use_trie) {
            uvhttp_error_t err = migrate_to_trie(router);
            if (err != UVHTTP_OK) {
                return err;
            }
        }

        // add to Trie
        uint32_t current_index = router->root_index;
        char path_copy[MAX_ROUTE_PATH_LEN];
        strncpy(path_copy, path, sizeof(path_copy) - 1);
        path_copy[sizeof(path_copy) - 1] = '\0';

        char* token = strtok(path_copy, "/");
        const char* final_param_name = NULL;
        while (token) {
            char* next_token = strtok(NULL, "/");
            int is_param = (token[0] == ':');
            if (is_param) {
                token++;
            }

            uint32_t child_index =
                find_or_create_child(router, current_index, token, is_param,
                                     next_token == NULL, method);
            if (child_index == UINT32_MAX) {
                return UVHTTP_ERROR_OUT_OF_MEMORY;
            }
            if (is_param) {
                // the final node may be an existing route (ALREADY_EXISTS):
                // set its param name only after that check, or the rejected
                // registration would rename the live route's parameter
                if (next_token == NULL) {
                    final_param_name = token;
                } else {
                    set_param_name(&router->node_pool[child_index], token);
                }
            }
            current_index = child_index;

            token = next_token;
        }

        // sethandler
        uvhttp_route_node_t* current = &router->node_pool[current_index];
        if (current->handler && current->method == method) {
            return UVHTTP_ERROR_ALREADY_EXISTS;
        }
        if (final_param_name) {
            set_param_name(current, final_param_name);
        }
        current->method = method;
        current->handler = handler;
        router->route_count++;
    } else {
        // add to array
        return add_array_route(router, path, method, handler);
    }

    return UVHTTP_OK;
}

// match route node recursively - using indices for cache optimization
static int match_route_node(const uvhttp_router_t* router, uint32_t node_index,
                            const char** segments, size_t segment_count,
                            size_t segment_index, uvhttp_method_t method,
                            uvhttp_route_match_t* match) {
    if (node_index == UINT32_MAX || !router || !segments || !match) {
        return -1;
    }

    const uvhttp_route_node_t* node = &router->node_pool[node_index];

    // if is leaf node
    if (segment_index >= segment_count) {
        if (node->handler &&
            (node->method == UVHTTP_ANY || node->method == method)) {
            match->handler = node->handler;
            return 0;
        }
        return -1;
    }

    const char* segment = segments[segment_index];

    // find matching child node - use indices for better cache locality
    // two passes: exact (static) children before parameter children, so a
    // static segment wins over a param sibling regardless of registration
    // order (the hash-table implementation also matches exact paths first)
    for (int pass = 0; pass < 2; pass++) {
        int want_param = (pass == 1);
        for (size_t i = 0; i < node->child_count; i++) {
            uint32_t child_index = node->child_indices[i];
            const uvhttp_route_node_t* child = &router->node_pool[child_index];
            if ((int)child->is_param != want_param) {
                continue;
            }

            if (child->is_param) {
                /* bound check: match->params is a fixed MAX_PARAMS array — a
                 * route tree with more param segments than that must fail the
                 * match, not write past the end (Fix 2) */
                if (match->param_count >= MAX_PARAMS) {
                    return -1;
                }
                // parameter node, match any segment
                size_t name_len = child->param_name_len;
                size_t name_copy_len =
                    name_len < sizeof(match->params[match->param_count].name) - 1
                        ? name_len
                        : sizeof(match->params[match->param_count].name) - 1;
                memcpy(match->params[match->param_count].name,
                       child->param_name_data, name_copy_len);
                match->params[match->param_count].name[name_copy_len] = '\0';

                size_t value_len = strlen(segment);
                if (value_len >=
                    sizeof(match->params[match->param_count].value)) {
                    /* cannot report the value in full: fail instead of
                     * silently truncating it (the hash-table implementation
                     * rejects the same entry) */
                    return -1;
                }
                memcpy(match->params[match->param_count].value, segment,
                       value_len);
                match->params[match->param_count].value[value_len] = '\0';

                match->param_count++;

                int result = match_route_node(
                    router, child_index, segments, segment_count,
                    segment_index + 1, method, match);
                if (result == 0) {
                    return 0;
                }
                match->param_count--;  // backtrack
            } else {
                // exact match - long segments are stored out of line
                int segment_matches;
                if (child->segment_len == 0) {
                    const char* stored = long_segment_text(child);
                    segment_matches = stored && strcmp(stored, segment) == 0;
                } else {
                    size_t seg_len = strlen(segment);
                    segment_matches =
                        seg_len == child->segment_len &&
                        strncmp(child->segment_data, segment, seg_len) == 0;
                }
                if (segment_matches) {
                    int result = match_route_node(
                        router, child_index, segments, segment_count,
                        segment_index + 1, method, match);
                    if (result == 0) {
                        return 0;
                    }
                }
            }
        }
    }

    return -1;
}

/* static file request handler wrapper function */
static int static_file_handler_wrapper(uvhttp_request_t* request,
                                       uvhttp_response_t* response) {
    /* getconnection */
    uv_stream_t* client = request->client;
    if (!client) {
        uvhttp_response_set_status(response, 500);
        uvhttp_response_set_header(response, "Content-Type", "text/plain");
        uvhttp_response_set_body(response, "Internal Server Error", 21);
        uvhttp_response_send(response);
        return -1;
    }

    /* get connection from client */
    uvhttp_connection_t* conn =
        (uvhttp_connection_t*)uv_handle_get_data((uv_handle_t*)client);

    /* validate the connection pointer — uv_handle_get_data may return
     * uninitialized (non-NULL but invalid) data from a handle whose
     * data field was never set. Check server as a proxy for validity. */
    if (!conn || !conn->server || !conn->server->router) {
        uvhttp_response_set_status(response, 500);
        uvhttp_response_set_header(response, "Content-Type", "text/plain");
        uvhttp_response_set_body(response, "Internal Server Error", 21);
        uvhttp_response_send(response);
        return -1;
    }

    /* get router */
    uvhttp_router_t* router = conn->server->router;

    /* call static file processing function - a handler returned for
     * fallback_context must not fall through to a 404 just because
     * static_context is unset. */
    void* static_ctx = router->static_context ? router->static_context
                                              : router->fallback_context;
    if (static_ctx) {
#    ifdef UVHTTP_STATIC_FILES_ENABLED
        uvhttp_result_t result = uvhttp_static_handle_request(
            (uvhttp_static_context_t*)static_ctx, request, response);

        if (result == UVHTTP_OK) {
            return 0;
        }
#    endif
    }

    /* static file service failed, return 404 */
    uvhttp_response_set_status(response, 404);
    uvhttp_response_set_header(response, "Content-Type", "text/plain");
    uvhttp_response_set_body(response, "Not Found", 9);
    uvhttp_response_send(response);
    return -1;
}

/* The trie splits paths on '/', so strtok collapses empty segments
 * ("/a//b" and "/a/" look like "/a/b" and "/a"). The array and hash-table
 * matchers compare paths exactly, so trie mode must reject such paths too;
 * "/" (root) stays valid. */
static int path_has_empty_segment(const char* path) {
    size_t len = strlen(path);
    return (len > 1 && path[len - 1] == '/') || strstr(path, "//") != NULL;
}

/* Split a request path into segments. Unlike strtok on a fixed-size copy this
 * refuses paths longer than the HTTP layer accepts and paths with too many
 * segments, rather than silently truncating either. Returns 0 on success. */
static int split_path_segments(const char* path, char* path_copy,
                               size_t path_copy_size, const char** segments,
                               size_t max_segments, size_t* segment_count) {
    size_t len = strlen(path);
    if (len >= path_copy_size) {
        return -1;
    }
    memcpy(path_copy, path, len + 1);

    size_t count = 0;
    char* token = strtok(path_copy, "/");
    while (token) {
        if (count >= max_segments) {
            return -1;
        }
        segments[count++] = token;
        token = strtok(NULL, "/");
    }
    *segment_count = count;
    return 0;
}

static uvhttp_request_handler_t find_handler_for_method(
    const uvhttp_router_t* router, const char* path, const char* method) {
    if (UVHTTP_UNLIKELY(!router || !path || !method)) {
        return NULL;
    }

    uvhttp_method_t method_enum = uvhttp_method_from_string(method);

    // choose find method based on current pattern
    if (UVHTTP_LIKELY(router->use_trie)) {
        // Triefind
        uvhttp_route_match_t match;
        memset(&match, 0, sizeof(match));

        // first check static router (before parsing: long paths under the
        // static prefix are still served)
        if (UVHTTP_LIKELY(router->static_prefix && router->static_context)) {
            size_t prefix_len = strlen(router->static_prefix);
            if (strncmp(path, router->static_prefix, prefix_len) == 0) {
                // match static router, return static file handler
                return static_file_handler_wrapper;
            }
        }

        // parse path segments
        char path_copy[UVHTTP_MAX_PATH_SIZE];
        const char* segments[MAX_ROUTE_PATH_LEN];
        size_t segment_count = 0;
        if (split_path_segments(path, path_copy, sizeof(path_copy), segments,
                                MAX_ROUTE_PATH_LEN, &segment_count) != 0) {
            return NULL;
        }

        // matchrouter - use root index
        if (path_has_empty_segment(path)) {
            return NULL;
        }
        if (match_route_node(router, router->root_index, segments,
                             segment_count, 0, method_enum, &match) == 0) {
            return match.handler;
        }
    } else {
        // arrayfind - first check static prefix
        if (UVHTTP_LIKELY(router->static_prefix && router->static_context)) {
            size_t prefix_len = strlen(router->static_prefix);
            if (strncmp(path, router->static_prefix, prefix_len) == 0) {
                // match static router, return static file handler
                return static_file_handler_wrapper;
            }
        }

        uvhttp_request_handler_t handler =
            find_array_route(router, path, method_enum);
        if (handler) {
            return handler;
        }
    }

    /* Wildcard routes are the lowest-priority route match: below exact and
     * parameter routes, above the static fallback. */
    uvhttp_request_handler_t wildcard =
        find_wildcard_route(router, path, method_enum);
    if (wildcard) {
        return wildcard;
    }

    // if no matching router, check fallback router
    if (router->fallback_context) {
        return static_file_handler_wrapper;
    }

    return NULL;
}

static uvhttp_error_t match_for_method(const uvhttp_router_t* router,
                                       const char* path, const char* method,
                                       uvhttp_route_match_t* match) {
    if (!router || !path || !method || !match) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    memset(match, 0, sizeof(uvhttp_route_match_t));

    uvhttp_method_t method_enum = uvhttp_method_from_string(method);

    /* optimization 1: fast path - check array router (suitable for few routers)
     */
    if (!router->use_trie) {
        // first check static prefix
        if (UVHTTP_LIKELY(router->static_prefix && router->static_context)) {
            size_t prefix_len = strlen(router->static_prefix);
            if (strncmp(path, router->static_prefix, prefix_len) == 0) {
                // match static router, return static file handler
                match->handler = static_file_handler_wrapper;
                return UVHTTP_OK;
            }
        }

        uvhttp_request_handler_t handler =
            find_array_route(router, path, method_enum);
        if (handler) {
            match->handler = handler;
            return UVHTTP_OK;
        }
        uvhttp_request_handler_t wildcard =
            find_wildcard_route(router, path, method_enum);
        if (wildcard) {
            match->handler = wildcard;
            return UVHTTP_OK;
        }
        if (router->fallback_context) {
            match->handler = static_file_handler_wrapper;
            return UVHTTP_OK;
        }
        return UVHTTP_ERROR_NOT_FOUND;
    }

    /* optimization 3: Trie tree match (supports parameters) */
    /* strtok below would collapse empty segments; keep the trie as strict as
     * the array and hash-table matchers */
    if (path_has_empty_segment(path)) {
        return UVHTTP_ERROR_NOT_FOUND;
    }

    /* parse path segments */
    char path_copy[UVHTTP_MAX_PATH_SIZE];
    const char* segments[MAX_ROUTE_PATH_LEN];
    size_t segment_count = 0;
    if (split_path_segments(path, path_copy, sizeof(path_copy), segments,
                            MAX_ROUTE_PATH_LEN, &segment_count) != 0) {
        return UVHTTP_ERROR_NOT_FOUND;
    }

    if (match_route_node(router, router->root_index, segments, segment_count,
                         0, method_enum, match) == 0) {
        return UVHTTP_OK;
    }
    uvhttp_request_handler_t wildcard =
        find_wildcard_route(router, path, method_enum);
    if (wildcard) {
        match->handler = wildcard;
        return UVHTTP_OK;
    }
    if (router->fallback_context) {
        match->handler = static_file_handler_wrapper;
        return UVHTTP_OK;
    }
    return UVHTTP_ERROR_NOT_FOUND;
}

uvhttp_request_handler_t uvhttp_router_find_handler(
    const uvhttp_router_t* router, const char* path, const char* method) {
    if (!router || !path || !method) {
        return NULL;
    }
    uvhttp_request_handler_t handler =
        find_handler_for_method(router, path, method);
    /* RFC 9110 §9.1: a server that supports GET must support HEAD. An exact
     * HEAD route wins; otherwise HEAD is served by the GET route and the
     * response layer suppresses the body (head_request). */
    if (!handler && strcasecmp(method, "HEAD") == 0) {
        handler = find_handler_for_method(router, path, "GET");
    }
    return handler;
}

uvhttp_error_t uvhttp_router_match(const uvhttp_router_t* router,
                                   const char* path, const char* method,
                                   uvhttp_route_match_t* match) {
    if (!router || !path || !method || !match) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }
    uvhttp_error_t rc = match_for_method(router, path, method, match);
    /* Same GET fallback as find_handler (RFC 9110 §9.1). */
    if (rc == UVHTTP_ERROR_NOT_FOUND && strcasecmp(method, "HEAD") == 0) {
        rc = match_for_method(router, path, "GET", match);
    }
    return rc;
}

uvhttp_error_t uvhttp_parse_path_params(const char* path,
                                        uvhttp_param_t* params,
                                        size_t* param_count) {
    return parse_path_params(path, params, param_count);
}

/**
 * add static file router
 */
uvhttp_error_t uvhttp_router_add_static_route(uvhttp_router_t* router,
                                              const char* prefix_path,
                                              void* static_context) {
    if (!router || !prefix_path || !static_context) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    // release previous prefix
    if (router->static_prefix) {
        uvhttp_free(router->static_prefix);
    }

    // copy new prefix (use uvhttp_alloc to avoid mixing allocators)
    size_t prefix_len = strlen(prefix_path);
    router->static_prefix = (char*)uvhttp_alloc(prefix_len + 1);
    if (!router->static_prefix) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }
    memcpy(router->static_prefix, prefix_path, prefix_len + 1);

    router->static_context = static_context;
    router->static_handler = NULL;  // will use static file processing logic

    return UVHTTP_OK;
}

/**
 * add fallback router
 */
uvhttp_error_t uvhttp_router_add_fallback_route(uvhttp_router_t* router,
                                                void* static_context) {
    if (!router || !static_context) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    router->fallback_context = static_context;
    router->fallback_handler = NULL;  // will use static file processing logic

    return UVHTTP_OK;
}

/* binary data route — stores the data pointer in the route node's
 * static_context field (which is per-route, not per-router). Each
 * call creates a regular route with a handler that serves the data.
 * Used for embedded devices without a filesystem. */

static int binary_route_handler(uvhttp_request_t* request,
                                uvhttp_response_t* response) {
    /* the binary route metadata is stored in the router's static
     * context. Since this handler is only called for routes that
     * were registered via add_binary_route, the context is valid. */
    uvhttp_router_t* r = NULL;
    /* we need to get the router from the request. This requires
     * going through request->client->connection->server->router */
    uvhttp_connection_t* conn = (uvhttp_connection_t*)request->client->data;
    if (!conn || !conn->server || !conn->server->router) {
        return -1;
    }
    r = conn->server->router;
    if (!r->static_context)
        return -1;

    uvhttp_response_set_status(response, 200);
    uvhttp_response_set_header(response, "Content-Type", r->static_context);
    uvhttp_response_set_body(response, r->static_data, r->static_data_len);
    return uvhttp_response_send(response);
}

uvhttp_error_t uvhttp_router_add_binary_route(uvhttp_router_t* router,
                                              const char* path,
                                              const char* mime_type,
                                              const void* data,
                                              size_t data_len) {
    if (!router || !path || !mime_type || !data || data_len == 0) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    /* store the data in the router. This only supports one binary route
     * per router. For multiple binary routes, use regular handlers. */
    router->static_context = (void*)mime_type;
    router->static_data = data;
    router->static_data_len = data_len;

    return uvhttp_router_add_route(router, path, binary_route_handler);
}

#endif /* !UVHTTP_FEATURE_ROUTER_CACHE */