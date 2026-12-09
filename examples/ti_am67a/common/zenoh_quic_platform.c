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
 * What the QUIC link (Z_FEATURE_LINK_QUIC) needs from the firmware on the
 * main R5F:
 *
 * 1. A thread-safe C library heap. ngtcp2, picotls and Mbed TLS allocate with
 *    malloc()/free(), from several zenoh-pico tasks. The TI C library locks
 *    its heap (and stdio) through _lock()/_unlock(), which do nothing until
 *    registered; here they take a recursive FreeRTOS mutex. The heap size is
 *    the linker --heap_size (ZENOH_QUIC_HEAP_SIZE); zp_quic_heap_stats()
 *    reports its use.
 *
 * 2. Entropy for TLS. No hardware RNG is reachable from this core, so the
 *    loader writes 64 random bytes into zp_quic_seed[] of the firmware file
 *    before every start and clears them after (linux/r5start-quic.sh, see
 *    README.md). Mbed TLS reads them through its NV seed hooks, mixed with
 *    the GTC counter. An image whose seed is all zero refuses to open QUIC
 *    connections; a seed must never be reused.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <_lock.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "zenoh_quic_platform.h"

/* ---- C library heap lock -------------------------------------------------- */

/* TI RTS heap queries (walk the free list under _lock()). */
extern size_t __TI_heap_total_available(void);
extern size_t __TI_heap_largest_available(void);

/* The RTS lock is a recursive mutex, not vTaskSuspendAll(): the RTS also
 * takes it around stdio, and printf() may block on the DebugP log lock, which
 * must never happen with the scheduler suspended (the core hung there when
 * another task logged at the same time, e.g. on remoteproc shutdown).
 * Recursive, because the heap query below nests inside it. */
static StaticSemaphore_t zp_quic_rts_mutex_buf;
static SemaphoreHandle_t zp_quic_rts_mutex = NULL;
static uint32_t zp_quic_rts_depth = 0U; /* guarded by the mutex */
static size_t zp_quic_heap_min_free = SIZE_MAX;

static void zp_quic_rts_lock(void) {
    (void)xSemaphoreTakeRecursive(zp_quic_rts_mutex, portMAX_DELAY);
    zp_quic_rts_depth++;
}

/* _unlock() ends every malloc()/free(): sample the free heap there, on the
 * outermost level only, to keep its low-water mark. */
static void zp_quic_rts_unlock(void) {
    if (zp_quic_rts_depth == 1U) {
        zp_quic_rts_depth = 2U; /* the query's own lock/unlock nest */
        size_t free_now = __TI_heap_total_available();
        if (free_now < zp_quic_heap_min_free) {
            zp_quic_heap_min_free = free_now;
        }
        zp_quic_rts_depth = 1U;
    }
    zp_quic_rts_depth--;
    (void)xSemaphoreGiveRecursive(zp_quic_rts_mutex);
}

void zp_quic_platform_init(void) {
    if (zp_quic_rts_mutex == NULL) {
        zp_quic_rts_mutex = xSemaphoreCreateRecursiveMutexStatic(&zp_quic_rts_mutex_buf);
        _register_lock(zp_quic_rts_lock);
        _register_unlock(zp_quic_rts_unlock);
    }
}

void zp_quic_heap_stats(size_t *free_now, size_t *min_free, size_t *largest) {
    *free_now = __TI_heap_total_available();
    *largest = __TI_heap_largest_available();
    zp_quic_rts_lock();
    *min_free = zp_quic_heap_min_free;
    zp_quic_rts_unlock();
}


/* ---- Entropy seed ----------------------------------------------------------- */

#define ZP_QUIC_SEED_MAGIC_LEN 16U
#define ZP_QUIC_SEED_LEN 64U

/* 16 byte marker the loader searches for, followed by the seed. volatile:
 * the compiler must not assume the bytes are still zero. */
__attribute__((used, aligned(4))) const volatile uint8_t zp_quic_seed[ZP_QUIC_SEED_MAGIC_LEN + ZP_QUIC_SEED_LEN] = {
    'Z', 'P', '-', 'Q', 'U', 'I', 'C', '-', 'S', 'E', 'E', 'D', '-', 'v', '1', '\n'};

/* After the first read, Mbed TLS writes back an updated seed: kept in RAM. */
static uint8_t zp_quic_seed_ram[ZP_QUIC_SEED_LEN];
static bool zp_quic_seed_ram_valid = false;

#define ZP_GTC_CNTCV_LO 0x00A90008UL /* WKUP GTC, 200 MHz since power-on */
static uint32_t zp_quic_gtc(void) { return *(volatile const uint32_t *)ZP_GTC_CNTCV_LO; }

int zp_quic_nv_seed_read(unsigned char *buf, size_t buf_len) {
    uint8_t seed[ZP_QUIC_SEED_LEN];
    uint8_t any = 0U;
    for (size_t i = 0; i < ZP_QUIC_SEED_LEN; i++) {
        seed[i] = zp_quic_seed_ram_valid ? zp_quic_seed_ram[i] : zp_quic_seed[ZP_QUIC_SEED_MAGIC_LEN + i];
        any |= seed[i];
    }
    if (any == 0U) {
        return -1; /* no seed written by the loader: refuse */
    }
    for (size_t i = 0; i < buf_len; i++) {
        buf[i] = seed[i % ZP_QUIC_SEED_LEN];
    }
    /* Not entropy to count on, but two starts with the same seed then still
     * differ in the low bits of the start time. */
    uint32_t t = zp_quic_gtc();
    for (size_t i = 0; i < 4U && i < buf_len; i++) {
        buf[i] ^= (uint8_t)(t >> (8U * i));
    }
    return (int)buf_len;
}

int zp_quic_nv_seed_write(unsigned char *buf, size_t buf_len) {
    size_t n = buf_len < ZP_QUIC_SEED_LEN ? buf_len : ZP_QUIC_SEED_LEN;
    memcpy(zp_quic_seed_ram, buf, n);
    zp_quic_seed_ram_valid = true;
    return (int)buf_len;
}
