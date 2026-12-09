// Copyright (c) 2022 ZettaScale Technology
// Copyright (c) 2026 T3 Foundation (www.t3gemstone.org)
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Apache License, Version 2.0
// which is available at https://www.apache.org/licenses/LICENSE-2.0.
//
// SPDX-License-Identifier: EPL-2.0 OR Apache-2.0
//
// FreeRTOS + lwIP system implementation for TI AM67A Cortex-R5F.
// Compiler: TI ARM Clang (tiarmclang)
//
// Notes:
//  - Memory is handled by the static pool allocator in mem_pool.c.
//  - Time is derived from the FreeRTOS tick counter (no RTC available on bare-metal).
//  - Random numbers come from a xorshift64* generator seeded from the SoC's
//    free-running global timestamp counter (GTC), see z_random_u32().

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "FreeRTOS.h"
#include "lwip/arch.h"
#include "task.h"

#include "zenoh-pico/config.h"
#include "zenoh-pico/system/platform.h"
#include "zenoh-pico/utils/logging.h"

/*------------------ Random ------------------*/
// The TI lwIP port defines LWIP_RAND() as rand(), which is never seeded: every
// boot produced the same zenoh ZID (and, through lwIP, the same UDP source
// port).  Two boards running the same firmware then collide in the zenoh
// network, and a restarted R5F is mistaken for its own stale session.
//
// The seed is the WKUP GTC count.  The GTC runs at 200 MHz from SoC power-on
// (it also drives the A53 generic timer), so its value when the R5F first asks
// for a random number differs between boots and between boards.  Not suitable
// for cryptography; there is no TRNG driver in the MCU+ SDK for this core.
#define Z_TI_GTC_CFG1_BASE 0x00A90000UL  // CSL_WKUP_GTC0_GTC_CFG1_BASE
#define Z_TI_GTC_CNTCV_LO 0x08UL         // CSL_GTC_CFG1_CNTCV_LO
#define Z_TI_GTC_CNTCV_HI 0x0CUL         // CSL_GTC_CFG1_CNTCV_HI

static uint64_t _z_rand_state = 0;

static uint64_t _z_gtc_count(void) {
    volatile const uint32_t *lo = (volatile const uint32_t *)(Z_TI_GTC_CFG1_BASE + Z_TI_GTC_CNTCV_LO);
    volatile const uint32_t *hi = (volatile const uint32_t *)(Z_TI_GTC_CFG1_BASE + Z_TI_GTC_CNTCV_HI);
    uint32_t h, l;
    do {
        h = *hi;
        l = *lo;
    } while (h != *hi);
    return ((uint64_t)h << 32) | l;
}

static uint64_t _z_splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

uint8_t z_random_u8(void) { return (uint8_t)z_random_u32(); }

uint16_t z_random_u16(void) { return (uint16_t)z_random_u32(); }

uint32_t z_random_u32(void) {
    uint64_t x;
    taskENTER_CRITICAL();
    x = _z_rand_state;
    if (x == 0) {
        x = _z_splitmix64(_z_gtc_count() ^ (uint64_t)xTaskGetTickCount());
        if (x == 0) {
            x = 0x2545F4914F6CDD1DULL;
        }
    }
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    _z_rand_state = x;
    taskEXIT_CRITICAL();
    return (uint32_t)((x * 0x2545F4914F6CDD1DULL) >> 32);
}

uint64_t z_random_u64(void) {
    uint64_t ret = (uint64_t)z_random_u32();
    ret = (ret << 32) | (uint64_t)z_random_u32();
    return ret;
}

void z_random_fill(void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    for (size_t i = 0; i < len; i++) {
        p[i] = z_random_u8();
    }
}

/*------------------ Memory ------------------*/
// Implemented in mem_pool.c (static pool allocator).
// z_malloc, z_realloc, z_free are defined there.

#if Z_FEATURE_MULTI_THREAD == 1
/*------------------ Thread ------------------*/
static void z_task_wrapper(void *arg) {
    _z_task_t *task = (_z_task_t *)arg;
    task->fun(task->arg);
    xEventGroupSetBits(task->join_event, 1);
    // Suspend instead of self-delete to avoid race on task handle in _z_task_join
    vTaskSuspend(NULL);
}

