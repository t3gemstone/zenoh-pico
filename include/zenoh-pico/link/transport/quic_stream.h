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

#ifndef ZENOH_PICO_LINK_TRANSPORT_QUIC_STREAM_H
#define ZENOH_PICO_LINK_TRANSPORT_QUIC_STREAM_H

#include <stddef.h>
#include <stdint.h>

#include "zenoh-pico/utils/config.h"
#include "zenoh-pico/config.h"
#include "zenoh-pico/system/platform.h"

#ifdef __cplusplus
extern "C" {
#endif

#if Z_FEATURE_LINK_QUIC == 1

/*
 * A QUIC connection carrying one bidirectional stream, as the zenoh "quic"
 * link does with the "zenoh" ALPN: the client opens the stream and zenoh
 * frames are written on it exactly as on TCP.
 *
 * Built on ngtcp2 (QUIC), picotls (TLS 1.3) and Mbed TLS (crypto, X.509).
 * The UDP datagrams go through the zenoh-pico UDP unicast functions, so any
 * platform with a UDP unicast implementation can use it.
 */
typedef struct _z_quic_conn_t _z_quic_conn_t;

typedef struct {
    _z_sys_net_socket_t _sock;  // copy of the UDP socket, for _z_link_get_socket()
    _z_quic_conn_t *_conn;
} _z_quic_socket_t;

z_result_t _z_quic_open(_z_quic_socket_t *sock, const char *host, const char *port, const _z_str_intmap_t *config);
void _z_quic_close(_z_quic_socket_t *sock);
size_t _z_quic_read(const _z_quic_socket_t *sock, uint8_t *ptr, size_t len);
size_t _z_quic_read_conn(_z_quic_conn_t *conn, uint8_t *ptr, size_t len);
size_t _z_quic_write_all(const _z_quic_socket_t *sock, const uint8_t *ptr, size_t len);

#endif  // Z_FEATURE_LINK_QUIC == 1

#ifdef __cplusplus
}
#endif

#endif /* ZENOH_PICO_LINK_TRANSPORT_QUIC_STREAM_H */
