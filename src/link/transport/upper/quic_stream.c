//
// Copyright (c) 2026 ZettaScale Technology
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Apache License, Version 2.0
// which is available at https://www.apache.org/licenses/LICENSE-2.0.
//
// SPDX-License-Identifier: EPL-2.0 OR Apache-2.0
//
// Contributors:
//   ZettaScale Zenoh Team, <zenoh@zettascale.tech>
//

#include "zenoh-pico/config.h"

#if Z_FEATURE_LINK_QUIC == 1
// Before the zenoh-pico headers: the lwIP headers they include on some
// platforms define macros (s6_addr) that break the ngtcp2 address types.
#include <mbedtls/base64.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_picotls.h>
#include <picotls.h>
#include <picotls/mbedtls.h>
#include <psa/crypto.h>
#include <stdbool.h>
#ifdef Z_QUIC_DEBUG
#include <stdarg.h>
#include <stdio.h>
#endif
#include <stdlib.h>
#include <string.h>
#endif

#include "zenoh-pico/link/transport/quic_stream.h"

#if Z_FEATURE_LINK_QUIC == 1

#include "zenoh-pico/link/config/quic.h"
#include "zenoh-pico/link/transport/udp_unicast.h"
#include "zenoh-pico/system/common/platform.h"
#include "zenoh-pico/utils/config.h"
#include "zenoh-pico/utils/logging.h"
#include "zenoh-pico/utils/pointers.h"

/* ---- Tunables ---------------------------------------------------------------- */

// Stream receive buffer. It is also the flow control window given to the
// peer, so it bounds the throughput to Z_QUIC_RX_BUF_SIZE per round trip.
#ifndef Z_QUIC_RX_BUF_SIZE
#define Z_QUIC_RX_BUF_SIZE (64U * 1024U)
#endif
// Stream send buffer. Written data stays here until the peer acknowledges it.
#ifndef Z_QUIC_TX_BUF_SIZE
#define Z_QUIC_TX_BUF_SIZE (64U * 1024U)
#endif
// Largest UDP payload sent or accepted (transport parameter max_udp_payload_size).
#ifndef Z_QUIC_MAX_UDP_PAYLOAD
#define Z_QUIC_MAX_UDP_PAYLOAD 1452U
#endif
// UDP receive timeout: how often the timers of the connection are serviced
// while no datagram arrives.
#ifndef Z_QUIC_POLL_MS
#define Z_QUIC_POLL_MS 10U
#endif
#ifndef Z_QUIC_HANDSHAKE_TIMEOUT_MS
#define Z_QUIC_HANDSHAKE_TIMEOUT_MS 5000U
#endif

// Largest base64 encoded root CA accepted from the configuration.
#ifndef Z_QUIC_CA_BASE64_MAX_LEN
#define Z_QUIC_CA_BASE64_MAX_LEN (64U * 1024U)
#endif

// The zenoh "quic" link, single stream variant.
static const char _Z_QUIC_ALPN[] = "zenoh";

/* ---- Memory ------------------------------------------------------------------------ */

// All the QUIC state lives on the C library heap, as the memory of ngtcp2,
// picotls and Mbed TLS does. Where z_malloc() is a different allocator (the
// ti_am67a block pools), the application gives that heap its size and makes
// it thread safe.
static inline void *_z_quic_malloc(size_t size) { return malloc(size); }
static inline void _z_quic_free(void *ptr) { free(ptr); }

/* ---- Certificate verification ------------------------------------------------------ */

// Checks the server certificate chain against the configured root CA with
// mbedTLS, and the CertificateVerify signature with the server key.
typedef struct {
    ptls_verify_certificate_t super;
    mbedtls_x509_crt ca;
    bool check_name;
} _z_quic_verifier_t;

// Signature schemes accepted in CertificateVerify.
static const uint16_t _z_quic_sig_algos[] = {0x0403,  // ecdsa_secp256r1_sha256
                                             0x0503,  // ecdsa_secp384r1_sha384
                                             0x0804,  // rsa_pss_rsae_sha256
                                             0x0805,  // rsa_pss_rsae_sha384
                                             0x0806,  // rsa_pss_rsae_sha512
                                             UINT16_MAX};

