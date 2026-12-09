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

#ifndef ZP_QUIC_COMPAT_ARPA_INET_H
#define ZP_QUIC_COMPAT_ARPA_INET_H
#include <netinet/in.h>
/* IPv4 only; IPv6 strings are reported as not an address. */
int zp_quic_compat_inet_pton(int af, const char *src, void *dst);
#define inet_pton zp_quic_compat_inet_pton
#endif
