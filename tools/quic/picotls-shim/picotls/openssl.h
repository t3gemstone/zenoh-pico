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

/* Maps the picotls OpenSSL backend names used by ngtcp2_crypto_picotls to the
 * picotls mbedTLS backend, so that the unmodified ngtcp2 sources build
 * without OpenSSL. */
#ifndef ZENOH_QUIC_PICOTLS_OPENSSL_SHIM_H
#define ZENOH_QUIC_PICOTLS_OPENSSL_SHIM_H
#include <picotls/mbedtls.h>
#define ptls_openssl_aes128ecb ptls_mbedtls_aes128ecb
#define ptls_openssl_aes256ecb ptls_mbedtls_aes256ecb
#define ptls_openssl_aes128gcm ptls_mbedtls_aes128gcm
#define ptls_openssl_aes256gcm ptls_mbedtls_aes256gcm
#define ptls_openssl_chacha20 ptls_mbedtls_chacha20
#define ptls_openssl_chacha20poly1305 ptls_mbedtls_chacha20poly1305
#define ptls_openssl_random_bytes ptls_mbedtls_random_bytes
#define ptls_openssl_sha256 ptls_mbedtls_sha256
#endif
