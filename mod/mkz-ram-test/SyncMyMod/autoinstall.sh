#!/bin/sh
# 2017 Lincoln MKZ (China 434E, SYNC 3.4) Pure-RAM CarPlay Cluster Test & PPS Recorder
# Based on "CarPlay Cluster Directions" by EliAnt (MIT + Non-Commercial EULA).
#
# 100% RAM-ONLY (/tmp): NEVER calls remount_rw.sh and NEVER modifies /fs/mp or /fs/rwdata.
# Switching ignition off/on returns SYNC to 100% stock state.

PATH=/fs/rwdata/dev:/fs/mp/usr/bin:/bin:/usr/bin:$PATH
POPUP=/tmp/mkz_popup.txt

SELF_DIR=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
case "$SELF_DIR" in
  /fs/usb*/SyncMyMod) USB="$SELF_DIR" ;;
  *) USB=""
     for m in /fs/usb*; do
       [ -f "$m/SyncMyMod/autoinstall.sh" ] && { USB="$m/SyncMyMod"; break; }
     done
     [ -n "$USB" ] || USB=/fs/usb0/SyncMyMod ;;
esac

FILES_DIR="$USB/files"
[ -f "$FILES_DIR/cpnav" ] || FILES_DIR="$USB"

N=1
while [ -d "$USB/record_$N" ]; do N=$((N + 1)); done
OUT="$USB/record_$N"
mkdir -p "$OUT"
LOG="$OUT/run.log"

log()   { echo "[$(date +%H:%M:%S)] $1" >> "$LOG" 2>/dev/null; }
popup() { log "POPUP: $1"; echo "$1" > "$POPUP"; utserviceutility popup "$POPUP" >/dev/null 2>&1; }
size()  { ls -l "$1" 2>/dev/null | awk '{print $5}'; }
wd() {
  T=$1; shift
  "$@" &
  WP=$!
  ( sleep "$T"; kill "$WP" 2>/dev/null ) &
  WW=$!
  wait "$WP"
  WRC=$?
  kill "$WW" 2>/dev/null
  return "$WRC"
}

MASKON=0
CPID=""
SLOGPID=""
SYNCPID=""
CLEANED=0
cleanup() {
  [ "$CLEANED" = "1" ] && return
  CLEANED=1
  touch /tmp/mkz_rec_stop
  [ -n "$SYNCPID" ] && kill "$SYNCPID" 2>/dev/null
  if [ "$MASKON" = "1" ] && [ -n "$CPID" ] && [ -x /tmp/logmask ]; then
    /tmp/logmask "$CPID" restore /tmp/logmask.save >> "$LOG" 2>&1
    MASKON=0
    log "logmask restored"
  fi
  [ -f /tmp/mkz_cpnav_live.log ] && cp -f /tmp/mkz_cpnav_live.log "$OUT/cpnav_live.log" 2>/dev/null
  [ -f /tmp/mkz_pps_raw.log ] && cp -f /tmp/mkz_pps_raw.log "$OUT/pps_raw.log" 2>/dev/null
  [ -n "$SLOGPID" ] && kill "$SLOGPID" 2>/dev/null
  sloginfo > "$OUT/slog_end.txt" 2>&1
  ls -l /pps/services/multimedia/ipod-cp/ > "$OUT/ipodcp_listing.txt" 2>&1
  cat /pps/services/multimedia/ipod-cp/guidance > "$OUT/pps_guidance_last.txt" 2>&1
  cat /pps/services/multimedia/ipod-cp/guidance_maneuver > "$OUT/pps_maneuver_last.txt" 2>&1
  pidin ar > "$OUT/procs_end.txt" 2>&1
  rm -f /tmp/cpnav /tmp/logmask /tmp/logmask.save /tmp/mkz_rec_stop \
        /tmp/mkz_cpnav_live.log /tmp/mkz_pps_raw.log "$POPUP"
  sync; sync
}
trap cleanup EXIT INT TERM

# Defaults (auto AMap + Baidu + Apple, direct-gal 0x4007, 0x4005 aa arbitration)
TRANSPORT="direct-gal"
PROJ_MODE="aa"
NAV_PROFILE="auto"
RUN_DUAL_DEMO=1
DEMO_SECS=25
RUN_SECS=600

if [ -f "$USB/test_mode.cfg" ]; then
  tr -d '\r' < "$USB/test_mode.cfg" > /tmp/mkz_test_cfg.$$ 2>/dev/null
  # shellcheck disable=SC1090
  [ -s /tmp/mkz_test_cfg.$$ ] && . /tmp/mkz_test_cfg.$$
  rm -f /tmp/mkz_test_cfg.$$
  cp "$USB/test_mode.cfg" "$OUT/test_mode_used.cfg" 2>/dev/null
fi

