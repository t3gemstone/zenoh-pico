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
 * Mbed TLS user configuration (MBEDTLS_USER_CONFIG_FILE) for the zenoh-pico
 * QUIC link on the TI AM67A main R5F (FreeRTOS, no file system, no wall
 * clock, no hardware RNG reachable from the R5F).
 */
#include "zenoh_quic_config.h"

/* No file system, no BSD sockets, no POSIX timers. */
#undef MBEDTLS_FS_IO
#undef MBEDTLS_NET_C
#undef MBEDTLS_TIMING_C
#undef MBEDTLS_PSA_ITS_FILE_C
#undef MBEDTLS_PSA_CRYPTO_STORAGE_C

/* No wall clock: the validity dates of certificates are not checked. */
#undef MBEDTLS_HAVE_TIME_DATE
#undef MBEDTLS_HAVE_TIME

/*
 * Entropy: a seed written into the firmware image by the loader at every
 * start (see examples/ti_am67a/README.md), read through the NV seed hooks
 * that the application provides.
 */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_NV_SEED
#include <stddef.h>
int zp_quic_nv_seed_read(unsigned char *buf, size_t buf_len);
int zp_quic_nv_seed_write(unsigned char *buf, size_t buf_len);
#define MBEDTLS_PLATFORM_NV_SEED_READ_MACRO zp_quic_nv_seed_read
#define MBEDTLS_PLATFORM_NV_SEED_WRITE_MACRO zp_quic_nv_seed_write

#undef MBEDTLS_SELF_TEST