static int _z_quic_verify_sign(void *verify_ctx, uint16_t algo, ptls_iovec_t data, ptls_iovec_t sign) {
    mbedtls_x509_crt *chain = (mbedtls_x509_crt *)verify_ctx;
    int ret = PTLS_ALERT_DECRYPT_ERROR;
    if (data.base == NULL) {  // called without data to release the context
        ret = 0;
        goto exit;
    }

    mbedtls_md_type_t md;
    bool is_rsa_pss = false;
    switch (algo) {
        case 0x0403:
            md = MBEDTLS_MD_SHA256;
            break;
        case 0x0503:
            md = MBEDTLS_MD_SHA384;
            break;
        case 0x0804:
            md = MBEDTLS_MD_SHA256;
            is_rsa_pss = true;
            break;
        case 0x0805:
            md = MBEDTLS_MD_SHA384;
            is_rsa_pss = true;
            break;
        case 0x0806:
            md = MBEDTLS_MD_SHA512;
            is_rsa_pss = true;
            break;
        default:
            ret = PTLS_ALERT_ILLEGAL_PARAMETER;
            goto exit;
    }
    mbedtls_pk_context *pk = &chain->pk;
    if (mbedtls_pk_can_do(pk, is_rsa_pss ? MBEDTLS_PK_RSA : MBEDTLS_PK_ECKEY) == 0) {
        ret = PTLS_ALERT_ILLEGAL_PARAMETER;
        goto exit;
    }
    const mbedtls_md_info_t *md_info = mbedtls_md_info_from_type(md);
    uint8_t hash[MBEDTLS_MD_MAX_SIZE];
    if (md_info == NULL || mbedtls_md(md_info, data.base, data.len, hash) != 0) {
        ret = PTLS_ERROR_LIBRARY;
        goto exit;
    }
    size_t hash_len = mbedtls_md_get_size(md_info);
    int rv;
    if (is_rsa_pss) {
        mbedtls_pk_rsassa_pss_options opts;
        opts.mgf1_hash_id = md;
        opts.expected_salt_len = MBEDTLS_RSA_SALT_LEN_ANY;
        rv = mbedtls_pk_verify_ext(MBEDTLS_PK_RSASSA_PSS, &opts, pk, md, hash, hash_len, sign.base, sign.len);
    } else {
        rv = mbedtls_pk_verify(pk, md, hash, hash_len, sign.base, sign.len);
    }
    ret = rv == 0 ? 0 : PTLS_ALERT_DECRYPT_ERROR;
    if (rv != 0) {
        _Z_ERROR("QUIC: bad CertificateVerify signature (-0x%04x)", (unsigned)-rv);
    }

exit:
    mbedtls_x509_crt_free(chain);
    _z_quic_free(chain);
    return ret;
}

static int _z_quic_verify_cert(ptls_verify_certificate_t *self, ptls_t *tls, const char *server_name,
                               int (**verify_sign)(void *verify_ctx, uint16_t algo, ptls_iovec_t data,
                                                   ptls_iovec_t sign),
                               void **verify_data, ptls_iovec_t *certs, size_t num_certs) {
    _ZP_UNUSED(tls);
    _z_quic_verifier_t *v = (_z_quic_verifier_t *)self;
    if (num_certs == 0U) {
        return PTLS_ALERT_CERTIFICATE_REQUIRED;
    }
    mbedtls_x509_crt *chain = (mbedtls_x509_crt *)_z_quic_malloc(sizeof(mbedtls_x509_crt));
    if (chain == NULL) {
        return PTLS_ERROR_NO_MEMORY;
    }
    mbedtls_x509_crt_init(chain);
    for (size_t i = 0; i < num_certs; i++) {
        if (mbedtls_x509_crt_parse_der(chain, certs[i].base, certs[i].len) != 0) {
            _Z_ERROR("QUIC: cannot parse the server certificate");
            mbedtls_x509_crt_free(chain);
            _z_quic_free(chain);
            return PTLS_ALERT_BAD_CERTIFICATE;
        }
    }
    uint32_t flags = 0;
    const char *cn = v->check_name ? server_name : NULL;
    int rv = mbedtls_x509_crt_verify(chain, &v->ca, NULL, cn, &flags, NULL, NULL);
    if (rv != 0) {
        char info[160];
        int n = mbedtls_x509_crt_verify_info(info, sizeof(info), "", flags);
        if (n > 0 && info[n - 1] == '\n') {
            info[n - 1] = '\0';
        }
        _Z_ERROR("QUIC: server certificate rejected: %s", n > 0 ? info : "unknown reason");
        mbedtls_x509_crt_free(chain);
        _z_quic_free(chain);
        return (flags & MBEDTLS_X509_BADCERT_NOT_TRUSTED) != 0U ? PTLS_ALERT_UNKNOWN_CA : PTLS_ALERT_BAD_CERTIFICATE;
    }
    *verify_sign = _z_quic_verify_sign;
    *verify_data = chain;
    return 0;
}