log "===== MKZ 434E Pure-RAM Test started (record_$N) ====="
log "config: TRANSPORT=$TRANSPORT PROJ_MODE=$PROJ_MODE NAV_PROFILE=$NAV_PROFILE RUN_DUAL_DEMO=$RUN_DUAL_DEMO DEMO_SECS=$DEMO_SECS RUN_SECS=$RUN_SECS"
log "uname: $(uname -a 2>&1)"
[ -f /fs/mp/Version.inf ] && cp /fs/mp/Version.inf "$OUT/Version.inf" 2>/dev/null

for p in /fs/mp/apps/VS_ClusterProxyServer /fs/mp/apps/MM_ProjectionService /fs/mp/apps/MM_GalService /fs/mp/lib/dll/ipod-drvr-iap2.so; do
  if [ -f "$p" ]; then
    log "$p: size $(size "$p") cksum $(cksum "$p" 2>&1 | awk '{print $1}')"
  else
    log "$p: missing"
  fi
done
pidin ar > "$OUT/procs_start.txt" 2>&1

if [ ! -f "$FILES_DIR/cpnav" ]; then
  popup "[MKZ Test 错误] U盘缺少 files/cpnav 程序，请重新解压完整测试包。"
  exit 0
fi

if pidin ar 2>/dev/null | awk '/apps\/carplay_cluster\/cpnav/ && !/awk/ {f=1} END {exit !f}'; then
  log "installed cpnav already running; refusing duplicate instance"
  popup "[MKZ Test 提示] 检测到正式版 cpnav 正在运行，请先暂停或卸载正式版后再运行纯内存测试棒。"
  exit 0
fi

# Stop any previous /tmp/cpnav left running in this ignition cycle
for oldp in $(pidin ar 2>/dev/null | awk '/\/tmp\/cpnav/ && !/awk/ {print $1}'); do
  kill "$oldp" 2>/dev/null
  log "stopped previous /tmp/cpnav pid=$oldp"
done

popup "[MKZ 纯内存测试启动] 零磁盘写入模式。请暂时不要插 iPhone（若已插请先拔下），约 8 秒后开始仪表自检..."

# 1. Enable CarPlay RouteGuidance + 252-byte UTF-8 Chinese limits in RAM (/tmp/iap2_device.cfg)
IAP2_RAM=/tmp/iap2_device.cfg
i=0
while [ ! -f "$IAP2_RAM" ] && [ "$i" -lt 20 ]; do sleep 1; i=$((i + 1)); done
if [ -f "$IAP2_RAM" ]; then
  cp "$IAP2_RAM" "$OUT/iap2_device_before.cfg" 2>/dev/null
  if ! grep -q '^\[guidance\]' "$IAP2_RAM"; then
    cat >> "$IAP2_RAM" <<'CFG'

[gdisplay]
component=name::Instrument Cluster,maxcrn::252,maxdn::252,maxamrn::252,maxmd::252,maxgmc::5

[guidance]
enable=yes
component=1
CFG
    log "patched $IAP2_RAM with 252-byte UTF-8 gdisplay + guidance"
  else
    sed 's/maxcrn::64,maxdn::64,maxamrn::64,maxmd::64/maxcrn::252,maxdn::252,maxamrn::252,maxmd::252/g' "$IAP2_RAM" > /tmp/iap2_upg.$$ \
      && mv -f /tmp/iap2_upg.$$ "$IAP2_RAM"
    rm -f /tmp/iap2_upg.$$
    log "$IAP2_RAM already had [guidance]; ensured 252-byte limits"
  fi
  cp "$IAP2_RAM" "$OUT/iap2_device_after.cfg" 2>/dev/null
else
  log "WARNING: $IAP2_RAM not found"
fi

# 2. Stage cpnav into RAM and verify startup / shared libraries
cp "$FILES_DIR/cpnav" /tmp/cpnav && chmod 755 /tmp/cpnav
export LD_LIBRARY_PATH=/apps/lib:/fs/mp/apps/usr/lib:/fs/mp/usr/lib:$LD_LIBRARY_PATH
ldd /tmp/cpnav > "$OUT/ldd_cpnav.txt" 2>&1

CPNAV_PS_PID=$(pidin ar 2>/dev/null | awk '/MM_ProjectionService/ && !/awk/ {print $1; exit}')
export CPNAV_PS_PID
log "MM_ProjectionService pid=${CPNAV_PS_PID:-not found}"

wd 10 /tmp/cpnav "$OUT/cpnav_bootcheck.log" --transport "$TRANSPORT" --proj-mode "$PROJ_MODE" --nav-profile "$NAV_PROFILE" >> "$LOG" 2>&1
RC=$?
log "cpnav startup self-check exit=$RC"
if [ "$RC" -ne 0 ]; then
  sloginfo > "$OUT/sloginfo_error.txt" 2>&1
  popup "[MKZ Test 停止] cpnav 启动自检失败 (exit=$RC)，请拔下 U 盘并回传 SyncMyMod/record_$N 目录。"
  exit 0
