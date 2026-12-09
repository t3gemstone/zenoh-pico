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

#include <arpa/inet.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/time.h>
#include <unistd.h>

int zp_quic_compat_inet_pton(int af, const char *src, void *dst) {
    if (af != AF_INET) {
        return 0;
    }
    uint8_t out[4];
    for (int i = 0; i < 4; i++) {
        unsigned v = 0;
        int digits = 0;
        while (*src >= '0' && *src <= '9') {
            v = v * 10U + (unsigned)(*src++ - '0');
            if (++digits > 3 || v > 255U) {
                return 0;
            }
        }
        if (digits == 0 || (i < 3 && *src++ != '.')) {
            return 0;
        }
        out[i] = (uint8_t)v;
    }
    if (*src != '\0') {
        return 0;
    }
    uint8_t *d = (uint8_t *)dst;
    for (int i = 0; i < 4; i++) {
        d[i] = out[i];
    }
    return 1;
}

int zp_quic_compat_gettimeofday(struct timeval *tv, void *tz) {
    (void)tz;
    tv->tv_sec = 0;
    tv->tv_usec = 0;
    return 0;
}

long zp_quic_compat_write(int fd, const void *buf, size_t len) {
    (void)fd;
    (void)buf;
    return (long)len;
}

int posix_memalign(void **memptr, size_t alignment, size_t size) {
    void *p = memalign(alignment, size);
    if (p == NULL) {
        return 12; /* ENOMEM */
    }
    *memptr = p;
    return 0;
}