// Loads the root CA: a file name (root_ca_certificate) or the PEM or DER
// content in base64 (root_ca_certificate_base64), for targets without files.
static z_result_t _z_quic_load_ca(mbedtls_x509_crt *ca, const _z_str_intmap_t *config) {
    const char *b64 = _z_config_get(config, QUIC_CONFIG_ROOT_CA_CERTIFICATE_BASE64_KEY);
    if (b64 != NULL) {
        size_t in_len = strlen(b64);
        size_t out_len = 0;
        if (in_len > Z_QUIC_CA_BASE64_MAX_LEN) {
            _Z_ERROR("QUIC: root_ca_certificate_base64 is too long");
            return _Z_ERR_GENERIC;
        }
        (void)mbedtls_base64_decode(NULL, 0, &out_len, (const unsigned char *)b64, in_len);
        unsigned char *der = (unsigned char *)_z_quic_malloc(out_len + 1U);
        if (der == NULL) {
            return _Z_ERR_SYSTEM_OUT_OF_MEMORY;
        }
        int rv = mbedtls_base64_decode(der, out_len, &out_len, (const unsigned char *)b64, in_len);
        if (rv == 0) {
            der[out_len] = '\0';  // PEM input must include the terminating NUL
            bool is_pem = out_len > 10U && memcmp(der, "-----BEGIN", 10) == 0;
            rv = mbedtls_x509_crt_parse(ca, der, is_pem ? out_len + 1U : out_len);
        }
        _z_quic_free(der);
        if (rv != 0) {
            _Z_ERROR("QUIC: cannot load root_ca_certificate_base64 (-0x%04x)", (unsigned)-rv);
            return _Z_ERR_GENERIC;
        }
        return _Z_RES_OK;
    }
    const char *file = _z_config_get(config, QUIC_CONFIG_ROOT_CA_CERTIFICATE_KEY);
    if (file != NULL) {
#if defined(MBEDTLS_FS_IO)
        int rv = mbedtls_x509_crt_parse_file(ca, file);
        if (rv != 0) {
            _Z_ERROR("QUIC: cannot load root_ca_certificate '%s' (-0x%04x)", file, (unsigned)-rv);
            return _Z_ERR_GENERIC;
        }
        return _Z_RES_OK;
#else
        _Z_ERROR("QUIC: root_ca_certificate needs file support in mbedTLS, use root_ca_certificate_base64");
        return _Z_ERR_GENERIC;
#endif
    }
    _Z_ERROR("QUIC: a root CA is required (root_ca_certificate or root_ca_certificate_base64)");
    return _Z_ERR_GENERIC;
}

static uint64_t _z_quic_get_time_cb(ptls_get_time_t *self) {
    _ZP_UNUSED(self);
    static z_clock_t t0;
    static bool t0_set = false;
    if (!t0_set) {
        t0 = z_clock_now();
        t0_set = true;
    }
    return (uint64_t)z_clock_elapsed_ms(&t0);
}
static ptls_get_time_t _z_quic_get_time = {_z_quic_get_time_cb};

/* ---- Connection --------------------------------------------------------------- */

struct _z_quic_conn_t {
    _z_sys_net_socket_t sock;
    _z_sys_net_endpoint_t rep;

    ngtcp2_conn *conn;
    ngtcp2_crypto_conn_ref conn_ref;
    ptls_context_t tls_ctx;
    ngtcp2_crypto_picotls_ctx cptls;
    ptls_raw_extension_t tls_ext[2];
    ptls_iovec_t alpn;
    _z_quic_verifier_t verifier;
    bool verifier_init;

    // ngtcp2 needs a path. The socket is used for one peer only, so these are
    // fixed placeholders and never change.
    ngtcp2_sockaddr_in local_addr;
    ngtcp2_sockaddr_in remote_addr;

    bool rep_valid;
    bool sock_open;
    z_clock_t t0;
    int64_t stream_id;
    bool handshake_done;
    bool closed;

#if Z_FEATURE_MULTI_THREAD == 1
    _z_mutex_t mutex;
#endif

    // Send ring, indexed by stream offset. [tx_acked, tx_end) is kept for
    // retransmission, [tx_sent, tx_end) has not been passed to ngtcp2 yet.
    uint8_t *tx_buf;
    uint64_t tx_acked;
    uint64_t tx_sent;
    uint64_t tx_end;

    // Receive ring, indexed by stream offset. [rx_head, rx_tail) is unread.
    uint8_t *rx_buf;
    uint64_t rx_head;
    uint64_t rx_tail;

    uint8_t pkt[Z_QUIC_MAX_UDP_PAYLOAD];  // outgoing datagram, used under the mutex
};

#if Z_FEATURE_MULTI_THREAD == 1
#define _Z_QUIC_LOCK(q) (void)_z_mutex_lock(&(q)->mutex)
#define _Z_QUIC_UNLOCK(q) (void)_z_mutex_unlock(&(q)->mutex)
#else
#define _Z_QUIC_LOCK(q) (void)(q)
#define _Z_QUIC_UNLOCK(q) (void)(q)
#endif

static ngtcp2_tstamp _z_quic_now(_z_quic_conn_t *q) {
    // Never 0: ngtcp2 uses UINT64_MAX as "no expiry" and 0 is a valid time.
    return (ngtcp2_tstamp)z_clock_elapsed_us(&q->t0) * NGTCP2_MICROSECONDS + 1U;
}

