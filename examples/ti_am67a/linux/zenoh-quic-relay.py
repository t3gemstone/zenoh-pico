#!/usr/bin/env python3
#
# Copyright (c) 2026 ZettaScale Technology
#
# This program and the accompanying materials are made available under the
# terms of the Eclipse Public License 2.0 which is available at
# http://www.eclipse.org/legal/epl-2.0, or the Apache License, Version 2.0
# which is available at https://www.apache.org/licenses/LICENSE-2.0.
#
# SPDX-License-Identifier: EPL-2.0 OR Apache-2.0
#
"""UDP relay between the R5F (rpmsg0, MTU 478) and the QUIC listener of zenohd.

QUIC datagrams are at least 1200 bytes, larger than the MTU of rpmsg0, so
they must be IP fragmented towards the R5F (lwIP reassembles them). zenohd
(quinn) sends with IP_PMTUDISC_PROBE, which sets the "don't fragment" bit:
its datagrams fail with EMSGSIZE on rpmsg0. This relay re-sends them from a
socket with IP_PMTUDISC_DONT, which the kernel fragments.

usage: zenoh-quic-relay.py <listen ip:port> <zenohd ip:port>

e.g. zenoh-quic-relay.py 0.0.0.0:7449 127.0.0.1:7450, with zenohd listening
on quic/127.0.0.1:7450. Each client gets its own upstream socket, so zenohd
still sees one UDP peer per client.

The sockets never block: a datagram that cannot be sent is dropped (QUIC
retransmits). If sending towards the clients keeps failing (the send buffer
of the socket stays full, e.g. while rpmsg0 goes away under it), the
listening socket is reopened.
"""
import selectors
import socket
import sys
import time

IP_MTU_DISCOVER = getattr(socket, "IP_MTU_DISCOVER", 10)
IP_PMTUDISC_DONT = getattr(socket, "IP_PMTUDISC_DONT", 0)
IDLE_S = 120.0  # forget a client after this long without traffic
STUCK_S = 5.0  # reopen the listening socket after this long without a send


def addr(s):
    host, port = s.rsplit(":", 1)
    return host, int(port)


def open_front(listen):
    front = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    front.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    front.setsockopt(socket.IPPROTO_IP, IP_MTU_DISCOVER, IP_PMTUDISC_DONT)
    front.setblocking(False)
    front.bind(listen)
    return front


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    listen, target = addr(sys.argv[1]), addr(sys.argv[2])

    sel = selectors.DefaultSelector()
    front = open_front(listen)
    sel.register(front, selectors.EVENT_READ, None)
    peers = {}  # client address -> [upstream socket, time of last datagram]
    failing_since = None  # first failed send towards a client, if failing

    while True:
        for key, _ in sel.select(timeout=1):
            if key.data is None:
                try:
                    data, client = front.recvfrom(65535)
                except OSError:
                    continue
                peer = peers.get(client)
                if peer is None:
                    up = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                    up.setblocking(False)
                    up.connect(target)
                    sel.register(up, selectors.EVENT_READ, client)
                    peer = peers[client] = [up, 0.0]
                peer[1] = time.monotonic()
                try:
                    peer[0].send(data)
                except OSError:
                    pass  # e.g. zenohd restarting
            else:
                client = key.data
                try:
                    data = key.fileobj.recv(65535)
                except OSError:
                    continue
                peers[client][1] = time.monotonic()
                try:
                    front.sendto(data, client)
                    failing_since = None
                except BlockingIOError:
                    if failing_since is None:
                        failing_since = time.monotonic()
                except OSError:
                    pass  # e.g. rpmsg0 down while the R5F restarts
        now = time.monotonic()
        if failing_since is not None and now - failing_since > STUCK_S:
            print("send buffer stuck, reopening " + sys.argv[1], file=sys.stderr, flush=True)
            sel.unregister(front)
            front.close()
            front = open_front(listen)
            sel.register(front, selectors.EVENT_READ, None)
            failing_since = None
        for client, (up, last) in list(peers.items()):
            if now - last > IDLE_S:
                sel.unregister(up)
                up.close()
                del peers[client]


if __name__ == "__main__":
    main()
