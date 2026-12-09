#!/bin/bash
#
# Starts a QUIC firmware (ZENOH_QUIC=ON) on the main R5F (main-r5fss0-0) with
# a fresh entropy seed. Run as root on the A53 Linux.
#
#   r5start-quic.sh [firmware relative to /lib/firmware]   (default zenoh/z_pubsub.out)
#
# The R5F has no usable hardware RNG: Mbed TLS seeds its DRBG from 64 bytes
# that follow the marker "ZP-QUIC-SEED-v1\n" in the firmware image
# (common/zenoh_quic_platform.c). This script writes 64 bytes of
# /dev/urandom there, starts the core (remoteproc copies the image into the
# R5F memory during "start") and then zeroes the seed in the file again. The
# seed is never left on disk, and a start without this script (e.g. by
# remoteproc at boot) gets an all-zero seed and refuses QUIC instead of
# reusing an old one: two starts with the same seed have related TLS keys.
#
# RPMSG_NET_KO: path of rpmsg_net.ko if it is not installed as a module.
set -euo pipefail

FW=${1:-zenoh/z_pubsub.out}
F=/lib/firmware/$FW
MAGIC='ZP-QUIC-SEED-v1'
R=/sys/class/remoteproc/remoteproc3

[ -f "$F" ] || { echo "no firmware $F" >&2; exit 1; }
N=$(grep -cUaF "$MAGIC" "$F" || true)
[ "$N" = 1 ] || { echo "$F: expected one seed marker, found ${N:-0} (not a ZENOH_QUIC build?)" >&2; exit 1; }
OFF=$(grep -obUaF "$MAGIC" "$F" | head -1 | cut -d: -f1)

# Stop first: the image file is not read while the core runs, but keep the
# order obvious.
[ "$(cat $R/state)" = running ] && echo stop > $R/state
wipe_seed() { dd if=/dev/zero of="$F" bs=1 seek=$((OFF + 16)) count=64 conv=notrunc status=none; }
trap wipe_seed EXIT
dd if=/dev/urandom of="$F" bs=1 seek=$((OFF + 16)) count=64 conv=notrunc status=none

modprobe virtio_rpmsg_bus
if ! lsmod | grep -q '^rpmsg_net'; then
    if [ -n "${RPMSG_NET_KO:-}" ]; then insmod "$RPMSG_NET_KO"; else modprobe rpmsg_net; fi
fi
echo "$FW" > $R/firmware
echo start > $R/state  # returns after the image is loaded
wipe_seed
for _ in $(seq 1 50); do ip link show rpmsg0 >/dev/null 2>&1 && break; sleep 0.1; done
ip addr add 192.168.200.2/30 dev rpmsg0 2>/dev/null || true
ip link set rpmsg0 up
echo "started $FW"