static ngtcp2_path _z_quic_path(_z_quic_conn_t *q) {
    ngtcp2_path path;
    path.local.addr = (ngtcp2_sockaddr *)&q->local_addr;
    path.local.addrlen = sizeof(q->local_addr);
    path.remote.addr = (ngtcp2_sockaddr *)&q->remote_addr;
    path.remote.addrlen = sizeof(q->remote_addr);
    path.user_data = NULL;
    return path;
}

/* ---- ngtcp2 callbacks ----------------------------------------------------------- */

// Random bytes from the PSA generator (seeded by the Mbed TLS entropy
// sources), not z_random_fill(): stateless reset tokens and path challenges
// must not be predictable.
static void _z_quic_random(void *dest, size_t len) {
    if (psa_generate_random((uint8_t *)dest, len) != PSA_SUCCESS) {
        _Z_ERROR("QUIC: psa_generate_random failed");
        z_random_fill(dest, len);
    }
}

static void _z_quic_rand_cb(uint8_t *dest, size_t destlen, const ngtcp2_rand_ctx *rand_ctx) {
    _ZP_UNUSED(rand_ctx);
    _z_quic_random(dest, destlen);
}

static int _z_quic_new_cid_cb(ngtcp2_conn *conn, ngtcp2_cid *cid, ngtcp2_stateless_reset_token *token, size_t cidlen,
                              void *user_data) {
    _ZP_UNUSED(conn);
    _ZP_UNUSED(user_data);
    _z_quic_random(cid->data, cidlen);
    cid->datalen = cidlen;
    _z_quic_random(token->data, sizeof(token->data));
    return 0;
}

static int _z_quic_handshake_completed_cb(ngtcp2_conn *conn, void *user_data) {
    _ZP_UNUSED(conn);
    ((_z_quic_conn_t *)user_data)->handshake_done = true;
    return 0;
}

static int _z_quic_recv_stream_data_cb(ngtcp2_conn *conn, uint32_t flags, int64_t stream_id, uint64_t offset,
                                       const uint8_t *data, size_t datalen, void *user_data,
                                       void *stream_user_data) {
    _ZP_UNUSED(conn);
    _ZP_UNUSED(stream_user_data);
    _z_quic_conn_t *q = (_z_quic_conn_t *)user_data;

    if (stream_id != q->stream_id) {
        return 0;  // not ours: zenoh uses a single stream with this ALPN
    }
    if ((flags & NGTCP2_STREAM_DATA_FLAG_FIN) != 0U) {
        q->closed = true;
    }
    // ngtcp2 delivers the stream in order, and the flow control window we
    // grant never exceeds the free space of the ring.
    if (offset != q->rx_tail || (q->rx_tail - q->rx_head) + datalen > Z_QUIC_RX_BUF_SIZE) {
        _Z_ERROR("QUIC: unexpected stream data at %llu (+%u)", (unsigned long long)offset, (unsigned)datalen);
        return NGTCP2_ERR_CALLBACK_FAILURE;
    }
    size_t pos = (size_t)(q->rx_tail % Z_QUIC_RX_BUF_SIZE);
    size_t first = Z_QUIC_RX_BUF_SIZE - pos;
    if (first > datalen) {
        first = datalen;
    }
    memcpy(&q->rx_buf[pos], data, first);
    memcpy(q->rx_buf, &data[first], datalen - first);
    q->rx_tail += datalen;
    return 0;
}

static int _z_quic_acked_cb(ngtcp2_conn *conn, int64_t stream_id, uint64_t offset, uint64_t datalen, void *user_data,
                            void *stream_user_data) {
    _ZP_UNUSED(conn);
    _ZP_UNUSED(stream_user_data);
    _z_quic_conn_t *q = (_z_quic_conn_t *)user_data;
    if (stream_id == q->stream_id && offset + datalen > q->tx_acked) {
        q->tx_acked = offset + datalen;
    }
    return 0;
}

static int _z_quic_stream_close_cb(ngtcp2_conn *conn, uint32_t flags, int64_t stream_id, uint64_t app_error_code,
                                   void *user_data, void *stream_user_data) {
    _ZP_UNUSED(conn);
    _ZP_UNUSED(flags);
    _ZP_UNUSED(app_error_code);
    _ZP_UNUSED(stream_user_data);
    _z_quic_conn_t *q = (_z_quic_conn_t *)user_data;
    if (stream_id == q->stream_id) {
        q->closed = true;
    }
    return 0;
}

// -DZ_QUIC_DEBUG prints the ngtcp2 connection log on stderr (host builds).
#ifdef Z_QUIC_DEBUG
static void _z_quic_log_cb(void *user_data, const char *fmt, ...) {
    _ZP_UNUSED(user_data);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}
#endif

static ngtcp2_conn *_z_quic_get_conn(ngtcp2_crypto_conn_ref *conn_ref) {
    return ((_z_quic_conn_t *)conn_ref->user_data)->conn;
}

/* ---- Packet I/O (mutex held) ------------------------------------------------------ */

