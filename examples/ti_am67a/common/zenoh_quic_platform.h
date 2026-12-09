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

/*
 * Firmware support for the QUIC link on the main R5F, see
 * zenoh_quic_platform.c.
 */
#ifndef ZENOH_QUIC_PLATFORM_H
#define ZENOH_QUIC_PLATFORM_H

#include <stddef.h>

/* Makes the C library heap thread safe. Call before the first QUIC session. */
void zp_quic_platform_init(void);

/* C library heap (ZENOH_QUIC_HEAP_SIZE): free now, lowest free since
 * zp_quic_platform_init(), largest free block. */
void zp_quic_heap_stats(size_t *free_now, size_t *min_free, size_t *largest);

/* Mbed TLS NV seed hooks (MBEDTLS_PLATFORM_NV_SEED_*_MACRO). */
int zp_quic_nv_seed_read(unsigned char *buf, size_t buf_len);
int zp_quic_nv_seed_write(unsigned char *buf, size_t buf_len);

#endif /* ZENOH_QUIC_PLATFORM_H */
