/*
 * uvhttp TLS implementation using mbedtls
 */

#include "uvhttp_tls.h"

#include "uvhttp_allocator.h"
#include "uvhttp_context.h"
#include "uvhttp_platform.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* MBEDTLS_ERR_NET_CONN_RESET lives in mbedtls/net_sockets.h, but including
 * that header declares non-static mbedtls_net_send/recv prototypes that
 * clash with the static definitions below. Define the constant locally
 * (value matches mbedtls 2.x net_sockets.h). */
#ifndef MBEDTLS_ERR_NET_CONN_RESET
#    define MBEDTLS_ERR_NET_CONN_RESET (-0x0050)
#endif

/* SNI: one certificate per hostname. Exact, case-insensitive match; the
 * certificate from uvhttp_tls_context_load_cert_chain stays the default. */
#define UVHTTP_TLS_SNI_MAX 8
#define UVHTTP_TLS_SNI_HOSTNAME_MAX 256

typedef struct {
    char hostname[UVHTTP_TLS_SNI_HOSTNAME_MAX];
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    int used;
} uvhttp_tls_sni_entry_t;

struct uvhttp_tls_context {
    mbedtls_ssl_config conf;
    mbedtls_x509_crt srvcert;
    mbedtls_pk_context pkey;
    mbedtls_x509_crt cacert;
    mbedtls_x509_crl crl;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_ssl_cache_context cache;
    uvhttp_tls_sni_entry_t sni[UVHTTP_TLS_SNI_MAX];
    int is_server;
    int initialized;
    /* IANA ids for the TLS 1.3 suites the caller selected; mbedTLS keeps the
     * pointer, so this has to outlive the config. */
    int* tls13_cipher_suites;
};

/* Custom network callback — handles EINTR (retry) and maps ECONNRESET/EPIPE
 * to MBEDTLS_ERR_NET_CONN_RESET so the TLS layer sees a peer-reset rather
 * than a generic internal error. */