// Writes every packet ngtcp2 has to send: stream data, ACKs, retransmissions.
static void _z_quic_flush(_z_quic_conn_t *q) {
    if (q->closed) {
        return;
    }
    bool stream_blocked = false;
    for (;;) {
        ngtcp2_vec vec[2];
        size_t vcnt = 0;
        int64_t sid = -1;
        if (!stream_blocked && q->stream_id >= 0 && q->tx_sent < q->tx_end) {
            size_t pos = (size_t)(q->tx_sent % Z_QUIC_TX_BUF_SIZE);
            size_t len = (size_t)(q->tx_end - q->tx_sent);
            size_t first = Z_QUIC_TX_BUF_SIZE - pos;
            vec[0].base = &q->tx_buf[pos];
            vec[0].len = len < first ? len : first;
            vcnt = 1;
            if (len > first) {
                vec[1].base = q->tx_buf;
                vec[1].len = len - first;
                vcnt = 2;
            }
            sid = q->stream_id;
        }

        ngtcp2_path_storage ps;
        ngtcp2_path_storage_zero(&ps);
        ngtcp2_pkt_info pi;
        ngtcp2_ssize wdatalen = -1;
        ngtcp2_ssize nwrite =
            ngtcp2_conn_writev_stream(q->conn, &ps.path, &pi, q->pkt, sizeof(q->pkt), &wdatalen,
                                      NGTCP2_WRITE_STREAM_FLAG_MORE, sid, vcnt > 0 ? vec : NULL, vcnt, _z_quic_now(q));
        if (nwrite < 0) {
            if (nwrite == NGTCP2_ERR_WRITE_MORE) {
                q->tx_sent += (uint64_t)wdatalen;
                continue;
            }
            if (nwrite == NGTCP2_ERR_STREAM_DATA_BLOCKED || nwrite == NGTCP2_ERR_STREAM_SHUT_WR) {
                stream_blocked = true;
                continue;
            }
            _Z_ERROR("QUIC write failed: %s", ngtcp2_strerror((int)nwrite));
            q->closed = true;
            return;
        }
        if (wdatalen > 0) {
            q->tx_sent += (uint64_t)wdatalen;
        }
        if (nwrite == 0) {
            return;
        }
        if (_z_udp_unicast_write(q->sock, q->pkt, (size_t)nwrite, q->rep) != (size_t)nwrite) {
            // Lost datagrams are recovered by QUIC.
            _Z_DEBUG("QUIC: UDP send failed");
        }
    }
}

static void _z_quic_on_datagram(_z_quic_conn_t *q, const uint8_t *buf, size_t len) {
    if (q->closed) {
        return;
    }
    ngtcp2_path path = _z_quic_path(q);
    ngtcp2_pkt_info pi = {0};
    int rv = ngtcp2_conn_read_pkt(q->conn, &path, &pi, buf, len, _z_quic_now(q));
    if (rv != 0) {
        if (rv == NGTCP2_ERR_DRAINING) {
            _Z_INFO("QUIC connection closed by the peer");
        } else if (rv == NGTCP2_ERR_CRYPTO) {
            _Z_ERROR("QUIC handshake failed: TLS alert %u", (unsigned)ngtcp2_conn_get_tls_alert2(q->conn));
        } else {
            _Z_ERROR("QUIC read failed: %s", ngtcp2_strerror(rv));
        }
        q->closed = true;
    }
}

static void _z_quic_handle_timers(_z_quic_conn_t *q) {
    if (q->closed) {
        return;
    }
    ngtcp2_tstamp now = _z_quic_now(q);
    if (ngtcp2_conn_get_expiry2(q->conn) <= now) {
        int rv = ngtcp2_conn_handle_expiry(q->conn, now);
        if (rv != 0) {
            if (rv == NGTCP2_ERR_IDLE_CLOSE) {
                _Z_INFO("QUIC connection idle timeout");
            } else {
                _Z_ERROR("QUIC timer failed: %s", ngtcp2_strerror(rv));
            }
            q->closed = true;
        }
    }
}

// Waits up to Z_QUIC_POLL_MS for one datagram, then services the connection.
// Several tasks may call it at the same time: the socket read is done
// without the mutex.
static void _z_quic_pump(_z_quic_conn_t *q) {
    uint8_t buf[Z_QUIC_MAX_UDP_PAYLOAD + 64U];
    size_t n = _z_udp_unicast_read(q->sock, buf, sizeof(buf));
    _Z_QUIC_LOCK(q);
    if (n != SIZE_MAX && n > 0U) {
        _z_quic_on_datagram(q, buf, n);
    }
    _z_quic_handle_timers(q);
    _z_quic_flush(q);
    _Z_QUIC_UNLOCK(q);
}

/* ---- Setup ------------------------------------------------------------------------- */