static z_task_attr_t z_default_task_attr = {
    .name = "",
    .priority = configMAX_PRIORITIES / 2,
    .stack_depth = 5120,
#if (configSUPPORT_STATIC_ALLOCATION == 1)
    .static_allocation = false,
    .stack_buffer = NULL,
    .task_buffer = NULL,
#endif
};

z_result_t _z_task_init(_z_task_t *task, z_task_attr_t *attr, void *(*fun)(void *), void *arg) {
    task->fun = fun;
    task->arg = arg;

#if (configSUPPORT_STATIC_ALLOCATION == 1)
    task->join_event = xEventGroupCreateStatic(&task->join_event_buffer);
#else
    task->join_event = xEventGroupCreate();
#endif

    if (attr == NULL) {
        attr = &z_default_task_attr;
    }

#if (configSUPPORT_STATIC_ALLOCATION == 1)
    if (attr->static_allocation) {
        task->handle = xTaskCreateStatic(z_task_wrapper, attr->name, attr->stack_depth, task, attr->priority,
                                         attr->stack_buffer, attr->task_buffer);
        if (task->handle == NULL) {
            _Z_ERROR_RETURN(_Z_ERR_GENERIC);
        }
    } else {
#endif
        if (xTaskCreate(z_task_wrapper, attr->name, attr->stack_depth, task, attr->priority, &task->handle) != pdPASS) {
            _Z_ERROR_RETURN(_Z_ERR_GENERIC);
        }
#if (configSUPPORT_STATIC_ALLOCATION == 1)
    }
#endif

    return _Z_RES_OK;
}

z_result_t _z_task_join(_z_task_t *task) {
    xEventGroupWaitBits(task->join_event, 1, pdFALSE, pdFALSE, portMAX_DELAY);

    taskENTER_CRITICAL();
    if (task->handle != NULL) {
        vTaskDelete(task->handle);
        task->handle = NULL;
    }
    taskEXIT_CRITICAL();

    return _Z_RES_OK;
}

z_result_t _z_task_detach(_z_task_t *task) {
    _ZP_UNUSED(task);
    _Z_ERROR_RETURN(_Z_ERR_GENERIC);
}

z_result_t _z_task_cancel(_z_task_t *task) {
    taskENTER_CRITICAL();
    if (task->handle != NULL) {
        vTaskDelete(task->handle);
        task->handle = NULL;
    }
    taskEXIT_CRITICAL();
    xEventGroupSetBits(task->join_event, 1);
    return _Z_RES_OK;
}

void _z_task_exit(void) { vTaskDelete(NULL); }

void _z_task_free(_z_task_t **task) {
    _z_task_t *ptr = *task;
    vEventGroupDelete(ptr->join_event);
    z_free(ptr);
    *task = NULL;
}

_z_task_id_t _z_task_get_id(const _z_task_t *task) { return task->handle; }
_z_task_id_t _z_task_current_id(void) { return xTaskGetCurrentTaskHandle(); }
bool _z_task_id_equal(const _z_task_id_t *l, const _z_task_id_t *r) { return *l == *r; }

/*------------------ Mutex ------------------*/
z_result_t _z_mutex_init(_z_mutex_t *m) {
#if (configSUPPORT_STATIC_ALLOCATION == 1)
    m->handle = xSemaphoreCreateRecursiveMutexStatic(&m->buffer);
#else
    m->handle = xSemaphoreCreateRecursiveMutex();
#endif
    return m->handle == NULL ? _Z_ERR_GENERIC : _Z_RES_OK;
}

z_result_t _z_mutex_drop(_z_mutex_t *m) {
    vSemaphoreDelete(m->handle);
    return _Z_RES_OK;
}

z_result_t _z_mutex_lock(_z_mutex_t *m) {
    return xSemaphoreTakeRecursive(m->handle, portMAX_DELAY) == pdTRUE ? _Z_RES_OK : _Z_ERR_GENERIC;
}

z_result_t _z_mutex_try_lock(_z_mutex_t *m) {
    return xSemaphoreTakeRecursive(m->handle, 0) == pdTRUE ? _Z_RES_OK : _Z_ERR_GENERIC;
}

z_result_t _z_mutex_unlock(_z_mutex_t *m) {
    return xSemaphoreGiveRecursive(m->handle) == pdTRUE ? _Z_RES_OK : _Z_ERR_GENERIC;
}

