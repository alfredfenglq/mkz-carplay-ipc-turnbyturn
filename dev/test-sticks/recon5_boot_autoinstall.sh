#!/bin/sh
# Recon 5 (READ-ONLY): how SYNC starts things at boot and who builds the iPhone
# config, so the bridge can be installed permanently. Copies scripts and config
# text only (no Wi-Fi or account files). Nothing on SYNC is changed.
PATH=/fs/rwdata/dev:/fs/mp/usr/bin:$PATH
POPUP=/tmp/popup.txt
SELF_DIR=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
case "$SELF_DIR" in
  /fs/usb*/SyncMyMod) USB="$SELF_DIR" ;;
  *) USB=""
     for m in /fs/usb*; do [ -f "$m/SyncMyMod/autoinstall.sh" ] && { USB="$m/SyncMyMod"; break; }; done
     [ -n "$USB" ] || USB=/fs/usb0/SyncMyMod ;;
esac
N=1; while [ -d "$USB/boot_$N" ]; do N=$((N+1)); done
OUT="$USB/boot_$N"; mkdir -p "$OUT/files"
LOG="$OUT/run.log"
log()   { echo "[$(date +%H:%M:%S)] $1" >> "$LOG"; }
popup() { log "POPUP: $1"; echo "$1" > "$POPUP"; utserviceutility popup "$POPUP" >/dev/null 2>&1; }
cpf() { [ -f "$1" ] || return; D="$OUT/files$(dirname "$1")"; mkdir -p "$D"; cp "$1" "$D/" 2>>"$LOG"; }

popup "Recon 5 running (about 1 min). No phone needed. Wait for DONE."

# boot scripts and launch config
for d in /etc /etc/scripts /fs/mp/scripts /fs/mp/scripts/launch /fs/mp/scripts/fmods /fs/mp/etc/usblauncher /proc/boot \
         /fs/rwdata/dev /fs/rwdata/dev/scripts /fs/rwdata/fmods; do
  for f in "$d"/*.sh "$d"/*.cfg "$d"/*.txt "$d"/*.conf "$d"/*.ini; do cpf "$f"; done
done
# FMods Tools' own small helper programs/scripts with no extension (e.g. the command daemon)
for f in /fs/rwdata/dev/* /fs/mp/scripts/fmods/*; do
  [ -f "$f" ] || continue
  SZ=$(ls -l "$f" 2>/dev/null | awk '{print $5}')
  [ -n "$SZ" ] && [ "$SZ" -lt 60000 ] && head -c 2 "$f" 2>/dev/null | grep -q "#!" && cpf "$f"
done
ls -l /fs/tmpfs > "$OUT/tmpfs_listing.txt" 2>&1
pidin ar | grep -i -e fmod -e command -e rwdata -e tmpfs > "$OUT/fmods_procs.txt" 2>&1
for f in /etc/rc.d/* /etc/system/sysinit /proc/boot/startup.sh /proc/boot/.script \
         /fs/mp/etc/installed_mods.txt /fs/mp/etc/system/config/ss_launch_config.cfg \
         /fs/mp/etc/mm/iap2_device_static.cfg /fs/mp/etc/mm/iap2.cfg /tmp/iap2_device.cfg /tmp/startup.txt; do cpf "$f"; done

# names only (no contents) of the writable areas, to find where mods live
ls -lR /fs/rwdata > "$OUT/rwdata_listing.txt" 2>&1
ls -l /fs/mp /fs/mp/etc /fs/mp/scripts /tmp > "$OUT/mp_listing.txt" 2>&1
mount > "$OUT/mounts.txt" 2>&1
df -h > "$OUT/df.txt" 2>&1

# which programs/scripts mention the iPhone config file or the mods list
for d in /etc /fs/mp/scripts /fs/mp/scripts/fmods /fs/mp/etc /fs/mp/apps /proc/boot /fs/mp/bin /fs/mp/usr/bin /fs/mp/sbin /fs/rwdata/dev; do
  grep -l -s -e "iap2_device" -e "installed_mods" -e "autoinstall" -e "rwdata/dev" -e "tmpfs/commands" -e "scripts/fmods" "$d"/* 2>/dev/null
done > "$OUT/mentions.txt"
log "mentions: $(wc -l < "$OUT/mentions.txt")"
# copy small scripts among them
while read -r f; do
  SZ=$(ls -l "$f" 2>/dev/null | awk '{print $5}')
  [ -n "$SZ" ] && [ "$SZ" -lt 200000 ] && cpf "$f"
done < "$OUT/mentions.txt"
pidin ar > "$OUT/procs.txt" 2>&1

# never keep Wi-Fi or credential files, even if a pattern above matched one
find "$OUT" -type f -name "*wpa*" -exec rm -f {} \; 2>/dev/null
find "$OUT" -type f -name "*psk*" -exec rm -f {} \; 2>/dev/null
sync
log "done"
popup "Recon 5 DONE. You can remove the USB stick now."
exit 0