// TLS context, before the connection: the root CA and the name check.
static z_result_t _z_quic_tls_ctx_init(_z_quic_conn_t *q, const _z_str_intmap_t *config) {
    mbedtls_x509_crt_init(&q->verifier.ca);
    q->verifier_init = true;
    z_result_t ret = _z_quic_load_ca(&q->verifier.ca, config);
    if (ret != _Z_RES_OK) {
        return ret;
    }
    const char *verify_name = _z_config_get(config, QUIC_CONFIG_VERIFY_NAME_ON_CONNECT_KEY);
    q->verifier.check_name = verify_name == NULL || strcmp(verify_name, "false") != 0;
    q->verifier.super.cb = _z_quic_verify_cert;
    q->verifier.super.algos = _z_quic_sig_algos;

    ptls_context_t *ctx = &q->tls_ctx;
    ctx->random_bytes = ptls_mbedtls_random_bytes;
    ctx->get_time = &_z_quic_get_time;
    ctx->key_exchanges = ptls_mbedtls_key_exchanges;
    ctx->cipher_suites = ptls_mbedtls_cipher_suites;
    ctx->verify_certificate = &q->verifier.super;
    if (ngtcp2_crypto_picotls_configure_client_context(ctx) != 0) {
        _Z_ERROR("QUIC: cannot configure the TLS context");
        return _Z_ERR_GENERIC;
    }
    return _Z_RES_OK;
}

// TLS session, once the ngtcp2 connection exists.
static z_result_t _z_quic_tls_session_init(_z_quic_conn_t *q, const char *host) {
    ngtcp2_crypto_picotls_ctx_init(&q->cptls);
    q->cptls.ptls = ptls_client_new(&q->tls_ctx);
    if (q->cptls.ptls == NULL) {
        _Z_ERROR("QUIC: cannot create the TLS session");
        return _Z_ERR_GENERIC;
    }
    *ptls_get_data_ptr(q->cptls.ptls) = &q->conn_ref;

    // Slot 0 carries the QUIC transport parameters, set by ngtcp2.
    q->tls_ext[0].type = UINT16_MAX;
    q->tls_ext[1].type = UINT16_MAX;
    q->cptls.handshake_properties.additional_extensions = q->tls_ext;
    if (ngtcp2_crypto_picotls_configure_client_session(&q->cptls, q->conn) != 0) {
        _Z_ERROR("QUIC: cannot configure the TLS session");
        return _Z_ERR_GENERIC;
    }
    q->alpn = ptls_iovec_init(_Z_QUIC_ALPN, sizeof(_Z_QUIC_ALPN) - 1U);
    q->cptls.handshake_properties.client.negotiated_protocols.list = &q->alpn;
    q->cptls.handshake_properties.client.negotiated_protocols.count = 1;

    // Also the name checked in the certificate. picotls sends no SNI for an
    // IP address.
    if (ptls_set_server_name(q->cptls.ptls, host, strlen(host)) != 0) {
        return _Z_ERR_SYSTEM_OUT_OF_MEMORY;
    }
    ngtcp2_conn_set_tls_native_handle(q->conn, &q->cptls);
    return _Z_RES_OK;
}

static z_result_t _z_quic_conn_init(_z_quic_conn_t *q) {
    ngtcp2_callbacks callbacks;
    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.client_initial = ngtcp2_crypto_client_initial_cb;
    callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
    callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
    callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
    callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
    callbacks.recv_retry = ngtcp2_crypto_recv_retry_cb;
    callbacks.update_key = ngtcp2_crypto_update_key_cb;
    callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
    callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
    callbacks.version_negotiation = ngtcp2_crypto_version_negotiation_cb;
    callbacks.get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
    callbacks.rand = _z_quic_rand_cb;
    callbacks.get_new_connection_id2 = _z_quic_new_cid_cb;
    callbacks.handshake_completed = _z_quic_handshake_completed_cb;
    callbacks.recv_stream_data = _z_quic_recv_stream_data_cb;
    callbacks.acked_stream_data_offset = _z_quic_acked_cb;
    callbacks.stream_close = _z_quic_stream_close_cb;

    ngtcp2_cid dcid, scid;
    dcid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
    _z_quic_random(dcid.data, dcid.datalen);
    scid.datalen = 8;
    _z_quic_random(scid.data, scid.datalen);

    ngtcp2_settings settings;
    ngtcp2_settings_default(&settings);
    settings.initial_ts = _z_quic_now(q);
    settings.max_tx_udp_payload_size = Z_QUIC_MAX_UDP_PAYLOAD;
#ifdef Z_QUIC_DEBUG
    settings.log_printf = _z_quic_log_cb;
#endif

    ngtcp2_transport_params params;
    ngtcp2_transport_params_default(&params);
    params.initial_max_stream_data_bidi_local = Z_QUIC_RX_BUF_SIZE;
    params.initial_max_data = Z_QUIC_RX_BUF_SIZE;
    params.initial_max_streams_bidi = 0;
    params.initial_max_streams_uni = 0;
    params.max_udp_payload_size = Z_QUIC_MAX_UDP_PAYLOAD;

    ngtcp2_path path = _z_quic_path(q);
    int rv = ngtcp2_conn_client_new(&q->conn, &dcid, &scid, &path, NGTCP2_PROTO_VER_V1, &callbacks, &settings,
                                    &params, NULL, q);
    if (rv != 0) {
        _Z_ERROR("QUIC: ngtcp2_conn_client_new: %s", ngtcp2_strerror(rv));
        return _Z_ERR_GENERIC;
    }
    return _Z_RES_OK;
}

