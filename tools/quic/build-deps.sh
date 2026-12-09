#!/usr/bin/env bash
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
# Builds the libraries of the zenoh-pico QUIC link (Z_FEATURE_LINK_QUIC):
#
#   Mbed TLS 3.6  crypto and X.509                     (Apache-2.0)
#   picotls       TLS 1.3, with its Mbed TLS backend   (MIT)
#   ngtcp2        QUIC, and ngtcp2_crypto_picotls      (MIT)
#
# ngtcp2_crypto_picotls is written for the picotls OpenSSL backend; it is
# built here unchanged against the Mbed TLS backend through
# picotls-shim/picotls/openssl.h and installed as
# libngtcp2_crypto_picotls_mbedtls.a.
#
# Usage:
#   tools/quic/build-deps.sh host   <prefix> [work dir]
#   tools/quic/build-deps.sh ti-r5f <prefix> [work dir]   # TI AM67A main R5F
#
# ti-r5f needs CGT_TI_ARM_CLANG_PATH (TI ARM Clang). Then configure zenoh-pico
# with -DZ_FEATURE_LINK_QUIC=1 -DZ_QUIC_DEPS_PREFIX=<prefix>.

set -euo pipefail

MBEDTLS_REF=mbedtls-3.6.5
PICOTLS_REF=e999a3d9980843905b6c3b0f519c8a59fa45efdb
NGTCP2_REF=v1.26.0

TARGET=${1:-}
PREFIX=${2:-}
if [[ -z "$TARGET" || -z "$PREFIX" ]]; then
    sed -n '/^# Usage:/,/^$/p' "$0"
    exit 1
fi
HERE=$(cd "$(dirname "$0")" && pwd)
ZP_ROOT=$(cd "$HERE/../.." && pwd)
mkdir -p "$PREFIX"
PREFIX=$(cd "$PREFIX" && pwd)
WORK=${3:-$PREFIX/src}
mkdir -p "$WORK" "$PREFIX/include" "$PREFIX/lib"
JOBS=$(nproc 2>/dev/null || echo 4)

case "$TARGET" in
    host)
        CC=${CC:-cc}
        AR=${AR:-ar}
        CFLAGS="-O2 -fPIC"
        CMAKE_TARGET_ARGS=(-DCMAKE_POSITION_INDEPENDENT_CODE=ON)
        MBEDTLS_CONFIG="$HERE/mbedtls/zenoh_quic_config.h"
        DEFS=(NGTCP2_STATICLIB)
        EXTRA_INC=()
        ;;
    ti-r5f)
        : "${CGT_TI_ARM_CLANG_PATH:?set CGT_TI_ARM_CLANG_PATH to the TI ARM Clang installation}"
        CC="$CGT_TI_ARM_CLANG_PATH/bin/tiarmclang"
        AR="$CGT_TI_ARM_CLANG_PATH/bin/tiarmar"
        CFLAGS="--target=arm-ti-none-eabi -mcpu=cortex-r5 -mfloat-abi=hard -mfpu=vfpv3-d16 -mthumb -O2"
        CMAKE_TARGET_ARGS=(-DCMAKE_TOOLCHAIN_FILE="$ZP_ROOT/cmake/toolchain/ti-arm-clang-r5f.cmake")
        MBEDTLS_CONFIG="$HERE/mbedtls/zenoh_quic_config_r5f.h"
        # ngtcp2 without BSD sockets: same values as lwIP.
        DEFS=(NGTCP2_STATICLIB NGTCP2_USE_GENERIC_SOCKADDR NGTCP2_AF_INET=2 NGTCP2_AF_INET6=10)
        EXTRA_INC=(-I"$HERE/r5f-compat")
        ;;
    *)
        echo "unknown target '$TARGET' (host or ti-r5f)" >&2
        exit 1
        ;;
