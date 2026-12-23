#!/bin/sh
# Builds the bridge (cpnav) and logmask for SYNC 3 (QNX 6.5, ARMv7 softfp).
# Supports:
#   1. arm-fmods-nto-qnx6.5.0eabi-gcc on PATH;
#   2. clang + ld.lld via src/build_qnx_clang.sh when QNX_TARGET is set;
#   3. Docker image tracedgod/arm-fmods-nto-qnx6.5.0-eabi:gcc-11.2.0 (used in GitHub Actions CI).
set -eu
SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd)

if ! command -v arm-fmods-nto-qnx6.5.0eabi-gcc >/dev/null 2>&1; then
    if [ -n "${QNX_TARGET:-}" ] && [ -d "${QNX_TARGET}/usr/include" ]; then
        exec sh "$SCRIPT_DIR/build_qnx_clang.sh"
    fi
    if command -v docker >/dev/null 2>&1; then
        IMAGE=${QNX_DOCKER_IMAGE:-tracedgod/arm-fmods-nto-qnx6.5.0-eabi:gcc-11.2.0}
        echo "arm-fmods-nto-qnx6.5.0eabi-gcc not on host PATH; building via Docker ($IMAGE)..."
        exec docker run --rm -u "$(id -u):$(id -g)" \
            -v "$REPO_ROOT:/work" -w /work \
            "$IMAGE" sh src/build.sh
    fi
    echo "error: arm-fmods-nto-qnx6.5.0eabi-gcc not found, QNX_TARGET unset, and docker unavailable" >&2
    exit 1
fi

CC=arm-fmods-nto-qnx6.5.0eabi-gcc
STRIP=arm-fmods-nto-qnx6.5.0eabi-strip
PRINTED_SYSROOT=$($CC -print-sysroot 2>/dev/null || true)
if [ -z "${SYSROOT:-}" ]; then
    if [ -n "$PRINTED_SYSROOT" ] && [ -d "$PRINTED_SYSROOT" ]; then
        SYSROOT="$PRINTED_SYSROOT"
    else
        SYSROOT="$HOME/sysroot/qnx_6.5_sysroot-master"
    fi
fi

cd "$SCRIPT_DIR"
mkdir -p stub/out
# link-time stand-in for Ford's libNS_FrameworkUnified.so (the real one is on the car)
$CC --sysroot="$SYSROOT" -shared -fPIC -Wl,-soname,libNS_FrameworkUnified.so \
    -o stub/out/libNS_FrameworkUnified.so stub/ns.c
$CC -std=gnu99 -O2 -Wall -Wextra -Wno-unused-function --sysroot="$SYSROOT" \
    -o cpnav cpnav.c pas_app_stubs.c \
    -Lstub/out -lNS_FrameworkUnified -static-libgcc -Wl,--export-dynamic
$STRIP cpnav
$CC -std=gnu99 -O2 -Wall -Wextra --sysroot="$SYSROOT" \
    -o ../tools/logmask ../tools/logmask.c
$STRIP ../tools/logmask
echo "built: src/cpnav tools/logmask (sysroot: $SYSROOT)"
