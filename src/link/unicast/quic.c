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

#include <stddef.h>
#include <string.h>

#include "zenoh-pico/config.h"
#include "zenoh-pico/link/endpoint.h"
#include "zenoh-pico/link/link.h"
#include "zenoh-pico/link/manager.h"
#include "zenoh-pico/link/transport/quic_stream.h"
#include "zenoh-pico/utils/config.h"
#include "zenoh-pico/utils/logging.h"

#if Z_FEATURE_LINK_QUIC == 1

uint16_t _z_get_link_mtu_quic(void) { return 65535; }

z_result_t _z_endpoint_quic_valid(_z_endpoint_t *endpoint) {
    _z_string_t quic_str = _z_string_alias_str(QUIC_SCHEMA);
    if (!_z_string_equals(&endpoint->_locator._protocol, &quic_str)) {
        return _Z_ERR_CONFIG_LOCATOR_INVALID;
    }
    char *host = _z_endpoint_parse_host(&endpoint->_locator._address);
    char *port = _z_endpoint_parse_port(&endpoint->_locator._address);
    z_result_t ret = (host != NULL && port != NULL) ? _Z_RES_OK : _Z_ERR_CONFIG_LOCATOR_INVALID;
    z_free(host);
    z_free(port);
    if (ret != _Z_RES_OK) {
        _Z_ERROR_LOG(ret);
    }
    return ret;
}

// Settings given on the locator win over the session ones (the TLS keys of
// the session configuration, shared with the tls link).
static _z_config_t _z_quic_merge_config(_z_str_intmap_t *endpoint_cfg, const _z_config_t *session_cfg) {
    _z_config_t cfg;
    if (endpoint_cfg != NULL) {
        _z_str_intmap_move(&cfg, endpoint_cfg);
    } else {
        cfg = _z_str_intmap_make();
    }
    if (session_cfg == NULL) {
        return cfg;
    }
    static const struct {
        uint8_t locator_key;
        uint8_t session_key;
    } mapping[] = {{QUIC_CONFIG_ROOT_CA_CERTIFICATE_KEY, Z_CONFIG_TLS_ROOT_CA_CERTIFICATE_KEY},
                   {QUIC_CONFIG_ROOT_CA_CERTIFICATE_BASE64_KEY, Z_CONFIG_TLS_ROOT_CA_CERTIFICATE_BASE64_KEY},
                   {QUIC_CONFIG_VERIFY_NAME_ON_CONNECT_KEY, Z_CONFIG_TLS_VERIFY_NAME_ON_CONNECT_KEY}};
    for (size_t i = 0; i < sizeof(mapping) / sizeof(mapping[0]); i++) {
        if (_z_config_get(&cfg, mapping[i].locator_key) != NULL) {
            continue;
        }
        const char *value = _z_config_get(session_cfg, mapping[i].session_key);
        if (value != NULL) {
            _zp_config_insert(&cfg, mapping[i].locator_key, value);
        }
    }
    return cfg;
}

static z_result_t _z_f_link_open_quic(_z_link_t *self) {
    char *host = _z_endpoint_parse_host(&self->_endpoint._locator._address);
    char *port = _z_endpoint_parse_port(&self->_endpoint._locator._address);
    z_result_t ret = _Z_ERR_CONFIG_LOCATOR_INVALID;
    if (host != NULL && port != NULL) {
        ret = _z_quic_open(&self->_socket._quic, host, port, &self->_endpoint._config);
    }
    z_free(host);
    z_free(port);
    return ret;
}

static z_result_t _z_f_link_listen_quic(_z_link_t *self) {
    _ZP_UNUSED(self);
    _Z_ERROR("QUIC listen is not supported: zenoh-pico connects to a QUIC router or peer");
    return _Z_ERR_GENERIC;
}

static void _z_f_link_close_quic(_z_link_t *self) { _z_quic_close(&self->_socket._quic); }

static size_t _z_f_link_write_quic(const _z_link_t *self, const uint8_t *ptr, size_t len,
                                   _z_sys_net_socket_t *socket) {
    _ZP_UNUSED(socket);
    return _z_quic_write_all(&self->_socket._quic, ptr, len);
}

static size_t _z_f_link_write_all_quic(const _z_link_t *self, const uint8_t *ptr, size_t len) {
    return _z_quic_write_all(&self->_socket._quic, ptr, len);
}

static size_t _z_f_link_read_quic(const _z_link_t *self, uint8_t *ptr, size_t len, _z_slice_t *addr) {
    _ZP_UNUSED(addr);
    return _z_quic_read(&self->_socket._quic, ptr, len);
}

static size_t _z_f_link_read_exact_quic(const _z_link_t *self, uint8_t *ptr, size_t len, _z_slice_t *addr,
                                        _z_sys_net_socket_t *socket) {
    _ZP_UNUSED(addr);
    _ZP_UNUSED(socket);
    size_t n = 0;
    while (n < len) {
        size_t rb = _z_quic_read(&self->_socket._quic, &ptr[n], len - n);
        if (rb == SIZE_MAX) {
            return SIZE_MAX;
        }
        n += rb;
    }
    return n;
}

static size_t _z_f_link_read_socket_quic(const _z_sys_net_socket_t socket, uint8_t *ptr, size_t len) {
    // The unicast read task reads through the socket of the peer, a copy of
    // the link socket that carries the connection pointer.
    return _z_quic_read_conn((_z_quic_conn_t *)socket._quic_conn, ptr, len);
}

static void _z_f_link_free_quic(_z_link_t *self) { _ZP_UNUSED(self); }

z_result_t _z_new_link_quic(_z_link_t *zl, _z_endpoint_t *endpoint, const _z_config_t *session_cfg) {
    zl->_type = _Z_LINK_TYPE_QUIC;
    zl->_cap._transport = Z_LINK_CAP_TRANSPORT_UNICAST;
    zl->_cap._flow = Z_LINK_CAP_FLOW_STREAM;
    zl->_cap._is_reliable = true;
    zl->_mtu = _z_get_link_mtu_quic();

    _z_config_t cfg = _z_quic_merge_config(&endpoint->_config, session_cfg);
    zl->_endpoint = *endpoint;
    zl->_endpoint._config = cfg;
    _z_str_intmap_clear(&endpoint->_config);
    zl->_socket._quic._conn = NULL;

    zl->_open_f = _z_f_link_open_quic;
    zl->_listen_f = _z_f_link_listen_quic;
    zl->_close_f = _z_f_link_close_quic;
    zl->_write_f = _z_f_link_write_quic;
    zl->_write_all_f = _z_f_link_write_all_quic;
    zl->_read_f = _z_f_link_read_quic;
    zl->_read_exact_f = _z_f_link_read_exact_quic;
    zl->_read_socket_f = _z_f_link_read_socket_quic;
    zl->_free_f = _z_f_link_free_quic;
    return _Z_RES_OK;
}

#endif  // Z_FEATURE_LINK_QUIC == 1
