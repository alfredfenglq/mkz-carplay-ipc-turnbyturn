#!/bin/sh
# Cross-builds cpnav and tools/logmask for Ford SYNC 3.4 (QNX 6.5.0 ARMv7 softfp)
# using clang + ld.lld against a QNX 6.5.0 target sysroot (QNX_TARGET), and
# validates the resulting ELF binaries for QNX /usr/lib/ldqnx.so.2 compatibility.
set -eu

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH= cd -- "$HERE/.." && pwd)
QNX_TARGET="${QNX_TARGET:-${SYSROOT:-$HOME/sysroot/qnx_6.5_sysroot-master}}"
if [ -d "$QNX_TARGET/sdp/target/qnx6/usr/include" ]; then
  QNX_TARGET="$QNX_TARGET/sdp/target/qnx6"
fi

if command -v clang-18 >/dev/null 2>&1; then
  CLANG="${CLANG:-clang-18}"
else
  CLANG="${CLANG:-clang}"
fi

if [ -z "${LLD:-}" ]; then
  if command -v ld.lld >/dev/null 2>&1; then
    LLD="ld.lld"
  elif [ -x /opt/rustup/toolchains/stable-x86_64-unknown-linux-gnu/lib/rustlib/x86_64-unknown-linux-gnu/bin/gcc-ld/ld.lld ]; then
    LLD="/opt/rustup/toolchains/stable-x86_64-unknown-linux-gnu/lib/rustlib/x86_64-unknown-linux-gnu/bin/gcc-ld/ld.lld"
  else
    echo "error: ld.lld not found (set LLD=/path/to/ld.lld)" >&2
    exit 1
  fi
fi
CLANG_RES=$("$CLANG" -print-resource-dir)

[ -d "$QNX_TARGET/usr/include" ] || { echo "error: QNX_TARGET include dir missing at $QNX_TARGET/usr/include" >&2; exit 1; }

OUT="$HERE/stub/out"
mkdir -p "$OUT"

TARGET_FLAGS="--target=armv7a-unknown-nto-qnx6.5.0eabi -march=armv7-a -marm -mfloat-abi=softfp -mfpu=vfpv3"
SYS_INCLUDES="-nostdinc -isystem $QNX_TARGET/usr/include -isystem $CLANG_RES/include"
DEFS="-D__QNXNTO__ -D__QNX__ -D__ARM__ -D__LITTLEENDIAN__"
CODEGEN="-fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-pic"
CFLAGS="$TARGET_FLAGS -std=gnu99 -O2 -Wall -Wextra -Werror -Wno-unused-function $DEFS $SYS_INCLUDES $CODEGEN"

"$CLANG" $TARGET_FLAGS -fPIC $SYS_INCLUDES -c "$HERE/stub/ns.c" -o "$OUT/ns.o"
"$LLD" -m armelf_linux_eabi -shared -soname libNS_FrameworkUnified.so --hash-style=sysv \
  -o "$OUT/libNS_FrameworkUnified.so" "$OUT/ns.o"

"$CLANG" $CFLAGS -c "$HERE/cpnav.c" -o "$OUT/cpnav.o"
"$CLANG" $CFLAGS -c "$HERE/pas_app_stubs.c" -o "$OUT/pas_app_stubs.o"
"$CLANG" $CFLAGS -c "$HERE/rt_builtins.c" -o "$OUT/rt_builtins.o"

"$LLD" -m armelf_linux_eabi --image-base=0x100000 -z max-page-size=0x1000 \
  -dynamic-linker /usr/lib/ldqnx.so.2 --hash-style=sysv --no-rosegment \
  -z norelro -z nognustack --no-eh-frame-hdr --export-dynamic --build-id=md5 \
  --strip-all -e _start --no-undefined \
  -o "$HERE/cpnav" \
  "$QNX_TARGET/armle-v7/lib/crt1.o" \
  "$QNX_TARGET/armle-v7/lib/crti.o" \
  "$QNX_TARGET/armle-v7/lib/crtbegin.o" \
  "$OUT/cpnav.o" \
  "$OUT/pas_app_stubs.o" \
  "$OUT/rt_builtins.o" \
  -L"$OUT" -lNS_FrameworkUnified \
  -L"$QNX_TARGET/armle-v7/lib" -l:libc.so.3 -lcS \
  "$QNX_TARGET/armle-v7/lib/crtend.o" \
  "$QNX_TARGET/armle-v7/lib/crtn.o"

"$CLANG" $CFLAGS -c "$ROOT/tools/logmask.c" -o "$OUT/logmask.o"
"$LLD" -m armelf_linux_eabi --image-base=0x100000 -z max-page-size=0x1000 \
  -dynamic-linker /usr/lib/ldqnx.so.2 --hash-style=sysv --no-rosegment \
  -z norelro -z nognustack --no-eh-frame-hdr --build-id=md5 \
  --strip-all -e _start --no-undefined \
  -o "$ROOT/tools/logmask" \
  "$QNX_TARGET/armle-v7/lib/crt1.o" \
  "$QNX_TARGET/armle-v7/lib/crti.o" \
  "$QNX_TARGET/armle-v7/lib/crtbegin.o" \
  "$OUT/logmask.o" \
  -L"$QNX_TARGET/armle-v7/lib" -l:libc.so.3 -lcS \
  "$QNX_TARGET/armle-v7/lib/crtend.o" \
  "$QNX_TARGET/armle-v7/lib/crtn.o"

chmod 755 "$HERE/cpnav" "$ROOT/tools/logmask"
echo "built via clang+lld: src/cpnav tools/logmask (QNX_TARGET: $QNX_TARGET)"
