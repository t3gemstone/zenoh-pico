/*
 * Copyright (c) 2026 ZettaScale Technology
 * Copyright (c) 2026 T3 Foundation Gemstone Project (www.t3gemstone.org)
 *
 * SPDX-License-Identifier: EPL-2.0 OR Apache-2.0
 *
 * Network initialisation for TI AM67A IPC mode (ZENOH_TI_AM67A_IPC).
 *
 * Replaces zenoh_net_init.c when the build is configured with
 * -DZENOH_TI_AM67A_IPC=ON.  Instead of bringing up the CPSW Ethernet driver,
 * this module adds an RPMsg-backed lwIP netif that exchanges Ethernet frames
 * with the Linux A53 core via the VRING shared-memory IPC channel.
 *
 * On Linux, load the rpmsg_net kernel module before running zenoh:
 *
 *   sudo insmod rpmsg_net.ko          # creates rpmsg0 when R5F announces
 *   sudo ip addr add 192.168.200.2/30 dev rpmsg0
 *   sudo ip link set rpmsg0 up
 *
 * Then run a zenoh router on the rpmsg0 interface:
 *
 *   zenohd -l udp/192.168.200.2:7447
 *
 * And on the R5F side configure zenoh-pico to connect as client:
 *
 *   Z_CONFIG_MODE_KEY    = "client"
 *   Z_CONFIG_CONNECT_KEY = "udp/192.168.200.2:7447"
 *
 * Or, for peer mode with multicast, add a multicast route on Linux:
 *
 *   sudo ip route add 224.0.0.0/4 dev rpmsg0
 *
 * Implements the same zenoh_net_init / zenoh_net_deinit / zenoh_net_ip_str
 * API as zenoh_net_init.c so that example main.c files are unchanged.
 */

#include "zenoh_net_init.h"

#include "zenoh-pico/system/common/platform.h"
#include "rpmsg_lwip_netif.h"

#include <stdlib.h>
#include <string.h>

/* FreeRTOS */
#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

/* lwIP */
#include "lwip/dhcp.h"
#include "lwip/err.h"
#include "lwip/etharp.h"
#include "lwip/inet.h"
#include "lwip/netif.h"
#include "lwip/sys.h"
#include "lwip/tcpip.h"

/* TI DPL */
#include <kernel/dpl/DebugP.h>

/* How long to wait for the Linux side of rpmsg0 (RPMSG_NETIF_GW) to answer
 * ARP, i.e. for `ip addr add 192.168.200.2/30 dev rpmsg0` to have run.
 * rpmsg0 only appears on Linux after this firmware announces its endpoint, so
 * the address is always configured slightly after the R5F is up.  Opening a
 * zenoh session before that loses the first packets and z_open() fails. */
#ifndef ZENOH_NET_GW_WAIT_MS
#define ZENOH_NET_GW_WAIT_MS 30000U
#endif
#define ZENOH_NET_GW_POLL_MS 100U

/* ---- Module state -------------------------------------------------------- */

static struct netif s_netif;

static SemaphoreHandle_t s_tcpip_done_sem;
static StaticSemaphore_t s_tcpip_done_sem_buf;

static volatile int s_setup_result;

/* ---- tcpip_init callback ------------------------------------------------- */

/*
 * Runs inside the lwIP tcpip_thread after it has initialised.
 * Adds the RPMsg netif with a static IP address and brings it up.
 */
static void _tcpip_init_done_cb(void *arg) {
    (void)arg;

    ip4_addr_t ipaddr, netmask, gw;
    ip4addr_aton(RPMSG_NETIF_IP,   &ipaddr);
    ip4addr_aton(RPMSG_NETIF_MASK, &netmask);
    ip4addr_aton(RPMSG_NETIF_GW,   &gw);

    /* Add the RPMsg netif.  rpmsg_lwip_netif_init() is called by lwIP as the
     * netif init function.  Use tcpip_input (NOT ethernet_input) so that
     * _recv_task can safely call netif->input() from outside tcpip_thread:
     * tcpip_input posts the pbuf to the tcpip mailbox and returns immediately;
     * tcpip_thread then calls ethernet_input in the correct core-lock context. */
    struct netif *p = netif_add(&s_netif,
                                &ipaddr, &netmask, &gw,
                                NULL,
                                rpmsg_lwip_netif_init,
                                tcpip_input);
    if (p == NULL) {
        DebugP_log("[zenoh_net_rpmsg] netif_add failed\r\n");
        s_setup_result = ZENOH_NET_ERR_ENET;
        xSemaphoreGive(s_tcpip_done_sem);
        return;
    }

    netif_set_default(&s_netif);
    netif_set_up(&s_netif);
    netif_set_link_up(&s_netif);

    DebugP_log("[zenoh_net_rpmsg] RPMsg netif up, IP: %s\r\n",
               ip4addr_ntoa(netif_ip4_addr(&s_netif)));

    s_setup_result = ZENOH_NET_OK;
    xSemaphoreGive(s_tcpip_done_sem);
}