esac
# Definitions shared by the libraries and their users (zenoh-pico), so that
# both see the same structures. The Mbed TLS configuration is installed as
# zenoh_quic_mbedtls_config.h.
DEFS+=(MBEDTLS_USER_CONFIG_FILE=\"zenoh_quic_mbedtls_config.h\")
for d in "${DEFS[@]}"; do
    CFLAGS="$CFLAGS -D${d//\\/}"
done
CFLAGS="$CFLAGS -DPTLS_HAVE_LOG=0 -I$PREFIX/include"
# CMake hands its flags to a shell: escape the quotes there.
CMAKE_CFLAGS=${CFLAGS//\"/\\\"}

fetch() {  # <dir> <url> <ref>
    if [[ ! -d "$WORK/$1/.git" ]]; then
        git clone -q "$2" "$WORK/$1"
    fi
    git -C "$WORK/$1" fetch -q --depth 1 origin "$3" 2>/dev/null || git -C "$WORK/$1" fetch -q origin
    git -C "$WORK/$1" checkout -q "$3" 2>/dev/null || git -C "$WORK/$1" checkout -q FETCH_HEAD
}

echo "== Fetching sources into $WORK"
fetch mbedtls https://github.com/Mbed-TLS/mbedtls.git "$MBEDTLS_REF"
git -C "$WORK/mbedtls" submodule update -q --init --depth 1
fetch picotls https://github.com/h2o/picotls.git "$PICOTLS_REF"
fetch ngtcp2 https://github.com/ngtcp2/ngtcp2.git "$NGTCP2_REF"

BUILD="$WORK/build-$TARGET"
mkdir -p "$BUILD"

echo "== Mbed TLS ($MBEDTLS_REF)"
cp "$HERE"/mbedtls/*.h "$PREFIX/include/"
cp "$MBEDTLS_CONFIG" "$PREFIX/include/zenoh_quic_mbedtls_config.h"
cmake -S "$WORK/mbedtls" -B "$BUILD/mbedtls" "${CMAKE_TARGET_ARGS[@]}" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
    -DMBEDTLS_FATAL_WARNINGS=OFF \
    -DCMAKE_C_FLAGS="$CMAKE_CFLAGS" >/dev/null
cmake --build "$BUILD/mbedtls" -j "$JOBS" >/dev/null
cmake --install "$BUILD/mbedtls" >/dev/null

echo "== ngtcp2 ($NGTCP2_REF)"
cmake -S "$WORK/ngtcp2" -B "$BUILD/ngtcp2" "${CMAKE_TARGET_ARGS[@]}" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DENABLE_LIB_ONLY=ON -DBUILD_TESTING=OFF -DENABLE_SHARED_LIB=OFF -DENABLE_STATIC_LIB=ON \
    -DENABLE_OPENSSL=OFF \
    -DCMAKE_C_FLAGS="$CMAKE_CFLAGS ${EXTRA_INC[*]}" >/dev/null
cmake --build "$BUILD/ngtcp2" -j "$JOBS" >/dev/null
cmake --install "$BUILD/ngtcp2" >/dev/null

compile() {  # <archive> <sources...>, with INCS set
    local lib=$1
    shift
    local objs=()
    for src in "$@"; do
        local obj
        obj="$BUILD/obj/$(basename "$lib" .a)-$(basename "$src" .c).o"
        mkdir -p "$BUILD/obj"
        # shellcheck disable=SC2086
        "$CC" "${INCS[@]}" "${EXTRA_INC[@]}" $CFLAGS -c "$src" -o "$obj"
        objs+=("$obj")
    done
    rm -f "$PREFIX/lib/$lib"
    "$AR" rcs "$PREFIX/lib/$lib" "${objs[@]}"
}

echo "== picotls (${PICOTLS_REF:0:8}) with the Mbed TLS backend"
P="$WORK/picotls"
cp -r "$P/include/picotls.h" "$P/include/picotls" "$PREFIX/include/"
INCS=(-I"$P/include")
CORE=("$P/lib/picotls.c" "$P/lib/hpke.c" "$P/lib/pembase64.c")
if [[ "$TARGET" == ti-r5f ]]; then
    CORE+=("$HERE/r5f-compat/zp_quic_compat.c")
fi
compile libpicotls-core.a "${CORE[@]}"
compile libpicotls-mbedtls.a "$P/lib/mbedtls.c"

echo "== ngtcp2_crypto_picotls on the Mbed TLS backend"
N="$WORK/ngtcp2"
INCS=(-I"$HERE/picotls-shim" -I"$N/lib/includes" -I"$BUILD/ngtcp2/lib/includes" -I"$N/lib"
      -I"$N/crypto/includes" -I"$BUILD/ngtcp2/crypto/includes" -I"$N/crypto" -I"$BUILD/ngtcp2"
      -I"$P/include" -DBUILDING_NGTCP2 -DHAVE_CONFIG_H)
compile libngtcp2_crypto_picotls_mbedtls.a "$N/crypto/picotls/picotls.c" "$N/crypto/shared.c"
cp "$N/crypto/includes/ngtcp2/ngtcp2_crypto.h" "$N/crypto/includes/ngtcp2/ngtcp2_crypto_picotls.h" \
    "$PREFIX/include/ngtcp2/"

mkdir -p "$PREFIX/share/zenoh-pico-quic"
{
    echo "# Generated by tools/quic/build-deps.sh $TARGET"
    echo "set(ZP_QUIC_DEPS_TARGET $TARGET)"
    printf 'set(ZP_QUIC_DEPS_DEFINITIONS'
    for d in "${DEFS[@]}"; do printf ' [[%s]]' "${d//\\/}"; done
    echo ')'
} > "$PREFIX/share/zenoh-pico-quic/deps.cmake"

echo "== Done: $PREFIX"
ls "$PREFIX/lib"/*.a