z_result_t _z_mutex_rec_init(_z_mutex_rec_t *m) { return _z_mutex_init(m); }
z_result_t _z_mutex_rec_drop(_z_mutex_rec_t *m) { return _z_mutex_drop(m); }
z_result_t _z_mutex_rec_lock(_z_mutex_rec_t *m) { return _z_mutex_lock(m); }
z_result_t _z_mutex_rec_try_lock(_z_mutex_rec_t *m) { return _z_mutex_try_lock(m); }
z_result_t _z_mutex_rec_unlock(_z_mutex_rec_t *m) { return _z_mutex_unlock(m); }

/*------------------ CondVar ------------------*/
z_result_t _z_condvar_init(_z_condvar_t *cv) {
    if (cv == NULL) {
        _Z_ERROR_RETURN(_Z_ERR_GENERIC);
    }

#if (configSUPPORT_STATIC_ALLOCATION == 1)
    cv->mutex = xSemaphoreCreateMutexStatic(&cv->mutex_buffer);
    cv->sem   = xSemaphoreCreateCountingStatic((UBaseType_t)(~0), 0, &cv->sem_buffer);
#else
    cv->mutex = xSemaphoreCreateMutex();
    cv->sem   = xSemaphoreCreateCounting((UBaseType_t)(~0), 0);
#endif
    cv->waiters = 0;

    if (cv->mutex == NULL || cv->sem == NULL) {
        _Z_ERROR_RETURN(_Z_ERR_GENERIC);
    }
    return _Z_RES_OK;
}

z_result_t _z_condvar_drop(_z_condvar_t *cv) {
    if (cv == NULL) {
        _Z_ERROR_RETURN(_Z_ERR_GENERIC);
    }
    vSemaphoreDelete(cv->sem);
    vSemaphoreDelete(cv->mutex);
    return _Z_RES_OK;
}

z_result_t _z_condvar_signal(_z_condvar_t *cv) {
    if (cv == NULL) {
        _Z_ERROR_RETURN(_Z_ERR_GENERIC);
    }
    xSemaphoreTake(cv->mutex, portMAX_DELAY);
    if (cv->waiters > 0) {
        xSemaphoreGive(cv->sem);
        cv->waiters--;
    }
    xSemaphoreGive(cv->mutex);
    return _Z_RES_OK;
}

z_result_t _z_condvar_signal_all(_z_condvar_t *cv) {
    if (cv == NULL) {
        _Z_ERROR_RETURN(_Z_ERR_GENERIC);
    }
    xSemaphoreTake(cv->mutex, portMAX_DELAY);
    while (cv->waiters > 0) {
        xSemaphoreGive(cv->sem);
        cv->waiters--;
    }
    xSemaphoreGive(cv->mutex);
    return _Z_RES_OK;
}

z_result_t _z_condvar_wait(_z_condvar_t *cv, _z_mutex_t *m) {
    if (cv == NULL || m == NULL) {
        _Z_ERROR_RETURN(_Z_ERR_GENERIC);
    }
    xSemaphoreTake(cv->mutex, portMAX_DELAY);
    cv->waiters++;
    xSemaphoreGive(cv->mutex);

    _z_mutex_unlock(m);
    xSemaphoreTake(cv->sem, portMAX_DELAY);
    _z_mutex_lock(m);
    return _Z_RES_OK;
}

z_result_t _z_condvar_wait_until(_z_condvar_t *cv, _z_mutex_t *m, const z_clock_t *abstime) {
    if (cv == NULL || m == NULL) {
        _Z_ERROR_RETURN(_Z_ERR_GENERIC);
    }
    TickType_t now = xTaskGetTickCount();
    TickType_t target = *abstime;
    TickType_t block_duration = (target > now) ? (target - now) : 0;

    xSemaphoreTake(cv->mutex, portMAX_DELAY);
    cv->waiters++;
    xSemaphoreGive(cv->mutex);

    _z_mutex_unlock(m);
    bool timed_out = xSemaphoreTake(cv->sem, block_duration) == pdFALSE;
    _z_mutex_lock(m);

    if (timed_out) {
        xSemaphoreTake(cv->mutex, portMAX_DELAY);
        cv->waiters--;
        xSemaphoreGive(cv->mutex);
        return Z_ETIMEDOUT;
    }
    return _Z_RES_OK;
}
#endif  // Z_FEATURE_MULTI_THREAD == 1

