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

#ifndef ZP_QUIC_COMPAT_SYS_TIME_H
#define ZP_QUIC_COMPAT_SYS_TIME_H
#include <sys/_timeval.h>
/* picotls' default clock (ptls_get_time); zenoh-pico sets its own. */
int zp_quic_compat_gettimeofday(struct timeval *tv, void *tz);
#define gettimeofday zp_quic_compat_gettimeofday
#endif