static int mbedtls_net_send(void* ctx, const unsigned char* buf, size_t len) {
    int fd = *(int*)ctx;
    for (;;) {
        int ret = send(fd, buf, len, 0);
        if (ret >= 0) {
            return ret;
        }
        if (errno == EINTR) {
            continue; /* signal interrupted — retry */
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        if (errno == ECONNRESET || errno == EPIPE) {
            return MBEDTLS_ERR_NET_CONN_RESET;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
}

static int mbedtls_net_recv(void* ctx, unsigned char* buf, size_t len) {
    int fd = *(int*)ctx;
    for (;;) {
        int ret = recv(fd, buf, len, 0);
        if (ret >= 0) {
            return ret;
        }
        if (errno == EINTR) {
            continue; /* signal interrupted — retry */
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        if (errno == ECONNRESET || errno == EPIPE) {
            return MBEDTLS_ERR_NET_CONN_RESET;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
}

// TLS module lock management
uvhttp_error_t uvhttp_tls_init(uvhttp_context_t* context) {
    /* v2.0.0: force require context, no longer support NULL */
    if (!context) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    /* if TLS resources in context not initialized, initialize first */
    if (!context->tls_initialized) {
        if (uvhttp_context_init_tls(context) != 0) {
            return UVHTTP_ERROR_TLS_INIT;
        }
    }

    if (context->tls_initialized) {
        return UVHTTP_OK;
    }

    /* allocate and initialize entropy context */
    mbedtls_entropy_init((mbedtls_entropy_context*)context->tls_entropy);

    /* allocate and initialize DRBG context */
    mbedtls_ctr_drbg_init((mbedtls_ctr_drbg_context*)context->tls_drbg);

    /* use custom entropy source to initialize DRBG */
    int ret = mbedtls_ctr_drbg_seed(
        (mbedtls_ctr_drbg_context*)context->tls_drbg, mbedtls_entropy_func,
        (mbedtls_entropy_context*)context->tls_entropy,
        (const unsigned char*)"uvhttp_tls", 11);
    if (ret != 0) {
        mbedtls_entropy_free((mbedtls_entropy_context*)context->tls_entropy);
        mbedtls_ctr_drbg_free((mbedtls_ctr_drbg_context*)context->tls_drbg);
        return UVHTTP_ERROR_TLS_INIT;
    }

    context->tls_initialized = 1;
    return UVHTTP_OK;
}

void uvhttp_tls_cleanup(uvhttp_context_t* context) {
    if (!context || !context->tls_initialized) {
        return;
    }

    /* release entropy and DRBG context */
    mbedtls_entropy_free((mbedtls_entropy_context*)context->tls_entropy);
    mbedtls_ctr_drbg_free((mbedtls_ctr_drbg_context*)context->tls_drbg);

    context->tls_initialized = 0;
}

// TLScontextmanage
/* mbedtls SNI callback: switch to the certificate registered for the
 * requested hostname, or keep the default one. */
static int tls_sni_callback(void* data, mbedtls_ssl_context* ssl,
                            const unsigned char* name, size_t name_len) {
    uvhttp_tls_context_t* ctx = (uvhttp_tls_context_t*)data;
    if (!ctx || !ssl || !name || name_len == 0 ||
        name_len >= UVHTTP_TLS_SNI_HOSTNAME_MAX) {
        return 0;
    }
    for (size_t i = 0; i < UVHTTP_TLS_SNI_MAX; ++i) {
        uvhttp_tls_sni_entry_t* e = &ctx->sni[i];
        if (e->used && strlen(e->hostname) == name_len &&
            strncasecmp(e->hostname, (const char*)name, name_len) == 0) {
            return mbedtls_ssl_set_hs_own_cert(ssl, &e->cert, &e->key);
        }
    }
    return 0; /* unknown host: default certificate */
}

uvhttp_error_t uvhttp_tls_context_new(uvhttp_tls_context_t** ctx) {
    if (!ctx) {
        return UVHTTP_ERROR_INVALID_PARAM;
    }

    *ctx = NULL;

    uvhttp_tls_context_t* c = uvhttp_calloc(1, sizeof(uvhttp_tls_context_t));
    if (!c) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    mbedtls_ssl_config_init(&c->conf);
    mbedtls_x509_crt_init(&c->srvcert);
    mbedtls_pk_init(&c->pkey);
    mbedtls_x509_crt_init(&c->cacert);
    mbedtls_ssl_cache_init(&c->cache);

    mbedtls_entropy_init(&c->entropy);
    mbedtls_ctr_drbg_init(&c->ctr_drbg);

    int ret = mbedtls_ctr_drbg_seed(&c->ctr_drbg, mbedtls_entropy_func,
                                    &c->entropy, NULL, 0);
    if (ret != 0) {
        uvhttp_tls_context_free(c);
        return UVHTTP_ERROR_TLS_INIT;
    }

    ret = mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_SERVER,
                                      MBEDTLS_SSL_TRANSPORT_STREAM,
                                      MBEDTLS_SSL_PRESET_DEFAULT);
    if (ret != 0) {
        uvhttp_tls_context_free(c);
        return UVHTTP_ERROR_TLS_CONTEXT;
    }

    mbedtls_ssl_conf_rng(&c->conf, mbedtls_ctr_drbg_random, &c->ctr_drbg);

    /* Select a per-hostname certificate when the client sends SNI. */
    mbedtls_ssl_conf_sni(&c->conf, tls_sni_callback, c);

    /* TLS session cache: re-enabled (2026-08-21)
     *
     * Thread-safety: uvhttp runs in a single-threaded libuv event loop.
     * mbedtls_ssl_cache uses an internal mutex (when MBEDTLS_THREADING_C is
     * defined), which is a no-op in single-threaded context.
     *
     * Defaults: 2048 max entries, 86400s (24h) timeout.
     * Users can override via uvhttp_tls_context_set_session_cache() and
     * uvhttp_tls_context_set_ticket_lifetime().
     */
    mbedtls_ssl_conf_session_cache(&c->conf, &c->cache, mbedtls_ssl_cache_get,
                                   mbedtls_ssl_cache_set);
    mbedtls_ssl_cache_set_max_entries(&c->cache, 2048);
    mbedtls_ssl_cache_set_timeout(&c->cache, 86400);

    c->is_server = 1;
    c->initialized = 1;

    *ctx = c;
    return UVHTTP_OK;
}

void uvhttp_tls_context_free(uvhttp_tls_context_t* ctx) {
    if (!ctx) {
        return;
    }

    mbedtls_ssl_config_free(&ctx->conf);
    mbedtls_x509_crt_free(&ctx->srvcert);
    mbedtls_pk_free(&ctx->pkey);
    mbedtls_x509_crt_free(&ctx->cacert);
    mbedtls_x509_crl_free(&ctx->crl);
    mbedtls_ssl_cache_free(&ctx->cache);
    for (size_t i = 0; i < UVHTTP_TLS_SNI_MAX; ++i) {
        if (ctx->sni[i].used) {
            mbedtls_x509_crt_free(&ctx->sni[i].cert);
            mbedtls_pk_free(&ctx->sni[i].key);
        }
    }
    mbedtls_entropy_free(&ctx->entropy);
    mbedtls_ctr_drbg_free(&ctx->ctr_drbg);
    /* The ssl config points at these ids; free them with the config. */
    uvhttp_free(ctx->tls13_cipher_suites);

    uvhttp_free(ctx);
}

// certificateconfig
uvhttp_error_t uvhttp_tls_context_load_cert_chain(uvhttp_tls_context_t* ctx,
                                                  const char* cert_file) {
    if (!ctx || !cert_file) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    int ret = mbedtls_x509_crt_parse_file(&ctx->srvcert, cert_file);
    if (ret != 0) {
        return UVHTTP_ERROR_TLS_CERT;
    }

    ret = mbedtls_ssl_conf_own_cert(&ctx->conf, &ctx->srvcert, &ctx->pkey);
    if (ret != 0) {
        return UVHTTP_ERROR_TLS_CERT;
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_context_load_private_key(uvhttp_tls_context_t* ctx,
                                                   const char* key_file) {
    if (!ctx || !key_file) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    int ret = mbedtls_pk_parse_keyfile(&ctx->pkey, key_file, NULL,
                                       mbedtls_ctr_drbg_random, &ctx->ctr_drbg);
    if (ret != 0) {
        return UVHTTP_ERROR_TLS_KEY;
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_context_add_certificate(uvhttp_tls_context_t* ctx,
                                                  const char* hostname,
                                                  const char* cert_file,
                                                  const char* key_file) {
    if (!ctx || !hostname || !cert_file || !key_file || hostname[0] == '\0' ||
        strlen(hostname) >= UVHTTP_TLS_SNI_HOSTNAME_MAX) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    /* Replacing an existing entry for the same hostname, else take a free
     * one. Nothing is released here: a failed replace must keep the old
     * certificate working. */
    int slot = -1;
    for (size_t i = 0; i < UVHTTP_TLS_SNI_MAX; ++i) {
        uvhttp_tls_sni_entry_t* e = &ctx->sni[i];
        if (e->used && strcasecmp(e->hostname, hostname) == 0) {
            slot = (int)i;
            break;
        }
        if (!e->used && slot < 0) {
            slot = (int)i;
        }
    }
    if (slot < 0) {
        return UVHTTP_ERROR_TLS_CONTEXT; /* table full */
    }

    /* Parse into temporaries first; only a fully parsed pair is installed. */
    mbedtls_x509_crt cert;
    mbedtls_pk_context key;
    mbedtls_x509_crt_init(&cert);
    mbedtls_pk_init(&key);

    int ret = mbedtls_x509_crt_parse_file(&cert, cert_file);
    if (ret == 0) {
        ret = mbedtls_pk_parse_keyfile(&key, key_file, NULL,
                                      mbedtls_ctr_drbg_random, &ctx->ctr_drbg);
    }
    if (ret != 0) {
        mbedtls_x509_crt_free(&cert);
        mbedtls_pk_free(&key);
        return UVHTTP_ERROR_TLS_CERT;
    }

    uvhttp_tls_sni_entry_t* e = &ctx->sni[slot];
    if (e->used) {
        mbedtls_x509_crt_free(&e->cert);
        mbedtls_pk_free(&e->key);
    }
    e->cert = cert; /* ownership moved; cert must not be freed here */
    e->key = key;
    snprintf(e->hostname, sizeof(e->hostname), "%s", hostname);
    e->used = 1;
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_context_load_ca_file(uvhttp_tls_context_t* ctx,
                                               const char* ca_file) {
    if (!ctx || !ca_file) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    int ret = mbedtls_x509_crt_parse_file(&ctx->cacert, ca_file);
    if (ret != 0) {
        return UVHTTP_ERROR_TLS_CA;
    }

    mbedtls_ssl_conf_ca_chain(&ctx->conf, &ctx->cacert, NULL);

    return UVHTTP_OK;
}

// mTLSconfig
uvhttp_error_t uvhttp_tls_context_enable_client_auth(uvhttp_tls_context_t* ctx,
                                                     int require_cert) {
    if (!ctx) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    if (require_cert) {
        mbedtls_ssl_conf_authmode(&ctx->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    } else {
        mbedtls_ssl_conf_authmode(&ctx->conf, MBEDTLS_SSL_VERIFY_NONE);
    }

    return UVHTTP_OK;
}

/* Not expressible on this mbedTLS: 3.6 has no chain-depth knob --
 * mbedtls_x509_crt_verify() walks the chain with its own internal budget and
 * the ssl config only takes the trust anchor (mbedtls_ssl_conf_ca_chain).
 * Accepting a depth and doing nothing would be the silent no-op this project
 * removes, so say it plainly. depth == 0 keeps the default and is a real
 * no-op by definition. */
uvhttp_error_t uvhttp_tls_context_set_verify_depth(uvhttp_tls_context_t* ctx,
                                                   int depth) {
    if (!ctx || depth < 0) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }
    if (depth == 0) {
        return UVHTTP_OK;
    }
    return UVHTTP_ERROR_NOT_SUPPORTED;
}

// TLSsafeconfig
uvhttp_error_t uvhttp_tls_context_set_cipher_suites(uvhttp_tls_context_t* ctx,
                                                    const int* cipher_suites) {
    if (!ctx || !cipher_suites) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    mbedtls_ssl_conf_ciphersuites(&ctx->conf, cipher_suites);

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_context_enable_session_tickets(
    uvhttp_tls_context_t* ctx, int enable) {
    if (!ctx) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    if (enable) {
        mbedtls_ssl_conf_session_tickets(&ctx->conf,
                                         MBEDTLS_SSL_SESSION_TICKETS_ENABLED);
    } else {
        mbedtls_ssl_conf_session_tickets(&ctx->conf,
                                         MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_context_set_session_cache(uvhttp_tls_context_t* ctx,
                                                    int max_sessions) {
    if (!ctx) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    mbedtls_ssl_cache_set_max_entries(&ctx->cache, max_sessions);

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_context_set_dh_parameters(uvhttp_tls_context_t* ctx,
                                                    const char* dh_file) {
    if (!ctx || !dh_file) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    // mbedTLS 3.x DH parameters via ECDH config
    // default use ECDHE-ECDSA and ECDHE-RSA cipher suites
    // if need custom DH parameters, need to configure ECDH groups

    // current version uses default ECDH groups (recommended)
    // if need custom DH parameters, can add following config:
    // mbedtls_ssl_conf_dh_min(ctx, MBEDTLS_DH_GROUP_SIZE);

    return UVHTTP_OK;
}

// TLSconnectionmanage
mbedtls_ssl_context* uvhttp_tls_create_ssl(uvhttp_tls_context_t* ctx) {
    if (!ctx) {
        return NULL;
    }

    mbedtls_ssl_context* ssl = uvhttp_calloc(1, sizeof(mbedtls_ssl_context));
    if (!ssl) {
        return NULL;
    }

    mbedtls_ssl_init(ssl);

    int ret = mbedtls_ssl_setup(ssl, &ctx->conf);
    if (ret != 0) {
        mbedtls_ssl_free(ssl);
        uvhttp_free(ssl);
        return NULL;
    }

    return ssl;
}

uvhttp_error_t uvhttp_tls_setup_ssl(mbedtls_ssl_context* ssl,
                                    const int* fd_storage) {
    if (!ssl || !fd_storage) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    /* mbedtls stores this pointer as the BIO context and dereferences it on
     * every send/recv. The caller owns the storage; a stack local here would
     * become a dangling pointer as soon as this function returns. */
    mbedtls_ssl_set_bio(ssl, (void*)fd_storage, mbedtls_net_send,
                        mbedtls_net_recv, NULL);

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_handshake(mbedtls_ssl_context* ssl) {
    if (!ssl) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    int ret = mbedtls_ssl_handshake(ssl);
    if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
        return UVHTTP_ERROR_TLS_WANT_READ;
    } else if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return UVHTTP_ERROR_TLS_WANT_WRITE;
    } else if (ret != 0) {
        return UVHTTP_ERROR_TLS_HANDSHAKE;
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_read(mbedtls_ssl_context* ssl, void* buf,
                               size_t len) {
    if (!ssl || !buf) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    int ret = mbedtls_ssl_read(ssl, buf, len);
    if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
        return UVHTTP_ERROR_TLS_WANT_READ;
    } else if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return UVHTTP_ERROR_TLS_WANT_WRITE;
    } else if (ret < 0) {
        return UVHTTP_ERROR_TLS_READ;
    }

    return ret;
}

uvhttp_error_t uvhttp_tls_write(mbedtls_ssl_context* ssl, const void* buf,
                                size_t len) {
    if (!ssl || !buf) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    int ret = mbedtls_ssl_write(ssl, buf, len);
    if (ret == MBEDTLS_ERR_SSL_WANT_READ) {
        return UVHTTP_ERROR_TLS_WANT_READ;
    } else if (ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return UVHTTP_ERROR_TLS_WANT_WRITE;
    } else if (ret < 0) {
        return UVHTTP_ERROR_TLS_WRITE;
    }

    return ret;
}

// certificateverify
int uvhttp_tls_verify_peer_cert(mbedtls_ssl_context* ssl) {
    if (!ssl) {
        return 0;
    }

    uint32_t flags = mbedtls_ssl_get_verify_result(ssl);
    return (flags == 0) ? 1 : 0;
}

/* Length-delimited, case-insensitive match of a certificate identifier
 * (CN or dNSName SAN) against the requested host. A left-most "*." label
 * matches exactly one host label (RFC 6125 §6.4.3). */
static int tls_name_matches(const unsigned char* presented,
                            size_t presented_len, const char* host,
                            size_t host_len) {
    if (!presented || presented_len == 0 || host_len == 0) {
        return 0;
    }
    const char* name = (const char*)presented;
    if (presented_len > 2 && name[0] == '*' && name[1] == '.') {
        const char* dot = (const char*)memchr(host, '.', host_len);
        if (!dot || dot == host) {
            return 0; /* the wildcard needs one non-empty label before '.' */
        }
        size_t suffix_len = presented_len - 1; /* skip the '*' */
        if (host_len - (size_t)(dot - host) != suffix_len) {
            return 0;
        }
        return strncasecmp(dot, name + 1, suffix_len) == 0;
    }
    return presented_len == host_len && strncasecmp(name, host, host_len) == 0;
}

int uvhttp_tls_verify_hostname(mbedtls_x509_crt* cert, const char* hostname) {
    if (!cert || !hostname || hostname[0] == '\0') {
        return 0;
    }
    size_t host_len = strlen(hostname);

    /* RFC 6125 §6.4.4: when the certificate carries dNSName SANs they are
     * authoritative; the subject CN must be ignored even if it matches.
     * The SAN buffer is length-delimited, not NUL-terminated, and non-DNS
     * SAN types (email, URI, IP) are not hostnames. */
    int has_dns_san = 0;
    for (const mbedtls_x509_sequence* san = &cert->subject_alt_names; san;
         san = san->next) {
        if (san->buf.tag != MBEDTLS_X509_SAN_DNS_NAME || !san->buf.p) {
            continue;
        }
        has_dns_san = 1;
        if (tls_name_matches(san->buf.p, san->buf.len, hostname, host_len)) {
            return 1;
        }
    }
    if (has_dns_san) {
        return 0;
    }

    /* CN fallback (OID 2.5.4.3) only when no dNSName SAN exists. */
    const unsigned char cn_oid[] = {0x55, 0x04, 0x03};
    for (const mbedtls_x509_name* name = &cert->subject; name;
         name = name->next) {
        if (name->oid.len == 3 && memcmp(name->oid.p, cn_oid, 3) == 0 &&
            tls_name_matches(name->val.p, name->val.len, hostname, host_len)) {
            return 1;
        }
    }

    return 0;
}

int uvhttp_tls_check_cert_validity(mbedtls_x509_crt* cert) {
    if (!cert) {
        return 0;
    }

    // check if certificate is not yet valid
    if (mbedtls_x509_time_is_future(&cert->valid_from)) {
        return 0;
    }

    // check if certificate has expired
    if (mbedtls_x509_time_is_past(&cert->valid_to)) {
        return 0;
    }

    return 1;
}

mbedtls_x509_crt* uvhttp_tls_get_peer_cert(mbedtls_ssl_context* ssl) {
    if (!ssl) {
        return NULL;
    }

    const mbedtls_x509_crt* cert = mbedtls_ssl_get_peer_cert(ssl);
    return (mbedtls_x509_crt*)cert;
}

int uvhttp_tls_get_cert_subject(mbedtls_x509_crt* cert, char* buf,
                                size_t buf_size) {
    if (!cert || !buf) {
        return 0;
    }

    /* A truncated DN reported as success is worse than the error: callers
     * print the result as the peer identity. */
    int ret = mbedtls_x509_dn_gets(buf, buf_size, &cert->subject);
    return ret < 0 ? 0 : ret;
}

int uvhttp_tls_get_cert_issuer(mbedtls_x509_crt* cert, char* buf,
                               size_t buf_size) {
    if (!cert || !buf) {
        return 0;
    }

    int ret = mbedtls_x509_dn_gets(buf, buf_size, &cert->issuer);
    return ret < 0 ? 0 : ret;
}

int uvhttp_tls_get_cert_serial(mbedtls_x509_crt* cert, char* buf,
                               size_t buf_size) {
    if (!cert || !buf) {
        return 0;
    }

    int ret = mbedtls_x509_serial_gets(buf, buf_size, &cert->serial);
    return ret < 0 ? 0 : ret;
}

// certificate revocation check
uvhttp_error_t uvhttp_tls_context_enable_crl_checking(uvhttp_tls_context_t* ctx,
                                                      int enable) {
    if (!ctx) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    // enable CRL check in mbedTLS 3.x version
    if (enable) {
        /* Do NOT re-init ctx->crl here: it is zeroed at context creation and
         * re-initializing after uvhttp_tls_load_crl_file would wipe the
         * parsed CRL (leaking it and silently detaching it from the verify
         * config) while authmode stays REQUIRED. */
        mbedtls_ssl_conf_authmode(&ctx->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    } else {
        /* Detach the CRL instead of disabling verification: authmode may be
         * REQUIRED because client auth (mTLS) is on, and setting it to
         * VERIFY_NONE here would silently drop certificate checking. */
        mbedtls_ssl_conf_ca_chain(&ctx->conf, &ctx->cacert, NULL);
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_load_crl_file(uvhttp_tls_context_t* ctx,
                                        const char* crl_file) {
    if (!ctx || !crl_file) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    int ret = mbedtls_x509_crl_parse_file(&ctx->crl, crl_file);
    if (ret != 0) {
        return UVHTTP_ERROR_TLS_PARSE;
    }

    // add CRL to verify config
    mbedtls_ssl_conf_ca_chain(&ctx->conf, &ctx->cacert, &ctx->crl);

    return UVHTTP_OK;
}

// TLS 1.3support
uvhttp_error_t uvhttp_tls_context_enable_tls13(uvhttp_tls_context_t* ctx,
                                               int enable) {
    if (!ctx) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    if (enable) {
        /* Offer 1.3 without dropping 1.2: raising the MINIMUM version (the
         * old behaviour) rejects every TLS 1.2-only client. */
        mbedtls_ssl_conf_max_tls_version(&ctx->conf,
                                         MBEDTLS_SSL_VERSION_TLS1_3);
    } else {
        mbedtls_ssl_conf_max_tls_version(&ctx->conf,
                                         MBEDTLS_SSL_VERSION_TLS1_2);
    }

    return UVHTTP_OK;
}

/* Takes mbedTLS ciphersuite names (`MBEDTLS_TLS1_3_...`), comma separated.
 * mbedTLS wants IANA numeric ids in a 0-terminated array it does not copy, so
 * the ids live in the context for as long as the ssl config does. */
uvhttp_error_t uvhttp_tls_context_set_tls13_cipher_suites(
    uvhttp_tls_context_t* ctx, const char* cipher_suites) {
    if (!ctx || !cipher_suites) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    const int* known = mbedtls_ssl_list_ciphersuites();
    int count = 0;
    for (const int* c = known; *c != 0; c++) {
        count++;
    }
    int* ids = uvhttp_calloc((size_t)count + 1, sizeof(int));
    if (!ids) {
        return UVHTTP_ERROR_OUT_OF_MEMORY;
    }

    int n = 0;
    const char* p = cipher_suites;
    while (*p && n < count) {
        const char* comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        while (len > 0 && (*p == ' ' || *p == '\t')) { p++; len--; }
        while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) { len--; }
        if (len > 0) {
            int found = 0;
            for (const int* c = known; *c != 0; c++) {
                const char* name = mbedtls_ssl_get_ciphersuite_name(*c);
                if (name && strlen(name) == len && strncmp(name, p, len) == 0) {
                    ids[n++] = *c;
                    found = 1;
                    break;
                }
            }
            if (!found) {
                uvhttp_free(ids);
                return UVHTTP_ERROR_TLS_INVALID_PARAM;
            }
        }
        if (!comma) break;
        p = comma + 1;
    }

    /* An empty list would install a ciphersuite array containing only the
     * terminator, disabling every suite on this context. Reject it (and keep
     * the previous list) instead of returning OK for a broken config. */
    if (n == 0) {
        uvhttp_free(ids);
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    uvhttp_free(ctx->tls13_cipher_suites);
    ctx->tls13_cipher_suites = ids;
    mbedtls_ssl_conf_ciphersuites(&ctx->conf, ids);
    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_context_enable_early_data(uvhttp_tls_context_t* ctx,
                                                    int enable) {
    if (!ctx) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    // early data (0-RTT) support in mbedTLS 3.x
    // note: early data may bring replay attack risk
    // The mbedTLS build we ship is compiled without MBEDTLS_SSL_EARLY_DATA,
    // so the API does not exist and 0-RTT cannot be offered either way.
    // Reporting OK for a setting that is never applied is the silent-no-op
    // this project removes: say it is not supported instead.
    (void)enable;

    return UVHTTP_ERROR_NOT_SUPPORTED;
}

// session ticket optimization
uvhttp_error_t uvhttp_tls_context_set_ticket_key(uvhttp_tls_context_t* ctx,
                                                 const unsigned char* key,
                                                 size_t key_len) {
    if (!ctx || !key || key_len == 0) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    // session resume in mbedTLS 3.x implemented via session cache
    // session ticket key managed internally, no need to manually set
    // use mbedtls_ssl_cache_context for session cache
    //
    // The shipped mbedTLS build owns its ticket keys, so the key passed here
    // cannot be applied. Returning OK for a setting that never takes effect
    // is the silent no-op this project removes: report not supported instead
    // (same as uvhttp_tls_context_enable_early_data).
    (void)key;
    (void)key_len;

    return UVHTTP_ERROR_NOT_SUPPORTED;
}

uvhttp_error_t uvhttp_tls_context_rotate_ticket_key(uvhttp_tls_context_t* ctx) {
    if (!ctx) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    // session ticket key rotation in mbedTLS 3.x managed internally
    // session cache will automatically process key rotation
    //
    // Nothing can be rotated from here (see set_ticket_key): say so instead
    // of reporting success.
    return UVHTTP_ERROR_NOT_SUPPORTED;
}

uvhttp_error_t uvhttp_tls_context_set_ticket_lifetime(uvhttp_tls_context_t* ctx,
                                                      int lifetime_seconds) {
    if (!ctx || lifetime_seconds <= 0) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    // set session cache timeout time
    mbedtls_ssl_cache_set_timeout(&ctx->cache, lifetime_seconds);

    return UVHTTP_OK;
}

// certificate chain verification
uvhttp_error_t uvhttp_tls_verify_cert_chain(mbedtls_ssl_context* ssl) {
    if (!ssl) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    uint32_t flags = mbedtls_ssl_get_verify_result(ssl);
    if (flags != 0) {
        return UVHTTP_ERROR_TLS_VERIFY;
    }

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_context_add_extra_chain_cert(
    uvhttp_tls_context_t* ctx, const char* cert_file) {
    if (!ctx || !cert_file) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    // parse additional certificate file
    mbedtls_x509_crt extra_cert;
    mbedtls_x509_crt_init(&extra_cert);

    int ret = mbedtls_x509_crt_parse_file(&extra_cert, cert_file);
    if (ret != 0) {
        mbedtls_x509_crt_free(&extra_cert);
        return UVHTTP_ERROR_TLS_PARSE;
    }

    // add certificate to certificate chain
    mbedtls_x509_crt* current = &ctx->srvcert;
    while (current->next != NULL) {
        current = current->next;
    }
    current->next = uvhttp_calloc(1, sizeof(mbedtls_x509_crt));
    if (!current->next) {
        mbedtls_x509_crt_free(&extra_cert);
        return UVHTTP_ERROR_TLS_MEMORY;
    }

    memcpy(current->next, &extra_cert, sizeof(mbedtls_x509_crt));

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_get_cert_chain(mbedtls_ssl_context* ssl,
                                         mbedtls_x509_crt** chain) {
    if (!ssl || !chain) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    // get peer certificate chain from SSL context
    const mbedtls_x509_crt* peer_cert = mbedtls_ssl_get_peer_cert(ssl);
    if (!peer_cert) {
        return UVHTTP_ERROR_TLS_NO_CERT;
    }

    *chain = (mbedtls_x509_crt*)peer_cert;

    return UVHTTP_OK;
}

uvhttp_error_t uvhttp_tls_get_connection_info(mbedtls_ssl_context* ssl,
                                              char* buf, size_t buf_size) {
    if (!ssl || !buf) {
        return UVHTTP_ERROR_TLS_INVALID_PARAM;
    }

    const char* ciphersuite = mbedtls_ssl_get_ciphersuite(ssl);
    const char* version = mbedtls_ssl_get_version(ssl);

    if (ciphersuite) {
        snprintf(buf, buf_size, "Version: %s, Cipher: %s", version,
                 ciphersuite);
    } else {
        snprintf(buf, buf_size, "Version: %s, Cipher: unknown", version);
    }

    return UVHTTP_OK;
}

// errorprocess
void uvhttp_tls_get_error_string(int ret, char* buf, size_t buf_size) {
    if (!buf || buf_size == 0) {
        return;
    }

    mbedtls_strerror(ret, buf, buf_size);
}

void uvhttp_tls_print_error(int ret) {
    char buf[256];
    mbedtls_strerror(ret, buf, sizeof(buf));
    UVHTTP_LOG_ERROR("TLS error: %s\n", buf);
}