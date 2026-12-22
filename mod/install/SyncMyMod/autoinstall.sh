#!/bin/sh
# CarPlay Cluster Directions v1.1.5 - FMods mod by EliAnt (installs fresh, or upgrades an earlier version in place)
# Shows CarPlay turn-by-turn directions (Apple Maps, Google Maps) in the SYNC 3.4 instrument cluster.
# Requires FMods Tools 3.4 or newer (the version it was tested with).
MODNAME="CARPLAY_CLUSTER"
FANCYNAME="CarPlay Cluster Directions"
VERSION="1.1.5"
AUTHOR="EliAnt"
PATH=/fs/rwdata/dev:$PATH
SELF_DIR=$(cd "$(dirname "$0")" 2>/dev/null && pwd)
case "$SELF_DIR" in /fs/usb*/SyncMyMod) ;; *) SELF_DIR=/fs/usb0/SyncMyMod ;; esac
FILES_DIR="$SELF_DIR/files"
USBROOT=$(dirname "$SELF_DIR")
DISPLAY=/fs/tmpfs/status
POPUP=/tmp/popup.txt
TEMPLATE=/fs/mp/etc/mm/iap2_device_static.cfg
DATA=/fs/rwdata/fmods/mods/carplay_cluster
APPDIR=/fs/mp/apps/carplay_cluster
SCRIPT=/fs/mp/scripts/fmods/carplay_cluster.sh
LOG="$SELF_DIR/install_log.txt"
log() { echo "[$(date +%H:%M:%S)] $1" >> "$LOG" 2>/dev/null; }
output() { echo "${1}" > "$DISPLAY"; log "$1"; sleep "${2}"; }
progress() { echo "PROGRESS ${1}" > "$DISPLAY"; }
abort() { log "ABORT: $1"; echo "$1" > "$POPUP"; utserviceutility popup "$POPUP"; exit 0; }
installationTerminated() { while [ -e "$USBROOT" ]; do sleep 1; done; output "REBOOT" 3; exit 0; }
# A step failed after the install screen started: show the error screen, keep the log on the stick.
RW=0
fail() { log "FAILED: $1"; [ "$RW" = 1 ] && remount_ro.sh; sync; echo "ERROR $1" > "$DISPLAY"; installationTerminated; }
size() { ls -l "$1" 2>/dev/null | awk '{print $5}'; }
# Prints file $1 without this mod's block (and the blank line the mod added before it).
# If the block isn't properly closed, the file is printed unchanged.
strip_block() { awk '/^# BEGIN CARPLAY_CLUSTER/ { hb = nb; nb = 0; skip = 1; buf = $0 "\n"; next }
skip { buf = buf $0 "\n"; if ($0 ~ /^# END CARPLAY_CLUSTER/) { skip = 0; buf = ""; if (hb > 0) hb--; while (hb > 0) { print ""; hb-- } } next }
/^$/ { nb++; next }
{ while (nb > 0) { print ""; nb-- } print }
END { if (skip) { while (hb > 0) { print ""; hb-- } printf "%s", buf } while (nb > 0) { print ""; nb-- } }' "$1"; }

log "===== $FANCYNAME v$VERSION installer"
# Details of this car's SYNC, for problem reports (read-only).
log "system: $(uname -a 2>&1)"
for p in /fs/mp/apps/MM_ProjectionService /fs/mp/apps/VS_ClusterProxyServer /fs/mp/apps/MM_GalService; do
  log "$p: size $(size "$p") cksum $(cksum "$p" 2>&1 | awk '{print $1}')"
done

# FMods Tools records its version in mods_tools.txt (FMODS_TOOLS_x.y; very old versions MODS_TOOLS_x.y).
# 3.0+ provides the boot launcher (/fs/mp/scripts/launch/launch_fmodslauncher.sh).
LINE=$(grep "MODS_TOOLS" /fs/rwdata/dev/mods_tools.txt 2>/dev/null | head -1)
log "mods_tools.txt: [$LINE]; launcher: $(ls /fs/mp/scripts/launch/launch_fmodslauncher.sh 2>&1)"
# Tested with FMods Tools 3.4 (it writes FMODS_TOOLS_3.4); require 3.4 or newer.
TV=$(echo "$LINE" | sed 's/.*_//')
TOOLS_OK=$(echo "$TV" | awk -F. '{ if (($1+0) > 3 || (($1+0) == 3 && ($2+0) >= 4)) print 1; else print 0 }')
if [ "$TOOLS_OK" != 1 ] || [ ! -f /fs/mp/scripts/launch/launch_fmodslauncher.sh ]; then
  abort "FMods Tools 3.4 or newer is needed (found: ${LINE:-none}). Install FMods Tools v3.4 first, then run this stick again."
fi
[ -f "$TEMPLATE" ] || abort "iPhone settings template not found. Installation aborted."
[ -f "$FILES_DIR/apps/cpnav" ] || abort "The stick is incomplete (bridge program missing). Copy the whole SyncMyMod folder again."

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

progress 10
output "Saving a backup of the original iPhone settings template..." 1
mkdir -p "$DATA"
# The backup is the template as it is just before this mod's block goes in. Take it afresh
# whenever the template has no block (first install, or after a SYNC update replaced the
# template), so it always matches this SYNC version. When upgrading, the template already has
# the block: keep the backup taken before it, or if there is none, save the template without it.
BAK="$DATA/iap2_device_static.cfg.orig"
if ! grep -q "BEGIN CARPLAY_CLUSTER" "$TEMPLATE" || [ ! -f "$BAK" ]; then
  strip_block "$TEMPLATE" > "$BAK.new" && [ -s "$BAK.new" ] && mv -f "$BAK.new" "$BAK" || fail "Could not save the backup"
  log "backup saved: $(ls -l "$BAK" 2>&1)"
fi
rm -f "$DATA/disabled"

progress 25
output "Setting RW permissions to FS..." 1
remount_rw.sh; RW=1
sleep 1

progress 40
output "Copying the bridge program..." 1
mkdir -p "$APPDIR"
# copy under a new name, then rename over the old one: safe while an older version is running
# (it keeps running from the old copy until the restart at the end)
cp "$FILES_DIR/apps/cpnav" "$APPDIR/cpnav.new" && chmod 755 "$APPDIR/cpnav.new" || fail "Could not copy the bridge program"
[ "$(size "$APPDIR/cpnav.new")" = "$(size "$FILES_DIR/apps/cpnav")" ] || fail "Bridge program copy is incomplete"
mv -f "$APPDIR/cpnav.new" "$APPDIR/cpnav" || fail "Could not install the bridge program"
log "bridge: $(ls -l "$APPDIR/cpnav" 2>&1)"

progress 55
output "Adding the start-up script..." 1
mkdir -p /fs/mp/scripts/fmods
cp "$FILES_DIR/shell/carplay_cluster.sh" "$SCRIPT.new" && chmod 755 "$SCRIPT.new" || fail "Could not copy the start-up script"
[ "$(size "$SCRIPT.new")" = "$(size "$FILES_DIR/shell/carplay_cluster.sh")" ] || fail "Start-up script copy is incomplete"
mv -f "$SCRIPT.new" "$SCRIPT" || fail "Could not install the start-up script"
log "script: $(ls -l "$SCRIPT" 2>&1)"

progress 70
output "Enabling CarPlay route guidance..." 1
if ! grep -q "BEGIN CARPLAY_CLUSTER" "$TEMPLATE"; then
  cat "$FILES_DIR/other/guidance_block.cfg" >> "$TEMPLATE"
fi
grep -q "BEGIN CARPLAY_CLUSTER" "$TEMPLATE" || fail "Could not enable CarPlay route guidance"
log "template patched"

progress 80
if ! grep -q "^${MODNAME}\$" /fs/mp/etc/installed_mods.txt 2>/dev/null; then
  output "Adding mod entry..." 1
  echo ${MODNAME} >> /fs/mp/etc/installed_mods.txt
fi

progress 90
output "Setting RO permissions to FS..." 1
remount_ro.sh; RW=0
sync; sync; sync
# final check, after the file system is back to normal
[ -x "$APPDIR/cpnav" ] && [ -f "$SCRIPT" ] && grep -q "BEGIN CARPLAY_CLUSTER" "$TEMPLATE" || fail "Installed files are missing after the final check"

progress 100
output "Installation completed. Please remove the USB stick to reboot." 1
installationTerminated
