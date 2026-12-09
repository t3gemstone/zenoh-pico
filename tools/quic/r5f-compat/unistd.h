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

#ifndef ZP_QUIC_COMPAT_UNISTD_H
#define ZP_QUIC_COMPAT_UNISTD_H
#include <stddef.h>
/* ngtcp2 writes its "unreachable" message to stderr before abort(). */
#define STDERR_FILENO 2
long zp_quic_compat_write(int fd, const void *buf, size_t len);
#define write zp_quic_compat_write
/* POSIX, used by picotls for aligned buffers; on top of the TI memalign(). */
int posix_memalign(void **memptr, size_t alignment, size_t size);
#endif
