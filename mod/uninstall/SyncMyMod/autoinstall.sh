#!/bin/sh
# CarPlay Cluster Directions (by EliAnt) - UNINSTALLER (removes any version). Puts everything back as it was.
MODNAME="CARPLAY_CLUSTER"
FANCYNAME="CarPlay Cluster Directions (uninstall)"
VERSION="1.1.5"
AUTHOR="EliAnt"
PATH=/fs/rwdata/dev:$PATH
SELF_DIR=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
case "$SELF_DIR" in /fs/usb*/SyncMyMod) ;; *) SELF_DIR=/fs/usb0/SyncMyMod ;; esac
USBROOT=$(dirname "$SELF_DIR")
DISPLAY=/fs/tmpfs/status
TEMPLATE=/fs/mp/etc/mm/iap2_device_static.cfg
DATA=/fs/rwdata/fmods/mods/carplay_cluster
APPDIR=/fs/mp/apps/carplay_cluster
SCRIPT=/fs/mp/scripts/fmods/carplay_cluster.sh
LOG="$SELF_DIR/uninstall_log.txt"
log() { echo "[$(date +%H:%M:%S)] $1" >> "$LOG" 2>/dev/null; }
output() { echo "${1}" > "$DISPLAY"; log "$1"; sleep "${2}"; }
progress() { echo "PROGRESS ${1}" > "$DISPLAY"; }
installationTerminated() { while [ -e "$USBROOT" ]; do sleep 1; done; output "REBOOT" 3; exit 0; }
RW=0
fail() { log "FAILED: $1"; [ "$RW" = 1 ] && remount_ro.sh; sync; echo "ERROR $1" > "$DISPLAY"; installationTerminated; }
# Prints file $1 without this mod's block (and the blank line the mod added before it).
# If the block isn't properly closed, the file is printed unchanged.
strip_block() { awk '/^# BEGIN CARPLAY_CLUSTER/ { hb = nb; nb = 0; skip = 1; buf = $0 "\n"; next }
skip { buf = buf $0 "\n"; if ($0 ~ /^# END CARPLAY_CLUSTER/) { skip = 0; buf = ""; if (hb > 0) hb--; while (hb > 0) { print ""; hb-- } } next }
/^$/ { nb++; next }
{ while (nb > 0) { print ""; nb-- } print }
END { if (skip) { while (hb > 0) { print ""; hb-- } printf "%s", buf } while (nb > 0) { print ""; nb-- } }' "$1"; }

log "===== $FANCYNAME v$VERSION"
# Our own installer screens: instutility uses /tmp/<name>.png in place of its built-in image
# when that file exists (image1-3 = installing, success, error). /tmp is cleared by the restart.
IMG="$SELF_DIR/files/images"
if [ -f "$IMG/install.png" ]; then
  for n in image1 image2 image3; do cp "$IMG/install.png" /tmp/$n.png; done
  cp "$IMG/success.png" /tmp/success.png; cp "$IMG/error.png" /tmp/error.png
  log "own installer screens copied"
fi
instutility &
sleep 2
output "DEV ${FANCYNAME} v${VERSION}" 2   # the author credit is part of the screen image

progress 20
output "Setting RW permissions to FS..." 1
remount_rw.sh; RW=1
sleep 1

progress 35
output "Removing the start-up script and bridge program..." 1
rm -f "$SCRIPT" "$SCRIPT.new" "$APPDIR/cpnav" "$APPDIR/cpnav.new"
rmdir "$APPDIR" 2>/dev/null
[ -f "$SCRIPT" ] || [ -f "$APPDIR/cpnav" ] && fail "Could not remove the mod's files"
# (the bridge that is running now stops at the restart at the end)

progress 55
output "Restoring the iPhone settings template..." 1
# Remove exactly the block this mod added (keeps any other changes to the template).
if grep -q "CARPLAY_CLUSTER" "$TEMPLATE"; then
  strip_block "$TEMPLATE" > /tmp/tpl.$$ && [ -s /tmp/tpl.$$ ] && ! grep -q "CARPLAY_CLUSTER" /tmp/tpl.$$ \
    && cp /tmp/tpl.$$ "$TEMPLATE" && log "template block removed"
  rm -f /tmp/tpl.$$
fi
# If that didn't work (block markers damaged), fall back to the backup taken at install.
if grep -q "CARPLAY_CLUSTER" "$TEMPLATE" && [ -f "$DATA/iap2_device_static.cfg.orig" ]; then
  cp "$DATA/iap2_device_static.cfg.orig" "$TEMPLATE" && log "template restored from backup"
fi
grep -q "CARPLAY_CLUSTER" "$TEMPLATE" && fail "Could not restore the iPhone settings template"
log "template clean"

progress 75
output "Removing mod entry..." 1
if [ -f /fs/mp/etc/installed_mods.txt ]; then
  grep -v "^${MODNAME}\$" /fs/mp/etc/installed_mods.txt > /tmp/mods.$$
  cp /tmp/mods.$$ /fs/mp/etc/installed_mods.txt; rm -f /tmp/mods.$$
fi

progress 90
output "Setting RO permissions to FS..." 1
remount_ro.sh; RW=0
sync; sync; sync
# Only now that everything is back, delete the backup and settings folder.
rm -rf "$DATA"

progress 100
output "Uninstall completed. Please remove the USB stick to reboot." 1
installationTerminated
