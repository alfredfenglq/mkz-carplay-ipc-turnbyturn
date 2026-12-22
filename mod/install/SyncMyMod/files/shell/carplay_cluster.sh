#!/bin/sh
# CarPlay Cluster Directions (by EliAnt) - started at every boot by FMods' launcher.
# To pause it without uninstalling: create /fs/rwdata/fmods/mods/carplay_cluster/disabled
DIR=/fs/rwdata/fmods/mods/carplay_cluster
[ -f "$DIR/disabled" ] && exit 0
BIN=/fs/mp/apps/carplay_cluster/cpnav
LOG=/tmp/carplay_cluster.log
export LD_LIBRARY_PATH=/apps/lib:/fs/mp/apps/usr/lib:/fs/mp/usr/lib:$LD_LIBRARY_PATH

# Only one copy may run (two would send the cluster everything twice).
if pidin ar | awk '/apps\/carplay_cluster\/cpnav/ && !/awk/ {f=1} END {exit !f}'; then
  echo "[boot] $(date) - already running, not starting a second copy" >> "$LOG"
  exit 0
fi
echo "[boot] $(date)" >> "$LOG"

# Safety net: if this boot's iPhone settings lack route guidance, add it.
# (Normally it is already there from the patched template.)
f=/tmp/iap2_device.cfg
i=0; while [ ! -f "$f" ] && [ $i -lt 60 ]; do sleep 1; i=$((i+1)); done
if [ ! -f "$f" ]; then
  echo "[boot] $f not found after 60 s" >> "$LOG"
elif ! grep -q '^\[guidance\]' "$f"; then
  cat >> "$f" <<'CFG'

[gdisplay]
component=name::Instrument Cluster,maxcrn::64,maxdn::64,maxamrn::64,maxmd::64,maxgmc::5

[guidance]
enable=yes
component=1
CFG
  echo "[boot] added guidance to $f (template not picked up; replug iPhone if it was already connected)" >> "$LOG"
else
  echo "[boot] guidance already enabled" >> "$LOG"
fi

# Hybrid-cluster fix: the bridge reads SYNC's own CarPlay status (read-only) from
# MM_ProjectionService, so it can always put it back exactly. Without the pid it skips the fix.
ps_pid() { pidin ar | awk '/MM_ProjectionService/ && !/awk/ {print $1; exit}'; }

# Run the bridge; restart it a few times if it ever stops.
n=0
while [ $n -lt 5 ]; do
  i=0; CPNAV_PS_PID=$(ps_pid)
  while [ -z "$CPNAV_PS_PID" ] && [ $i -lt 60 ]; do sleep 2; i=$((i+2)); CPNAV_PS_PID=$(ps_pid); done
  export CPNAV_PS_PID
  echo "[boot] projection service pid=${CPNAV_PS_PID:-not found}" >> "$LOG"
  "$BIN" "$LOG" --run 0
  n=$((n+1)); echo "[boot] bridge stopped, restart $n" >> "$LOG"
  sleep 15
done
