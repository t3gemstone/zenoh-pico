/*
 * Zenoh session mode and locator shared by the ti_am67a examples.
 *
 * Every value can be overridden at build time, e.g.
 *   target_compile_definitions(z_pub PRIVATE CLIENT_OR_PEER=1)
 *   target_compile_definitions(z_pub PRIVATE ZENOH_ROUTER_LOCATOR="udp/10.0.0.5:7447")
 *
 * CLIENT_OR_PEER
 *   0 = client: connect to a zenoh router (zenohd) over UDP unicast.
 *   1 = peer:   UDP multicast transport, no router needed.
 *
 * Defaults
 *   IPC mode (ZENOH_TI_AM67A_IPC): client of the zenohd router running on the
 *   A53 Linux side, reached through the rpmsg_net interface (rpmsg0,
 *   192.168.200.2). zenohd bridges the R5F into the rest of the Zenoh network
 *   (Wi-Fi, Ethernet, USB, other boards).
 *   CPSW mode: peer over UDP multicast on the CPSW interface.
 *
 * Notes
 *   - TCP is disabled on this platform (cmake/platforms/ti_am67a.cmake), so
 *     the client locator must be udp/.
 *   - zenoh-pico requires the "#iface=" option on UDP multicast locators.
 *     Without it z_open() fails with _Z_ERR_CONFIG_LOCATOR_INVALID.
 *   - The multicast transport uses port 7448. 7446 is the multicast
 *     scouting port, and zenohd listens on UDP 7447 on all interfaces, so a
 *     zenoh peer on the same Linux host could not join a 7447 group.
 *   - Peer mode does not negotiate the batch size: every peer of the group
 *     must use BATCH_MULTICAST_SIZE (450 B in IPC builds), e.g. zenoh
 *     "transport/link/tx/batch_size: 450".
 *   - ZENOH_QUIC: client over QUIC (TLS 1.3) instead of UDP. The root CA
 *     that signed the zenohd certificate is built in (ZENOH_QUIC_CA_FILE,
 *     base64 in zenoh_quic_ca.h); see README.md for the zenohd side.
 *   - zenoh_session_open() retries z_open(): the R5F firmware usually boots
 *     before zenohd is up on Linux (remoteproc starts it early in boot).
 */
#ifndef ZENOH_SESSION_CONFIG_H
#define ZENOH_SESSION_CONFIG_H

#include "zenoh_net_init.h"

#ifndef CLIENT_OR_PEER
#if defined(ZENOH_TI_AM67A_IPC)
#define CLIENT_OR_PEER 0
#else
#define CLIENT_OR_PEER 1
#endif
#endif

#ifndef ZENOH_ROUTER_LOCATOR
#if defined(ZENOH_QUIC)
/* QUIC (examples built with -DZENOH_QUIC=ON): UDP 7447 is the UDP link of
 * zenohd; on 7449 linux/zenoh-quic-relay.py forwards to its QUIC listener. */
#define ZENOH_ROUTER_LOCATOR "quic/192.168.200.2:7449"
#elif defined(ZENOH_TI_AM67A_IPC)
#define ZENOH_ROUTER_LOCATOR "udp/192.168.200.2:7447" /* zenohd on Linux (rpmsg0) */
#else
#define ZENOH_ROUTER_LOCATOR "udp/192.168.1.100:7447"
#endif
#endif

#ifndef ZENOH_MULTICAST_LOCATOR
#if defined(ZENOH_TI_AM67A_IPC)
#define ZENOH_MULTICAST_LOCATOR "udp/224.0.0.224:7448#iface=rp0" /* rpmsg_lwip_netif */
#else
#define ZENOH_MULTICAST_LOCATOR "udp/224.0.0.224:7448#iface=" ZENOH_NET_IFACE_NAME
#endif
#endif

#if CLIENT_OR_PEER == 0
#define ZENOH_MODE    "client"
#define ZENOH_LOCATOR ZENOH_ROUTER_LOCATOR
#elif CLIENT_OR_PEER == 1
#define ZENOH_MODE    "peer"
#define ZENOH_LOCATOR ZENOH_MULTICAST_LOCATOR
#else
#error "CLIENT_OR_PEER must be 0 (client) or 1 (peer)"
#endif

#ifndef ZENOH_OPEN_RETRY_MS
#define ZENOH_OPEN_RETRY_MS 2000U /* pause between z_open() attempts */
#endif
#ifndef ZENOH_OPEN_MAX_TRIES
#define ZENOH_OPEN_MAX_TRIES 0U /* 0 = retry forever */
#endif

#include <kernel/dpl/DebugP.h>
#include "FreeRTOS.h"
#include "task.h"
#include <zenoh-pico.h>

#if defined(ZENOH_QUIC)
#include "zenoh_quic_ca.h" /* generated: ZENOH_QUIC_CA_BASE64 */
#include "zenoh_quic_platform.h"
#if CLIENT_OR_PEER != 0
#error "ZENOH_QUIC needs client mode (CLIENT_OR_PEER=0)"
#endif
#endif

/* Build the session config from ZENOH_MODE / ZENOH_LOCATOR and open it,
 * retrying until it succeeds (or ZENOH_OPEN_MAX_TRIES attempts).
 * Returns the last z_open() result: 0 on success, < 0 on failure. */
static inline z_result_t zenoh_session_open(z_owned_session_t *session, const char *tag) {
    z_result_t rc = -1;
    for (uint32_t attempt = 1U;; attempt++) {
        z_owned_config_t cfg;
        z_config_default(&cfg);
        zp_config_insert(z_loan_mut(cfg), Z_CONFIG_MODE_KEY, ZENOH_MODE);
#if CLIENT_OR_PEER == 0
        zp_config_insert(z_loan_mut(cfg), Z_CONFIG_CONNECT_KEY, ZENOH_LOCATOR);
#else
        zp_config_insert(z_loan_mut(cfg), Z_CONFIG_LISTEN_KEY, ZENOH_LOCATOR);
#endif
#if defined(ZENOH_QUIC)
        zp_quic_platform_init();
        zp_config_insert(z_loan_mut(cfg), Z_CONFIG_TLS_ROOT_CA_CERTIFICATE_BASE64_KEY, ZENOH_QUIC_CA_BASE64);
#endif
        rc = z_open(session, z_move(cfg), NULL);
        if (rc >= 0) {
            DebugP_log("%s session open (%s %s, attempt %u)\r\n", tag, ZENOH_MODE, ZENOH_LOCATOR,
                       (unsigned)attempt);
            return rc;
        }
        DebugP_log("%s z_open failed (%d), attempt %u, %s %s\r\n", tag, (int)rc, (unsigned)attempt,
                   ZENOH_MODE, ZENOH_LOCATOR);
        if ((ZENOH_OPEN_MAX_TRIES != 0U) && (attempt >= ZENOH_OPEN_MAX_TRIES)) {
            return rc;
        }
        vTaskDelay(pdMS_TO_TICKS(ZENOH_OPEN_RETRY_MS));
    }
}

#endif /* ZENOH_SESSION_CONFIG_H */