fi

# 3. Start background slog capture onto USB stick
rm -f /tmp/mkz_rec_stop
sloginfo > "$OUT/slog_start.txt" 2>&1
sloginfo -w > "$OUT/slog_live.txt" 2>&1 &
SLOGPID=$!
sleep 2
if kill -0 "$SLOGPID" 2>/dev/null; then
  log "sloginfo -w running (pid=$SLOGPID)"
else
  log "sloginfo -w unsupported; falling back to 20s periodic dumps"
  ( k=1; while [ ! -f /tmp/mkz_rec_stop ]; do sleep 20; sloginfo > "$OUT/slog_dump_$k.txt" 2>&1; k=$((k + 1)); done ) &
  SLOGPID=$!
fi

# 4. Enable VS_ClusterProxyServer verbose logging in RAM (verified dynamically via ELF .dynsym)
CPID=$(pidin ar 2>/dev/null | awk '/VS_ClusterProxyServer/ && !/awk/ {print $1; exit}')
log "VS_ClusterProxyServer pid=${CPID:-not found}"
if [ -n "$CPID" ] && [ -f "$FILES_DIR/logmask" ]; then
  cp "$FILES_DIR/logmask" /tmp/logmask && chmod 755 /tmp/logmask
  if /tmp/logmask "$CPID" on /tmp/logmask.save >> "$LOG" 2>&1; then
    MASKON=1
  fi
fi
log "VS_ClusterProxyServer logmask active=$MASKON (non-blocking)"

# 5. Optional 2-stage parked visual comparison on MKZ 10.1-inch cluster
if [ "$RUN_DUAL_DEMO" = "1" ]; then
  DEMO_WD=$((DEMO_SECS + 20))
  popup "[MKZ 测试 1/3] 驻车演示 A (${DEMO_SECS}秒, 勿插手机): 直连 0x4007 (direct-gal) 通道。请观察仪表: 右转(人民中路/近景放大) -> 环岛左转(长安街) -> 到达(林肯中心)。"
  sleep 4
  wd "$DEMO_WD" /tmp/cpnav "$OUT/cpnav_demo_direct_gal.log" \
    --transport direct-gal --proj-mode off --nav-profile auto --demo "$DEMO_SECS" >> "$LOG" 2>&1
  log "demo A (direct-gal) exit=$?"
  sync
  sleep 3

  popup "[MKZ 测试 2/3] 驻车演示 B (${DEMO_SECS}秒, 勿插手机): 纯原厂导航 0x5002 (native) 通道对照。请观察仪表箭头、中文路名与到达画面表现。"
  sleep 4
  wd "$DEMO_WD" /tmp/cpnav "$OUT/cpnav_demo_native.log" \
    --transport native --proj-mode off --nav-profile auto --demo "$DEMO_SECS" >> "$LOG" 2>&1
  log "demo B (native) exit=$?"
  sync
  sleep 3
fi

# 6. Live CarPlay AMap / Baidu Maps session + RAM-buffered periodic USB sync
LIVE_WD=$((RUN_SECS + 45))
MINS=$((RUN_SECS / 60))
CPNAV_PS_PID=$(pidin ar 2>/dev/null | awk '/MM_ProjectionService/ && !/awk/ {print $1; exit}')
export CPNAV_PS_PID

rm -f /tmp/mkz_cpnav_live.log /tmp/mkz_pps_raw.log
( while [ ! -f /tmp/mkz_rec_stop ]; do
    sleep 15
    [ -f /tmp/mkz_cpnav_live.log ] && cp -f /tmp/mkz_cpnav_live.log "$OUT/cpnav_live.log" 2>/dev/null
    [ -f /tmp/mkz_pps_raw.log ] && cp -f /tmp/mkz_pps_raw.log "$OUT/pps_raw.log" 2>/dev/null
    sync
  done ) &
SYNCPID=$!

popup "[MKZ 测试 3/3] 实车 CarPlay 联调 (${MINS}分钟, ${TRANSPORT}+${PROJ_MODE}, 高德+百度自动识别): 请现在将 iPhone 插入另一 USB 口连接 CarPlay 发起导航，期间请勿拔出 U 盘！"
wd "$LIVE_WD" /tmp/cpnav /tmp/mkz_cpnav_live.log \
  --transport "$TRANSPORT" --proj-mode "$PROJ_MODE" --nav-profile "$NAV_PROFILE" \
  --dump-pps /tmp/mkz_pps_raw.log --run "$RUN_SECS" >> "$LOG" 2>&1
log "live run exit=$?"

cleanup
popup "[MKZ 纯内存测试完成] 日志与高德/百度 PPS 样本已保存至 U 盘 SyncMyMod/record_${N}。现在可拔下 U 盘（熄火重启即 100% 恢复原厂状态）。"
exit 0