static void _z_quic_conn_free(_z_quic_conn_t *q) {
    if (q->conn != NULL) {
        ngtcp2_conn_del(q->conn);
    }
    if (q->cptls.ptls != NULL) {
        ngtcp2_crypto_picotls_deconfigure_session(&q->cptls);
        ptls_free(q->cptls.ptls);
    }
    if (q->verifier_init) {
        mbedtls_x509_crt_free(&q->verifier.ca);
    }
    if (q->sock_open) {
        _z_udp_unicast_close(&q->sock);
    }
    if (q->rep_valid) {
        _z_udp_unicast_endpoint_clear(&q->rep);
    }
#if Z_FEATURE_MULTI_THREAD == 1
    (void)_z_mutex_drop(&q->mutex);
#endif
    _z_quic_free(q->tx_buf);
    _z_quic_free(q->rx_buf);
    _z_quic_free(q);
}

/* ---- API ---------------------------------------------------------------------------- */

z_result_t _z_quic_open(_z_quic_socket_t *sock, const char *host, const char *port, const _z_str_intmap_t *config) {
    sock->_conn = NULL;
    // Needed by the picotls mbedTLS backend; does nothing if already done.
    psa_status_t st = psa_crypto_init();
    if (st != PSA_SUCCESS) {
        // PSA_ERROR_INSUFFICIENT_ENTROPY: no entropy source, or no NV seed.
        _Z_ERROR("QUIC: psa_crypto_init failed (%d), no entropy?", (int)st);
        return _Z_ERR_GENERIC;
    }

    _z_quic_conn_t *q = (_z_quic_conn_t *)_z_quic_malloc(sizeof(_z_quic_conn_t));
    if (q == NULL) {
        return _Z_ERR_SYSTEM_OUT_OF_MEMORY;
    }
    memset(q, 0, sizeof(*q));
    q->stream_id = -1;
    q->t0 = z_clock_now();
    q->conn_ref.get_conn = _z_quic_get_conn;
    q->conn_ref.user_data = q;
    q->local_addr.sin_family = NGTCP2_AF_INET;
    q->remote_addr.sin_family = NGTCP2_AF_INET;
    q->remote_addr.sin_port = 1;
#if Z_FEATURE_MULTI_THREAD == 1
    if (_z_mutex_init(&q->mutex) != _Z_RES_OK) {
        _z_quic_free(q);
        return _Z_ERR_SYSTEM_GENERIC;
    }
#endif
    q->tx_buf = (uint8_t *)_z_quic_malloc(Z_QUIC_TX_BUF_SIZE);
    q->rx_buf = (uint8_t *)_z_quic_malloc(Z_QUIC_RX_BUF_SIZE);

    z_result_t ret = _Z_RES_OK;
    if (q->tx_buf == NULL || q->rx_buf == NULL) {
        ret = _Z_ERR_SYSTEM_OUT_OF_MEMORY;
    }
    if (ret == _Z_RES_OK) {
        ret = _z_udp_unicast_endpoint_init(&q->rep, host, port);
        q->rep_valid = ret == _Z_RES_OK;
    }
    if (ret == _Z_RES_OK) {
        ret = _z_udp_unicast_open(&q->sock, q->rep, Z_QUIC_POLL_MS);
        q->sock_open = ret == _Z_RES_OK;
    }
    if (ret == _Z_RES_OK) {
        ret = _z_quic_tls_ctx_init(q, config);
    }
    if (ret == _Z_RES_OK) {
        ret = _z_quic_conn_init(q);
    }
    if (ret == _Z_RES_OK) {
        ret = _z_quic_tls_session_init(q, host);
    }

    // Handshake, then open the zenoh stream.
    if (ret == _Z_RES_OK) {
        _Z_QUIC_LOCK(q);
        _z_quic_flush(q);
        _Z_QUIC_UNLOCK(q);
        z_clock_t start = z_clock_now();
        for (;;) {
            _z_quic_pump(q);
            _Z_QUIC_LOCK(q);
            if (q->handshake_done && q->stream_id < 0) {
                int64_t sid;
                if (ngtcp2_conn_open_bidi_stream(q->conn, &sid, NULL) == 0) {
                    q->stream_id = sid;
                }
            }
            bool ready = q->handshake_done && q->stream_id >= 0;
            bool closed = q->closed;
            _Z_QUIC_UNLOCK(q);
            if (ready) {
                break;
            }
            if (closed || z_clock_elapsed_ms(&start) > Z_QUIC_HANDSHAKE_TIMEOUT_MS) {
                _Z_ERROR("QUIC handshake with %s:%s failed", host, port);
                ret = _Z_ERR_GENERIC;
                break;
            }
        }
    }

    if (ret != _Z_RES_OK) {
        _z_quic_conn_free(q);
        return ret;
    }

    const char *alpn = ptls_get_negotiated_protocol(q->cptls.ptls);
    _Z_DEBUG("QUIC connected to %s:%s, ALPN '%s', %s", host, port, alpn != NULL ? alpn : "-",
             ptls_get_cipher(q->cptls.ptls)->name);
    sock->_conn = q;
    sock->_sock = q->sock;
    sock->_sock._quic_conn = q;  // the read task reads through a copy of this socket
    return _Z_RES_OK;
}

