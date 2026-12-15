#ifndef UVHTTP_SERVER_INTERNAL_H
#define UVHTTP_SERVER_INTERNAL_H

/*
 * Internal server primitives shared with the connection layer.
 * Not part of the public API.
 */

#include "uvhttp_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Drop one reference taken by uvhttp_server_free. When the last one goes,
 * the server's resources and memory are released. No-op unless a
 * uvhttp_server_free is in progress. */
void uvhttp_server_release_ref(uvhttp_server_t* server);

#ifdef __cplusplus
}
#endif

#endif /* UVHTTP_SERVER_INTERNAL_H */
