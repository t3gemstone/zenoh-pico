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

#ifndef ZP_QUIC_COMPAT_NETINET_IN_H
#define ZP_QUIC_COMPAT_NETINET_IN_H
#include <stdint.h>

/* Same values as lwIP. */
#define AF_INET 2
#define AF_INET6 10

struct in_addr {
    uint32_t s_addr;
};
struct in6_addr {
    uint8_t s6_addr[16];
};
struct sockaddr_in {
    uint16_t sin_family;
    uint16_t sin_port;
    struct in_addr sin_addr;
};
struct sockaddr_in6 {
    uint16_t sin6_family;
    uint16_t sin6_port;
    uint32_t sin6_flowinfo;
    struct in6_addr sin6_addr;
    uint32_t sin6_scope_id;
};
struct sockaddr {
    uint16_t sa_family;
    char sa_data[14];
};

/* The R5F runs little endian. */
static inline uint32_t zp_quic_compat_bswap32(uint32_t v) { return __builtin_bswap32(v); }
static inline uint16_t zp_quic_compat_bswap16(uint16_t v) { return __builtin_bswap16(v); }
#define htonl(v) zp_quic_compat_bswap32(v)
#define ntohl(v) zp_quic_compat_bswap32(v)
#define htons(v) zp_quic_compat_bswap16(v)
#define ntohs(v) zp_quic_compat_bswap16(v)
#endif