/* Returns 1 once the Linux side answers ARP for the gateway address. */
static int _gateway_resolved(const ip4_addr_t *gw) {
    struct eth_addr *eth_ret = NULL;
    const ip4_addr_t *ip_ret = NULL;
    int found;

    sys_lock_tcpip_core();
    found = etharp_find_addr(&s_netif, gw, &eth_ret, &ip_ret) >= 0;
    if (!found) {
        (void)etharp_request(&s_netif, gw);
    }
    sys_unlock_tcpip_core();
    return found;
}

/* ---- Public API ---------------------------------------------------------- */

int zenoh_net_init(void) {
    s_setup_result  = ZENOH_NET_OK;
    s_tcpip_done_sem = xSemaphoreCreateBinaryStatic(&s_tcpip_done_sem_buf);

    /* Start lwIP tcpip_thread */
    /* lwIP picks its first UDP source port with LWIP_RAND() == rand() in
     * tcpip_init(); seed it so every boot uses a different port. */
    srand((unsigned int)z_random_u32());

    tcpip_init(_tcpip_init_done_cb, NULL);

    /* Wait for netif to be added and IP set */
    xSemaphoreTake(s_tcpip_done_sem, portMAX_DELAY);
    if (s_setup_result != ZENOH_NET_OK) {
        return s_setup_result;
    }

    /* Wait for Linux rpmsg_net to connect (first frame received) */
    int rc = rpmsg_lwip_netif_wait_peer(ZENOH_NET_DHCP_TIMEOUT_MS);
    if (rc != RPMSG_NETIF_OK) {
        DebugP_log("[zenoh_net_rpmsg] Linux peer not ready within %u ms\r\n",
                   (unsigned)ZENOH_NET_DHCP_TIMEOUT_MS);
        return ZENOH_NET_ERR_TIMEOUT;
    }

    /* Wait until Linux has configured its end of the link */
    ip4_addr_t gw;
    ip4addr_aton(RPMSG_NETIF_GW, &gw);
    uint32_t waited = 0U;
    while (!_gateway_resolved(&gw)) {
        if (waited >= ZENOH_NET_GW_WAIT_MS) {
            DebugP_log("[zenoh_net_rpmsg] %s did not answer ARP within %u ms, continuing\r\n",
                       RPMSG_NETIF_GW, (unsigned)ZENOH_NET_GW_WAIT_MS);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(ZENOH_NET_GW_POLL_MS));
        waited += ZENOH_NET_GW_POLL_MS;
    }
    if (waited < ZENOH_NET_GW_WAIT_MS) {
        DebugP_log("[zenoh_net_rpmsg] Linux side %s reachable after %u ms\r\n",
                   RPMSG_NETIF_GW, (unsigned)waited);
    }

    DebugP_log("[zenoh_net_rpmsg] Network ready (IP: %s)\r\n",
               ip4addr_ntoa(netif_ip4_addr(&s_netif)));
    return ZENOH_NET_OK;
}

void zenoh_net_deinit(void) {
    rpmsg_lwip_netif_deinit(&s_netif);
    sys_lock_tcpip_core();
    netif_remove(&s_netif);
    sys_unlock_tcpip_core();
}

int zenoh_net_ip_str(char *buf, size_t buflen) {
    if (buf == NULL) {
        return -1;
    }
    const char *ip = ip4addr_ntoa(netif_ip4_addr(&s_netif));
    size_t len = strlen(ip);
    if (len >= buflen) {
        return -1;
    }
    memcpy(buf, ip, len + 1U);
    return 0;
}
