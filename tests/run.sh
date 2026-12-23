#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc=${CC:-cc}
flags="-std=gnu99 -Wall -Wextra -Werror -pthread ${CFLAGS:-}"
$cc $flags -Wno-unused-parameter tests/index.c src/stub/ns.c -o "$tmp/index"
$cc $flags tests/live.c -o "$tmp/live"
"$tmp/index"
$cc $flags -Wno-unused-function tests/projection.c -o "$tmp/projection"
"$tmp/projection"
"$tmp/live" "$tmp/log"
test -s "$tmp/log.1"
test "$(wc -c < "$tmp/log.1")" -lt 501000
grep -q 'rotation test 39999 ' "$tmp/log"
# Simulated long routes (issue #3): no wrong arrow with DistanceRemaining
# exact, rounded or missing.
$cc $flags -O2 tests/coverage.c -o "$tmp/coverage"
for remaining in exact coarse none; do
    COVERAGE_REMAINING=$remaining "$tmp/coverage" -q
done

# MKZ China 434E tests (dual transport, 0x4005 clear/aa/off, UTF-8, AMap+Baidu auto, VCPS ELF, builtins)
$cc $flags -Wno-unused-function tests/mkz_cn_tests.c -o "$tmp/mkz_cn_tests"
vcps_bin=""
if [ -f firmware/sync3_mkz_bundle.zip ]; then
    python3 -c 'import zipfile, sys; z=zipfile.ZipFile("firmware/sync3_mkz_bundle.zip"); open(sys.argv[1],"wb").write(z.read("apps/VS_ClusterProxyServer"))' "$tmp/VS_ClusterProxyServer"
    vcps_bin="$tmp/VS_ClusterProxyServer"
fi
"$tmp/mkz_cn_tests" "$tmp/pps_dump.log" "$vcps_bin"

# Host build warning check on tools/logmask.c
$cc -std=gnu99 -Wall -Wextra -Werror tools/logmask.c -o "$tmp/logmask_host"

# Python QNX6 extractor unit tests
if [ -f tests/test_extract_sync3_apps.py ]; then
    PYTHONPATH=tools python3 -m unittest discover -s tests -p "test_*.py"
fi

for shfile in \
    src/build.sh \
    src/build_qnx_clang.sh \
    mod/mkz-ram-test/SyncMyMod/autoinstall.sh \
    mod/install/SyncMyMod/autoinstall.sh \
    mod/install/SyncMyMod/files/shell/carplay_cluster.sh \
    mod/uninstall/SyncMyMod/autoinstall.sh \
    tools/status-check/SyncMyMod/autoinstall.sh; do
    sh -n "$shfile"
done

if [ "$#" -gt 0 ]; then
    # JaNeinHub's issue #2 attachment, unpacked outside the tree.
    $cc $flags -Isrc "$1/patch/test_rb.c" -o "$tmp/test_rb"
    "$tmp/test_rb"
fi