void _z_quic_close(_z_quic_socket_t *sock) {
    _z_quic_conn_t *q = sock->_conn;
    if (q == NULL) {
        return;
    }
    _Z_QUIC_LOCK(q);
    if (!ngtcp2_conn_in_closing_period2(q->conn) && !ngtcp2_conn_in_draining_period2(q->conn)) {
        ngtcp2_path_storage ps;
        ngtcp2_path_storage_zero(&ps);
        ngtcp2_pkt_info pi;
        ngtcp2_ccerr ccerr;
        ngtcp2_ccerr_default(&ccerr);
        ngtcp2_ssize n = ngtcp2_conn_write_connection_close(q->conn, &ps.path, &pi, q->pkt, sizeof(q->pkt), &ccerr,
                                                            _z_quic_now(q));
        if (n > 0) {
            (void)_z_udp_unicast_write(q->sock, q->pkt, (size_t)n, q->rep);
        }
    }
    q->closed = true;
    _Z_QUIC_UNLOCK(q);
    _z_quic_conn_free(q);
    sock->_conn = NULL;
}

size_t _z_quic_read(const _z_quic_socket_t *sock, uint8_t *ptr, size_t len) {
    return _z_quic_read_conn(sock->_conn, ptr, len);
}

size_t _z_quic_read_conn(_z_quic_conn_t *q, uint8_t *ptr, size_t len) {
    if (q == NULL) {
        return SIZE_MAX;
    }
    z_clock_t start = z_clock_now();
    for (;;) {
        _Z_QUIC_LOCK(q);
        size_t avail = (size_t)(q->rx_tail - q->rx_head);
        if (avail > 0U) {
            size_t n = len < avail ? len : avail;
            size_t pos = (size_t)(q->rx_head % Z_QUIC_RX_BUF_SIZE);
            size_t first = Z_QUIC_RX_BUF_SIZE - pos;
            if (first > n) {
                first = n;
            }
            memcpy(ptr, &q->rx_buf[pos], first);
            memcpy(&ptr[first], q->rx_buf, n - first);
            q->rx_head += n;
            // Give the space back to the peer.
            if (!q->closed) {
                (void)ngtcp2_conn_extend_max_stream_offset(q->conn, q->stream_id, n);
                ngtcp2_conn_extend_max_offset(q->conn, n);
                _z_quic_flush(q);
            }
            _Z_QUIC_UNLOCK(q);
            return n;
        }
        bool closed = q->closed;
        _Z_QUIC_UNLOCK(q);
        if (closed || z_clock_elapsed_ms(&start) >= Z_CONFIG_SOCKET_TIMEOUT) {
            return SIZE_MAX;
        }
        _z_quic_pump(q);
    }
}

size_t _z_quic_write_all(const _z_quic_socket_t *sock, const uint8_t *ptr, size_t len) {
    _z_quic_conn_t *q = sock->_conn;
    if (q == NULL) {
        return SIZE_MAX;
    }
    size_t done = 0;
    while (done < len) {
        _Z_QUIC_LOCK(q);
        if (q->closed) {
            _Z_QUIC_UNLOCK(q);
            return SIZE_MAX;
        }
        size_t space = Z_QUIC_TX_BUF_SIZE - (size_t)(q->tx_end - q->tx_acked);
        size_t n = len - done < space ? len - done : space;
        if (n > 0U) {
            size_t pos = (size_t)(q->tx_end % Z_QUIC_TX_BUF_SIZE);
            size_t first = Z_QUIC_TX_BUF_SIZE - pos;
            if (first > n) {
                first = n;
            }
            memcpy(&q->tx_buf[pos], &ptr[done], first);
            memcpy(q->tx_buf, &ptr[done + first], n - first);
            q->tx_end += n;
            done += n;
            _z_quic_flush(q);
        }
        _Z_QUIC_UNLOCK(q);
        if (n == 0U) {
            // Send buffer full: wait for acknowledgements.
            _z_quic_pump(q);
        }
    }
    return len;
}

#endif  // Z_FEATURE_LINK_QUIC == 1