/*------------------ Sleep ------------------*/
z_result_t z_sleep_us(size_t time) {
    TickType_t ticks = pdMS_TO_TICKS(time / 1000);
    vTaskDelay(ticks > 0 ? ticks : 1);
    return _Z_RES_OK;
}

z_result_t z_sleep_ms(size_t time) {
    vTaskDelay(pdMS_TO_TICKS(time));
    return _Z_RES_OK;
}

z_result_t z_sleep_s(size_t time) {
    vTaskDelay(pdMS_TO_TICKS(time * 1000));
    return _Z_RES_OK;
}

/*------------------ Clock ------------------*/
z_clock_t z_clock_now(void) { return xTaskGetTickCount(); }

unsigned long zp_clock_elapsed_us_since(z_clock_t *instant, z_clock_t *epoch) {
    return zp_clock_elapsed_ms_since(instant, epoch) * 1000UL;
}

unsigned long zp_clock_elapsed_ms_since(z_clock_t *instant, z_clock_t *epoch) {
    return (*instant > *epoch) ? (unsigned long)((*instant - *epoch) * portTICK_PERIOD_MS) : 0UL;
}

unsigned long zp_clock_elapsed_s_since(z_clock_t *instant, z_clock_t *epoch) {
    return zp_clock_elapsed_ms_since(instant, epoch) / 1000UL;
}

unsigned long z_clock_elapsed_us(z_clock_t *instant) { return z_clock_elapsed_ms(instant) * 1000UL; }

unsigned long z_clock_elapsed_ms(z_clock_t *instant) {
    z_clock_t now = z_clock_now();
    return zp_clock_elapsed_ms_since(&now, instant);
}

unsigned long z_clock_elapsed_s(z_clock_t *instant) { return z_clock_elapsed_ms(instant) / 1000UL; }

void z_clock_advance_us(z_clock_t *clock, unsigned long duration) { z_clock_advance_ms(clock, duration / 1000UL); }

void z_clock_advance_ms(z_clock_t *clock, unsigned long duration) {
    *clock += (TickType_t)pdMS_TO_TICKS(duration);
}

void z_clock_advance_s(z_clock_t *clock, unsigned long duration) { z_clock_advance_ms(clock, duration * 1000UL); }

/*------------------ Time ------------------*/
// No RTC on bare-metal target; derive wall time from FreeRTOS tick counter.
static void _z_tick_to_timeval(struct timeval *tv) {
    TickType_t ticks = xTaskGetTickCount();
    tv->tv_sec  = (long)(ticks / configTICK_RATE_HZ);
    tv->tv_usec = (long)((ticks % configTICK_RATE_HZ) * (1000000UL / configTICK_RATE_HZ));
}

z_time_t z_time_now(void) {
    z_time_t now;
    _z_tick_to_timeval(&now);
    return now;
}

const char *z_time_now_as_str(char *const buf, unsigned long buflen) {
    z_time_t tv = z_time_now();
    struct tm ts;
    ts = *localtime(&tv.tv_sec);
    strftime(buf, buflen, "%Y-%m-%dT%H:%M:%SZ", &ts);
    return buf;
}

unsigned long z_time_elapsed_us(z_time_t *time) {
    z_time_t now;
    _z_tick_to_timeval(&now);
    return (unsigned long)(1000000L * (now.tv_sec - time->tv_sec) + (now.tv_usec - time->tv_usec));
}

unsigned long z_time_elapsed_ms(z_time_t *time) {
    z_time_t now;
    _z_tick_to_timeval(&now);
    return (unsigned long)(1000L * (now.tv_sec - time->tv_sec) + (now.tv_usec - time->tv_usec) / 1000L);
}

unsigned long z_time_elapsed_s(z_time_t *time) {
    z_time_t now;
    _z_tick_to_timeval(&now);
    return (unsigned long)(now.tv_sec - time->tv_sec);
}

z_result_t _z_get_time_since_epoch(_z_time_since_epoch *t) {
    z_time_t now;
    _z_tick_to_timeval(&now);
    t->secs  = (uint32_t)now.tv_sec;
    t->nanos = (uint32_t)(now.tv_usec * 1000L);
    return _Z_RES_OK;
}
