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

#ifndef ZENOH_PICO_LINK_CONFIG_QUIC_H
#define ZENOH_PICO_LINK_CONFIG_QUIC_H

#include <stdint.h>

#include "zenoh-pico/collections/intmap.h"
#include "zenoh-pico/collections/string.h"
#include "zenoh-pico/config.h"
#include "zenoh-pico/utils/config.h"

#ifdef __cplusplus
extern "C" {
#endif

#if Z_FEATURE_LINK_QUIC == 1

// Same key names as the zenoh QUIC and TLS links.
#define QUIC_CONFIG_ARGC 3

#define QUIC_CONFIG_ROOT_CA_CERTIFICATE_KEY 0x01
#define QUIC_CONFIG_ROOT_CA_CERTIFICATE_STR "root_ca_certificate"

#define QUIC_CONFIG_VERIFY_NAME_ON_CONNECT_KEY 0x02
#define QUIC_CONFIG_VERIFY_NAME_ON_CONNECT_STR "verify_name_on_connect"

#define QUIC_CONFIG_ROOT_CA_CERTIFICATE_BASE64_KEY 0x03
#define QUIC_CONFIG_ROOT_CA_CERTIFICATE_BASE64_STR "root_ca_certificate_base64"

#define QUIC_CONFIG_MAPPING_BUILD                                    \
    _z_str_intmapping_t args[QUIC_CONFIG_ARGC];                      \
    args[0]._key = QUIC_CONFIG_ROOT_CA_CERTIFICATE_KEY;              \
    args[0]._str = (char *)QUIC_CONFIG_ROOT_CA_CERTIFICATE_STR;      \
    args[1]._key = QUIC_CONFIG_VERIFY_NAME_ON_CONNECT_KEY;           \
    args[1]._str = (char *)QUIC_CONFIG_VERIFY_NAME_ON_CONNECT_STR;    \
    args[2]._key = QUIC_CONFIG_ROOT_CA_CERTIFICATE_BASE64_KEY;       \
    args[2]._str = (char *)QUIC_CONFIG_ROOT_CA_CERTIFICATE_BASE64_STR;

size_t _z_quic_config_strlen(const _z_str_intmap_t *s);
void _z_quic_config_onto_str(char *dst, size_t dst_len, const _z_str_intmap_t *s);
char *_z_quic_config_to_str(const _z_str_intmap_t *s);
z_result_t _z_quic_config_from_str(_z_str_intmap_t *strint, const char *s);
z_result_t _z_quic_config_from_strn(_z_str_intmap_t *strint, const char *s, size_t n);

#endif  // Z_FEATURE_LINK_QUIC == 1

#ifdef __cplusplus
}
#endif

#endif /* ZENOH_PICO_LINK_CONFIG_QUIC_H */
