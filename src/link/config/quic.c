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

#include "zenoh-pico/link/config/quic.h"

#if Z_FEATURE_LINK_QUIC == 1

size_t _z_quic_config_strlen(const _z_str_intmap_t *s) {
    QUIC_CONFIG_MAPPING_BUILD
    return _z_str_intmap_strlen(s, QUIC_CONFIG_ARGC, args);
}

void _z_quic_config_onto_str(char *dst, size_t dst_len, const _z_str_intmap_t *s) {
    QUIC_CONFIG_MAPPING_BUILD
    _z_str_intmap_onto_str(dst, dst_len, s, QUIC_CONFIG_ARGC, args);
}

char *_z_quic_config_to_str(const _z_str_intmap_t *s) {
    QUIC_CONFIG_MAPPING_BUILD
    return _z_str_intmap_to_str(s, QUIC_CONFIG_ARGC, args);
}

z_result_t _z_quic_config_from_strn(_z_str_intmap_t *strint, const char *s, size_t n) {
    QUIC_CONFIG_MAPPING_BUILD
    return _z_str_intmap_from_strn(strint, s, QUIC_CONFIG_ARGC, args, n);
}

z_result_t _z_quic_config_from_str(_z_str_intmap_t *strint, const char *s) {
    QUIC_CONFIG_MAPPING_BUILD
    return _z_str_intmap_from_str(strint, s, QUIC_CONFIG_ARGC, args);
}

#endif  // Z_FEATURE_LINK_QUIC == 1
