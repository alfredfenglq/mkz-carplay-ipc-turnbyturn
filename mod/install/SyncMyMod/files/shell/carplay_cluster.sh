#!/bin/sh
# CarPlay Cluster Directions (by EliAnt, China 434E / Lincoln MKZ Edition) - started at every boot by FMods.
# To pause it without uninstalling: create /fs/rwdata/fmods/mods/carplay_cluster/disabled
# To switch channel/profile without touching /fs/mp: edit /fs/rwdata/fmods/mods/carplay_cluster/config.cfg
DIR=/fs/rwdata/fmods/mods/carplay_cluster
[ -f "$DIR/disabled" ] && exit 0
BIN=/fs/mp/apps/carplay_cluster/cpnav
LOG=/tmp/carplay_cluster.log
export LD_LIBRARY_PATH=/apps/lib:/fs/mp/apps/usr/lib:/fs/mp/usr/lib:$LD_LIBRARY_PATH

CPNAV_TRANSPORT=direct-gal
CPNAV_PROJ_MODE=aa
CPNAV_NAV_PROFILE=auto
if [ -f "$DIR/config.cfg" ]; then
  tr -d '\r' < "$DIR/config.cfg" > /tmp/cpnav_cfg.$$ 2>/dev/null
  # shellcheck disable=SC1090
  [ -s /tmp/cpnav_cfg.$$ ] && . /tmp/cpnav_cfg.$$
  rm -f /tmp/cpnav_cfg.$$
fi
export CPNAV_TRANSPORT CPNAV_PROJ_MODE CPNAV_NAV_PROFILE

# Only one copy may run (two would send the cluster everything twice).
if pidin ar | awk '/apps\/carplay_cluster\/cpnav/ && !/awk/ {f=1} END {exit !f}'; then
  echo "[boot] $(date) - already running, not starting a second copy" >> "$LOG"
  exit 0
fi
echo "[boot] $(date) transport=$CPNAV_TRANSPORT proj=$CPNAV_PROJ_MODE profile=$CPNAV_NAV_PROFILE" >> "$LOG"

# Safety net: if this boot's iPhone settings lack route guidance, add 252-byte UTF-8 gdisplay + guidance.
f=/tmp/iap2_device.cfg
i=0; while [ ! -f "$f" ] && [ $i -lt 60 ]; do sleep 1; i=$((i+1)); done
if [ ! -f "$f" ]; then
  echo "[boot] $f not found after 60 s" >> "$LOG"
elif ! grep -q '^\[guidance\]' "$f"; then
  cat >> "$f" <<'CFG'

[gdisplay]
component=name::Instrument Cluster,maxcrn::252,maxdn::252,maxamrn::252,maxmd::252,maxgmc::5

[guidance]
enable=yes
component=1
CFG
  echo "[boot] added guidance to $f (template not picked up; replug iPhone if it was already connected)" >> "$LOG"
else
  echo "[boot] guidance already enabled" >> "$LOG"
fi

# Read-only MM_ProjectionService PID lookup for 0x4005 status restoration.
ps_pid() { pidin ar | awk '/MM_ProjectionService/ && !/awk/ {print $1; exit}'; }

# Run the bridge; restart it a few times if it ever stops.
n=0
while [ $n -lt 5 ]; do
  i=0; CPNAV_PS_PID=$(ps_pid)
  while [ -z "$CPNAV_PS_PID" ] && [ $i -lt 60 ]; do sleep 2; i=$((i+2)); CPNAV_PS_PID=$(ps_pid); done
  export CPNAV_PS_PID
  echo "[boot] projection service pid=${CPNAV_PS_PID:-not found}" >> "$LOG"
  "$BIN" "$LOG" --transport "$CPNAV_TRANSPORT" --proj-mode "$CPNAV_PROJ_MODE" --nav-profile "$CPNAV_NAV_PROFILE" --run 0
  n=$((n+1)); echo "[boot] bridge stopped, restart $n" >> "$LOG"
  sleep 15
done
