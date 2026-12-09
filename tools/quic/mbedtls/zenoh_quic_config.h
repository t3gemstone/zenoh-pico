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
 * QUIC link on a hosted system.
 *
 * picotls passes SIZE_MAX as the output size to psa_aead_update() and
 * psa_aead_finish(). With the default buffer copying of Mbed TLS 3.6 this
 * becomes an allocation of SIZE_MAX bytes, so copying is turned off.
 */
#define MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS
