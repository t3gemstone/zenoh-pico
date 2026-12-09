/*
 * Copyright (c) 2026 ZettaScale Technology
 * Copyright (c) 2026 T3 Foundation Gemstone Project (www.t3gemstone.org)
 *
 * SPDX-License-Identifier: EPL-2.0 OR Apache-2.0
 *
 * z_multiboard: several Gemstone boards and a PC in one Zenoh network.
 *
 * Every board runs this firmware on its R5F, built with its own
 * ZENOH_NODE_NAME (CMake cache variable, default "o1"). The R5F is a client
 * of the zenohd of its own board (RPMsg); the zenohd of the boards are
 * connected to each other over Wi-Fi (see README.md, "Several boards").
 *
 * Key expressions, with <node> = ZENOH_NODE_NAME:
 *   t3/<node>/r5f/status  published every second: "<node> #<n> up <s> s rx <k>"
 *   t3/<other>/r5f/status subscribed (PEERS_KEY): status of the other boards
 *   t3/<node>/r5f/cmd     subscribed: command for this board
 *   t3/all/r5f/cmd        subscribed: command for every board
 *   t3/<node>/r5f/ack     published for each command: "<node> ack <command>"
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ti_drivers_config.h"
#include "ti_drivers_open_close.h"
#include "ti_board_config.h"
#include "ti_board_open_close.h"

#include <kernel/dpl/DebugP.h>

#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"

#include <zenoh-pico.h>
#include "zenoh_net_init.h"

/* Session mode and locator: see common/zenoh_session_config.h */
#include "zenoh_session_config.h"

/* ---- Configuration -------------------------------------------------------- */
#ifndef ZENOH_NODE_NAME
#define ZENOH_NODE_NAME "o1"
#endif

#define KEY_PREFIX     "t3/" ZENOH_NODE_NAME "/r5f/"
#define STATUS_KEY     KEY_PREFIX "status"
#define ACK_KEY        KEY_PREFIX "ack"
#define CMD_KEY        KEY_PREFIX "cmd"
#define CMD_ALL_KEY    "t3/all/r5f/cmd"
#define PEERS_KEY      "t3/*/r5f/status"

#define STATUS_PERIOD_MS 1000U
#define CMD_MAX_LEN      48U
#define CMD_QUEUE_LEN    8U

#define LOG(fmt, ...) DebugP_log("[" ZENOH_NODE_NAME "] " fmt "\r\n", ##__VA_ARGS__)

/* ---- FreeRTOS task parameters --------------------------------------------- */
#define PUB_TASK_STACK  (8192U / sizeof(configSTACK_DEPTH_TYPE))
#define MAIN_TASK_STACK (16384U / sizeof(configSTACK_DEPTH_TYPE))

static StackType_t  gPubTaskStack[PUB_TASK_STACK]   __attribute__((aligned(32)));
static StaticTask_t gPubTaskObj;
static StackType_t  gMainTaskStack[MAIN_TASK_STACK] __attribute__((aligned(32)));
static StaticTask_t gMainTaskObj;

/* ---- Shared state ----------------------------------------------------------- */
static z_owned_session_t gs_session;

/* Commands are answered from the publisher task, not from the subscriber
 * callback, which runs in the zenoh-pico read task. */
typedef struct {
    char text[CMD_MAX_LEN];
} cmd_t;
static uint8_t       gs_cmd_storage[CMD_QUEUE_LEN * sizeof(cmd_t)];
static StaticQueue_t gs_cmd_queue_buf;
static QueueHandle_t gs_cmd_queue;

static volatile uint32_t gs_peer_rx;

/* ---- Helpers ---------------------------------------------------------------- */
static int put_str(const char *key, const char *text) {
    z_view_keyexpr_t ke;
    z_view_keyexpr_from_str(&ke, key);
    z_owned_bytes_t payload;
    z_bytes_copy_from_str(&payload, text);
    return z_put(z_loan(gs_session), z_loan(ke), z_move(payload), NULL);
}

/* ---- Subscriber callbacks ----------------------------------------------------- */
static void peer_status_handler(z_loaned_sample_t *sample, void *ctx) {
    (void)ctx;

    z_view_string_t key;
    z_keyexpr_as_view_string(z_sample_keyexpr(sample), &key);
    size_t key_len = z_string_len(z_loan(key));
    const char *key_data = z_string_data(z_loan(key));

    /* A zenohd may send our own status back through another router. */
    if (key_len == strlen(STATUS_KEY) && strncmp(key_data, STATUS_KEY, key_len) == 0) {
        return;
    }

    z_owned_string_t value;
    z_bytes_to_string(z_sample_payload(sample), &value);
    gs_peer_rx++;
    LOG("<- %.*s", (int)z_string_len(z_loan(value)), z_string_data(z_loan(value)));
    z_drop(z_move(value));
}

static void cmd_handler(z_loaned_sample_t *sample, void *ctx) {
    (void)ctx;

    z_owned_string_t value;
    z_bytes_to_string(z_sample_payload(sample), &value);

    cmd_t cmd;
    size_t len = z_string_len(z_loan(value));
    if (len >= sizeof(cmd.text)) {
        len = sizeof(cmd.text) - 1U;
    }
    memcpy(cmd.text, z_string_data(z_loan(value)), len);
    cmd.text[len] = '\0';
    z_drop(z_move(value));

    LOG("cmd '%s'", cmd.text);
    if (xQueueSend(gs_cmd_queue, &cmd, 0) != pdPASS) {
        LOG("command queue full, '%s' not answered", cmd.text);
    }
}

static int declare_sub(const char *key, void (*handler)(z_loaned_sample_t *, void *),
                       z_owned_subscriber_t *sub) {
    z_owned_closure_sample_t cb;
    z_closure(&cb, handler, NULL, NULL);
    z_view_keyexpr_t ke;
    z_view_keyexpr_from_str(&ke, key);
    if (z_declare_subscriber(z_loan(gs_session), sub, z_loan(ke), z_move(cb), NULL) < 0) {
        LOG("z_declare_subscriber('%s') failed", key);
        return -1;
    }
    return 0;
}

/* ---- Publisher task ----------------------------------------------------------- */
static void pub_task(void *arg) {
    (void)arg;

    z_owned_publisher_t pub;
    z_view_keyexpr_t ke;
    z_view_keyexpr_from_str(&ke, STATUS_KEY);
    if (z_declare_publisher(z_loan(gs_session), &pub, z_loan(ke), NULL) < 0) {
        LOG("z_declare_publisher failed");
        vTaskDelete(NULL);
        return;
    }
    LOG("publishing on '%s'", STATUS_KEY);

    TickType_t next = xTaskGetTickCount();
    for (uint32_t idx = 0;; idx++) {
        char buf[80];
        snprintf(buf, sizeof(buf), "%s #%u up %u s rx %u", ZENOH_NODE_NAME, (unsigned)idx,
                 (unsigned)(xTaskGetTickCount() / configTICK_RATE_HZ), (unsigned)gs_peer_rx);
        z_owned_bytes_t payload;
        z_bytes_copy_from_str(&payload, buf);
        if (z_publisher_put(z_loan(pub), z_move(payload), NULL) < 0) {
            LOG("put failed");
        }

        /* Answer the commands until the next status is due. */
        next += pdMS_TO_TICKS(STATUS_PERIOD_MS);
        for (;;) {
            TickType_t now = xTaskGetTickCount();
            if ((int32_t)(next - now) <= 0) {
                break;
            }
            cmd_t cmd;
            if (xQueueReceive(gs_cmd_queue, &cmd, next - now) == pdPASS) {
                char ack[CMD_MAX_LEN + 32];
                snprintf(ack, sizeof(ack), "%s ack %s", ZENOH_NODE_NAME, cmd.text);
                if (put_str(ACK_KEY, ack) < 0) {
                    LOG("ack put failed");
                }
            }
        }
    }
}

/* ---- FreeRTOS entry ----------------------------------------------------------- */
void freertos_main(void *arg) {
    (void)arg;

    Drivers_open();
    Board_driversOpen();

    int net_rc = zenoh_net_init();
    if (net_rc != ZENOH_NET_OK) {
        LOG("network init failed (%d)", net_rc);
        vTaskDelete(NULL);
        return;
    }

    char ip_str[16];
    zenoh_net_ip_str(ip_str, sizeof(ip_str));
    LOG("node '%s', IP %s, mode %s", ZENOH_NODE_NAME, ip_str, ZENOH_MODE);

    gs_cmd_queue = xQueueCreateStatic(CMD_QUEUE_LEN, sizeof(cmd_t), gs_cmd_storage, &gs_cmd_queue_buf);

    if (zenoh_session_open(&gs_session, "[" ZENOH_NODE_NAME "]") < 0) {
        vTaskDelete(NULL);
        return;
    }
    if (zp_start_read_task(z_loan_mut(gs_session), NULL) < 0 ||
        zp_start_lease_task(z_loan_mut(gs_session), NULL) < 0) {
        LOG("failed to start background tasks");
        z_drop(z_move(gs_session));
        vTaskDelete(NULL);
        return;
    }

    static z_owned_subscriber_t peers_sub, cmd_sub, cmd_all_sub;
    if (declare_sub(PEERS_KEY, peer_status_handler, &peers_sub) < 0 ||
        declare_sub(CMD_KEY, cmd_handler, &cmd_sub) < 0 ||
        declare_sub(CMD_ALL_KEY, cmd_handler, &cmd_all_sub) < 0) {
        vTaskDelete(NULL);
        return;
    }
    LOG("listening on '%s', '%s', '%s'", PEERS_KEY, CMD_KEY, CMD_ALL_KEY);

    xTaskCreateStatic(pub_task, "z_mb_pub", PUB_TASK_STACK, NULL, configMAX_PRIORITIES - 2,
                      gPubTaskStack, &gPubTaskObj);
    vTaskDelete(NULL);
}

int main(void) {
    System_init();
    Board_init();
    xTaskCreateStatic(freertos_main, "freertos_main", MAIN_TASK_STACK, NULL, configMAX_PRIORITIES - 1,
                      gMainTaskStack, &gMainTaskObj);
    vTaskStartScheduler();
    DebugP_assertNoLog(0);
    return 0;
}
