#!/bin/sh
# BRIDGE TEST v6b with cluster-program logging: approach view (unit 4), distance to destination, arrival screen. Temporary. Everything happens in RAM (/tmp):
# switching the car off and on undoes it. Nothing is installed on SYNC.
PATH=/fs/rwdata/dev:/fs/mp/usr/bin:$PATH
POPUP=/tmp/popup.txt
SELF_DIR=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
case "$SELF_DIR" in
  /fs/usb*/SyncMyMod) USB="$SELF_DIR" ;;
  *) USB=""
     for m in /fs/usb*; do [ -f "$m/SyncMyMod/autoinstall.sh" ] && { USB="$m/SyncMyMod"; break; }; done
     [ -n "$USB" ] || USB=/fs/usb0/SyncMyMod ;;
esac
N=1; while [ -d "$USB/record_$N" ]; do N=$((N+1)); done
OUT="$USB/record_$N"; mkdir -p "$OUT"
LOG="$OUT/run.log"
log()   { echo "[$(date +%H:%M:%S)] $1" >> "$LOG"; }
popup() { log "POPUP: $1"; echo "$1" > "$POPUP"; utserviceutility popup "$POPUP" >/dev/null 2>&1; }
# run a command but kill it if it takes longer than $1 seconds
wd() { T=$1; shift; "$@" & WP=$!; ( sleep $T; kill $WP 2>/dev/null ) & WW=$!; wait $WP; WRC=$?; kill $WW 2>/dev/null; return $WRC; }

log "v6b started"
popup "Bridge test v6 started. Please wait about 20 seconds for the next message."

# 1. route-guidance settings in RAM (same as the RG test)
f=/tmp/iap2_device.cfg
if [ -f "$f" ] && ! grep -q '^\[guidance\]' "$f"; then
  cat >> "$f" <<'CFG'

[gdisplay]
component=name::Instrument Cluster,maxcrn::64,maxdn::64,maxamrn::64,maxmd::64,maxgmc::5

[guidance]
enable=yes
component=1
CFG
  log "patched $f"
fi

# 2. bridge program into RAM
cp "$USB/cpnav" /tmp/cpnav && chmod 755 /tmp/cpnav
export LD_LIBRARY_PATH=/apps/lib:/fs/mp/apps/usr/lib:/fs/mp/usr/lib:$LD_LIBRARY_PATH
ldd /tmp/cpnav > "$OUT/ldd.txt" 2>&1
# start-up check: cpnav with no mode just starts, logs and exits 0
wd 10 /tmp/cpnav "$OUT/cpnav.log" >> "$LOG" 2>&1
RC=$?
log "start-up check exit $RC"
if [ "$RC" -ne 0 ]; then
  sloginfo > "$OUT/sloginfo.txt" 2>&1; sync
  popup "Recording STOPPED: the bridge program could not start. Remove USB and send the record folder."
  rm -f /tmp/cpnav; exit 0
fi

# 3. continuous copy of SYNC's log onto the stick
sloginfo > "$OUT/slog_start.txt" 2>&1
sloginfo -w > "$OUT/slog_live.txt" 2>&1 &
SLOGPID=$!
sleep 2
if kill -0 $SLOGPID 2>/dev/null; then
  log "sloginfo -w running ($SLOGPID)"
else
  log "sloginfo -w not supported, using periodic dumps"
  ( i=1; while [ ! -f /tmp/rec_stop ]; do sleep 30; sloginfo > "$OUT/slog_dump_$i.txt" 2>&1; i=$((i+1)); done ) &
  SLOGPID=$!
fi

# 4. switch on the cluster program's detailed logging (RAM only)
cp "$USB/logmask" /tmp/logmask && chmod 755 /tmp/logmask
CPID=$(pidin ar | awk '/VS_ClusterProxyServer/ && !/awk/ {print $1; exit}')
log "cluster proxy pid=$CPID"
MASKON=0
if [ -n "$CPID" ]; then
  /tmp/logmask "$CPID" on /tmp/logmask.save >> "$LOG" 2>&1 && MASKON=1
fi
log "logging on: $MASKON"

# 4b. self-check before the drive: send 3 s of test arrows through the cluster
#     program and confirm it now writes its detailed lines into the log
T0=$(date +%H:%M:%S)
wd 15 /tmp/cpnav "$OUT/cpnav.log" --demo 3 >> "$LOG" 2>&1
sleep 2
# count cluster-program lines stamped at or after the test start (the buffer is full, so totals don't work)
NEW=$(sloginfo 2>/dev/null | grep "VS_CLUSTER_PROXY" | awk -v t="$T0" '$3 >= t' | wc -l)
NEW=$((NEW + 0))
CAP=$(cat "$OUT"/slog_* 2>/dev/null | wc -l)
log "self-check: new cluster lines=$NEW, stick log lines=$CAP, since $T0, mask=$MASKON"
if [ "$MASKON" != 1 ] || [ "$NEW" -lt 5 ]; then
  [ "$MASKON" = 1 ] && /tmp/logmask "$CPID" restore /tmp/logmask.save >> "$LOG" 2>&1
  touch /tmp/rec_stop; kill $SLOGPID 2>/dev/null
  sloginfo > "$OUT/sloginfo.txt" 2>&1
  rm -f /tmp/cpnav /tmp/logmask /tmp/logmask.save /tmp/rec_stop; sync
  popup "Check FAILED: logging did not switch on. No need to drive. Remove USB and send the record folder."
  exit 0
fi
popup "Check PASSED ($NEW log lines). Next message will start part 1."
sleep 8

# 5. part 1: bridge demo (parked)
popup "Bridge test v6 1/2: parked, iPhone unplugged. Watch the CLUSTER for 60 s: right turn onto TEST ST, then destination and arrival."
sleep 5
wd 90 /tmp/cpnav "$OUT/cpnav.log" --demo 60 >> "$LOG" 2>&1
log "demo exit $?"

# 6. part 2: CarPlay through the bridge
popup "Bridge test v6 2/2: plug in iPhone, start Apple Maps and drive a few turns, ideally to arrival. 6 minutes."
wd 400 /tmp/cpnav "$OUT/cpnav.log" --run 360 >> "$LOG" 2>&1
log "live exit $?"

# 8. put logging back, collect, tidy up
[ "$MASKON" = 1 ] && /tmp/logmask "$CPID" restore /tmp/logmask.save >> "$LOG" 2>&1
log "logging restored"
touch /tmp/rec_stop
sleep 2
kill $SLOGPID 2>/dev/null
sloginfo > "$OUT/sloginfo.txt" 2>&1
cat /pps/services/multimedia/ipod-cp/guidance > "$OUT/guidance_last.txt" 2>&1
pidin ar > "$OUT/procs.txt" 2>&1
rm -f /tmp/cpnav /tmp/logmask /tmp/logmask.save /tmp/rec_stop
sync
popup "Bridge test v6 DONE. Remove USB. Switch the car off and on to return to normal."
exit 0
