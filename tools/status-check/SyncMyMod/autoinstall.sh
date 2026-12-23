#!/bin/sh
# CarPlay Cluster Directions - status check (READ-ONLY, about 20 s). Copies the mod's log, the
# current iPhone guidance state and this SYNC's software details to status_N on the stick.
# Changes nothing. Run it while CarPlay navigation is guiding and the problem is showing.
# Note: the files include your destination and street names - share them privately.
PATH=/fs/rwdata/dev:/fs/mp/usr/bin:$PATH
POPUP=/tmp/popup.txt
SELF_DIR=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
case "$SELF_DIR" in
  /fs/usb*/SyncMyMod) USB="$SELF_DIR" ;;
  *) USB=""; for m in /fs/usb*; do [ -f "$m/SyncMyMod/autoinstall.sh" ] && { USB="$m/SyncMyMod"; break; }; done
     [ -n "$USB" ] || USB=/fs/usb0/SyncMyMod ;;
esac
N=1; while [ -d "$USB/status_$N" ]; do N=$((N+1)); done
OUT="$USB/status_$N"; mkdir -p "$OUT"
popup() { echo "$1" > "$POPUP"; utserviceutility popup "$POPUP" >/dev/null 2>&1; }
date > "$OUT/time.txt"
cp /tmp/carplay_cluster.log "$OUT/installed_mod_log.txt" 2>"$OUT/errors.txt"
[ ! -f /tmp/carplay_cluster.log.1 ] || cp /tmp/carplay_cluster.log.1 "$OUT/installed_mod_log.1.txt" 2>>"$OUT/errors.txt"
cp /tmp/iap2_device.cfg "$OUT/iap2_device.cfg" 2>>"$OUT/errors.txt"
grep -n "CARPLAY_CLUSTER" /fs/mp/etc/mm/iap2_device_static.cfg > "$OUT/template_check.txt" 2>&1
ls -l /fs/mp/scripts/fmods/ /fs/mp/apps/carplay_cluster/ /fs/rwdata/fmods/mods/carplay_cluster/ > "$OUT/mod_files.txt" 2>&1
ls -l /pps/services/multimedia/ipod-cp/ > "$OUT/ipodcp_listing.txt" 2>&1
cat /pps/services/multimedia/ipod-cp/guidance > "$OUT/guidance.txt" 2>&1
cat /pps/services/multimedia/ipod-cp/guidance_maneuver > "$OUT/guidance_maneuver.txt" 2>&1
pidin ar > "$OUT/procs.txt" 2>&1
{ echo "system: $(uname -a 2>&1)"
  for p in /fs/mp/apps/MM_ProjectionService /fs/mp/apps/VS_ClusterProxyServer /fs/mp/apps/MM_GalService; do
    echo "$p: size $(ls -l "$p" 2>/dev/null | awk '{print $5}') cksum $(cksum "$p" 2>&1 | awk '{print $1}')"
  done
  grep "MODS_TOOLS" /fs/rwdata/dev/mods_tools.txt 2>&1
  grep -h "cpnav start" /tmp/carplay_cluster.log.1 /tmp/carplay_cluster.log 2>/dev/null | tail -1; } > "$OUT/sync_details.txt" 2>&1
sloginfo > "$OUT/sloginfo.txt" 2>&1
sync
popup "Status check DONE. You can remove the USB stick."
exit 0
