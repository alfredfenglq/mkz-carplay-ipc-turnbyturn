# SYNC 3.4 CarPlay -> cluster: findings (working notes)

## Stage 1 (done, proven 2026-11-23)
Append to /tmp/iap2_device.cfg (RAM; rebuilt each boot, generator not yet found):
[gdisplay]
component=name::Instrument Cluster,maxcrn::64,maxdn::64,maxamrn::64,maxmd::64,maxgmc::5
[guidance]
enable=yes
component=1
-> mm-ipod publishes /pps/services/multimedia/ipod-cp/guidance and guidance_maneuver
   (DestinationName, DistanceToNextManeuver, ManeuverType, AfterManeuverRoadName, DrivingSide, ...)
Driver facts (ipod-drvr-iap2.so): [guidance] enable=yes|on sets flag 0x100000 -> ident adds 0x5200/0x5203 sent,
0x5201/0x5202 recv, and param 0x1E per gdisplay; guidance_start sends 0x5200 with [guidance] component ids (atoi).
gdisplay ids auto-assigned from 1. gdisplay keys: name::, maxcrn::, maxdn::, maxamrn::, maxmd::, maxgmc::

## Path Android Auto uses to reach cluster
MM_GalService (QnxNavigationStatusCallbacks) -> internal msg 0x3018 -> CGalManager::GalNavDataSink
 -> ProjectionGalSendNavData(session, 0x118, buf)  [libMM_ProjectionClient: PasSendMsg(session, 0x1058, len, data)]
 -> MM_ProjectionService ProjectionGalNavData -> SendGalNavData: McSend(..,"ProjectionManager",0x4007,0x118,buf)  (no device-type gate)
 -> VS_ClusterProxyServer HandleProjectionGalNavigation (expects len 0x118; type 0x5007..0x500B)
 -> 0x5009: SendGalNavGuidanceSymInfoToCluster -> VS_CANShadow_SendTp_Req (CAN TP to IPC)

## 0x118-byte message (type u32 at +0)
- 0x500B status: u8 status at +8 (Google NavigationStatus: 1 = ACTIVE). Must be sent first (GAL ignores distance cb unless active).
- 0x500A road name: char[256] at +8
- 0x5009 symbol (GalNavClusterSymbolInfo, 40 bytes at +8):
  +0x08 u64 distance to turn (m)
  +0x10 u32 0
  +0x14 u8 1 (2 for ramps/forks)
  +0x15 u8 direction byte (angle code, see table)
  +0x18 u32 maneuver element code
  +0x1c u8 exit-direction byte (ramps/forks)
  +0x1d u8 10 (ramp) / 9 (fork)
  +0x1e u8 0
  +0x20 u32 0
  +0x24 u32 driving side (default from status cb; U-turn/roundabout override)
  +0x28 u8 imperial flag (Google unit > 3)
  +0x29 u8 unit code (1 = km(0.1 steps, value=dispE3/100), 5 = default/metres (value=dispE3/5000?), 7 = feet/yards)
  +0x2a u16 display value
- 0x5007/0x5008: not yet identified (likely not required)

## Google event -> Ford maneuver code (getNavClusterSymbolInfo @0x17e7a0)
turnSide 1=L 2=R
SLIGHT_TURN(3): L code 7 dir 0x20 ; R code 1 dir 0xF0
TURN(4):        L code 6 dir 0x40 ; R code 2 dir 0xC0
SHARP_TURN(5):  L code 5 dir 0x60 ; R code 3 dir 0xA0
U_TURN(6):      code 4 dir 0xFF ; side L->0, R->1
ON/OFF_RAMP(7,8): [+0x14]=2 [+0x1d]=10 dir 0 ; L code 12 exit 0x20 ; R code 13 exit 0xE0
FORK(9):        [+0x14]=2 [+0x1d]=9 dir 0 ; L code 26 exit 0x40 ; R code 27 exit 0xC0
MERGE(10), STRAIGHT(14), other: code 0
ROUNDABOUT_ENTER(11): code 20 ; side L->1 R->0
ROUNDABOUT_EXIT(12):  code 20 ; L side1 dir 0xE0 ; R side0 dir 0x20
ROUNDABOUT_ENTER_AND_EXIT(13): code 20 ; dir = ((min((angle+22)/45,6), mirrored if side==1) + 5) << 5
DESTINATION(19): L code 17 dir 0x40 ; R code 18 dir 0xC0 ; else code 19 dir 0

## Remote access
No sshd/inetd/qconn binaries (inetd.conf references missing sshd). devnp-usbdnet.so and devnp-ncm.so present.

## Toolchain
bigunclemax gist 7f431fad223232b9c9e59ce0fbef4760: binutils 2.42 + gcc 11.2 port (github bigunclemax/gcc),
target arm-fmods-nto-qnx6.5.0eabi, sysroot qnx_6.5_sysroot_24.05.zip (Yandex; user downloading).
binutils from Ubuntu source pkg building in ~/work/tc/src/binutils-2.42/objdir -> ~/work/tc/prefix

## Open questions
- How to obtain a projection-service session handle from a standalone program (OpenProjectionService /
  ProjectionOpenSession / ProjectionReadOpenSessionResponse need NS framework app handle?).
- What builds /tmp/iap2_device.cfg at boot (for making stage 1 permanent).

## 2026-11-23 late: bridge v1 built
- Simplest injection path (from Ford's own UpdateDistanceTimer code): h=McOpenSender("GAL Application");
  McSend(h,"GalManager",0x3018,0x118,buf); McClose(h). MM_GalService attaches 0x3018 (GalNavDataSink) on NS_ANY_SRC,
  and forwards via its own projection session (ProjectionGalSendNavData). MM_GalService runs always.
- Toolchain built: ~/work/tc/prefix (arm-fmods-nto-qnx6.5.0eabi-gcc 11.2), sysroot ~/work/sysroot/qnx_6.5_sysroot-master
- Bridge source ~/work/bridge/cpnav.c (v1 copy cpnav_v1.c); link stub stub/libNS_FrameworkUnified.so; -static-libgcc
- Test stick sync3_bridgetest_usb.zip: patches /tmp cfg, demo 60s, live 300s, logs to bridge_N/
- Uncertain: Apple ManeuverType numbering beyond 1/2 (from memory of iAP2 enum), Apple DisplayUnits (0 km, 2 m observed;
  1 mi, 3 yd, 4 ft guessed), roundabout angle direction, whether GAL session is open (if GalNavDataSink's session null -> nothing),
  cluster-side gating (projection mode CarPlay vs AA).

## 2026-11-24: bridge v2 WORKS (ST-Line, digital cluster)
- Demo: user saw right, left, slight R, slight L, sharp R ("down right"), sharp L, U-turn (right, LHT ok),
  keep L (slight-left style), keep R, roundabout, 100 m countdown. Ramp/arrive not reported (missed?).
- Live drive (Apple Maps): types seen 11,1,2,47,4,49,13,29; angles: left = negative (65446=-90),
  right = +90. Units 0=km,2=m confirmed. Symbols + km/m switching sent fine.
- Road names NOT shown on cluster although 0x500A rc=0. ClusterProxy 0x500A -> 0x128710
  SendNavGuidanceNextStreetInfoToCluster -> CAN TP 0xC0 (2 frames: 0xAC-header and 0x20-header bufs; also TP 0x41 if flag==2).
  So SYNC side does forward. Open: does the Mk4 cluster show street names at all (ask re factory nav)?
- Dispatch in HandleProjectionGalNavigation: 0x5007->0x120668, 0x5008->0x1228d4, 0x5009->0x11d8e0, 0x500A->0x128710, 0x500B status.
- tools: dis.py renamed armdis.py (name clash with stdlib dis).
- BUG v2: status INACTIVE sent as 2; ClusterProxy treats any non-zero as active and MM_GalService sends 0 for inactive -> arrow stuck at end. Fixed v3 (0).
- 0x5007 = SendNavGuidanceDestInfoToCluster (GAL sends dest name string at +8).
- 0x5008 = SendNavGuidanceCurrStreetToCluster: struct at +8: u8 speed limit @+8, name @+0x10. Shows "See Touch Screen"
  if this+0x834 in {1,3,7} or this+0x804==1. MM_GalService never sends 0x5008.
- Native nav (Cluster_ProxyServerHandleNavManagerResponse) uses the SAME next-street fn 0x128710; symbol uses 0x11df10.
- v3 stick: road-name demo phases A(next only) B(+current) C(+dest), live sends current street/dest + 5 s refresh.
## v3 result (ST-Line): A, B no text. C: "NEXT C as goal appearing every few seconds". Live: next street shown as goal, flashing every ~5 s (dest sent every 5 s).
- 0x5007 struct (msg+8): name[256], u32 dist m @+0x100 (->km*10), u32 secs @+0x104 (->min). v3 sent 0/0 -> likely "arrived/goal" flash.
- v4: dest with real DistanceRemaining/TimeRemainingToDestination, sent on change + every 30 s; demo sends dest once (12.5 km, 15 min).
## v4 result: part1 no text (dest sent once at start). Live: text pops up ~every 30 s (dest msg) and on street change; dist steps OK;
  arrival: flag + countdown, then blank (Apple state 2 -> we sent INACTIVE). Apple state drops to 0 for ~5 s mid-route (reroute) -> flicker.
- v5: arrival hold 15 s (code 19, 0 m), 10 s grace on drop-outs, demo: NEXT 1..4 every 10 s, flag countdown, arrived.
## Recording stick 1 (sync3_record1_usb.zip, src ~/work/record1_usb, ~/work/rec/logmask.c)
- NS log zone mask = 16 words at g_PasLogParams+0x2f14 (NsLogSetControlMask). Zone z -> word z/32 bit z%32; callers test before NsLog.
- ClusterProxy is EXEC (non-PIE), g_PasLogParams @0x17f258 -> mask @0x18216c. md5 0f1dcdd3... matches car.
- logmask writes 0xff via /proc/<pid>/as; saves/restores original. Output method byte0=2 -> lines appear in slog as "Missing paslog: .../<zone>/VS_CLUSTER_PROXY/<func>/<line>/=msg".
- slog buffer only ~6 min -> sloginfo -w to stick (fallback 30 s dumps).
- Sequence: demo v5 (60 s) -> Ford nav 6 min -> CarPlay bridge 6 min. Includes v5 so separate v5 run not needed.
## v5 result (ST-Line): demo: no names; flag at 0 held. Live: street name pops up "as goal with 0" every few s (= every 0x5008, sent each 5 s;
  v4 had it every 30 s = 0x5007). 0x500A alone never displays. Apple never reached state 2 (stopped 21 m short in a car park), arrival = flag at 0.
  Apple maneuver road names often empty. Hypothesis: 0x5007/0x5008 frames build a goal-style screen (icon/dist fields 0).
- record2 stick: logging on, Ford nav 6 min drive, then parked v3 demo (A next / B +current / C +dest) ~7.5 min.
## record_1 (record2 stick) FAILED self-check: mask write worked (default c0800308 -> ffffffff, restored) but no lines:
  after boot paslog is up; NsLog method byte (g_PasLogParams+0) =2 -> lines go to /NSLog queue (NS_PasLogCapture), not slog.
  "Missing paslog" only during early boot. Method bits: 1 stdout, 2 paslog queue, 4 slog (vslogf major 10000 sev 2), 8 other.
  Also self-check flawed: slog buffer full so before/after counts equal. Fix: logmask also sets byte0 |= 4 (saved/restored);
  self-check counts VS_CLUSTER_PROXY lines with timestamp >= test start.
## record_1 (fixed stick) SUCCESS - Ford nav vs bridge comparison (~/work/r2)
- Ford nav: native path cmd 0x5002 "LBP_CLUSTER_NAVI_RESPONSE" to queue VS_CLUSTER_PROXY (attached NS_ANY_SRC), msg 0x1a88 bytes,
  u32 id @0, payload @8. ids: 0x5007 DestInfo(arrival!), 0x5008 CurrStreet, 0x5009 Sym (same layout as GAL minus unit fields),
  0x500a NextStreet, 0x500b ActiveStatus (sets embedded flag 0x4cc), 0x500f DistTimetoDest {u32 secs, pad, u64 dist_m}, 0x5015 RouteCalc...
- Ford: unit_property 4 (instead of 5 = m) when junction view active (<~400 m) -> centre view + name. 1 = km.
- Ford sends DistTimetoDest every 1 s; GAL only sends zeros once at ACTIVE -> cluster "goal 0.0".
- Ford sends DestInfo (0x5007) ONCE at arrival: "Dest address, Total dist travelled, Total time" = arrival screen. Our periodic 0x5007 caused goal flashes.
- Ford CurrStreet always "" (embedded nav keeps sending every 4 s even without route). Our non-empty 0x5008 -> popups.
- NextStreet resent every 4 s.
- v6: unit 4 <400 m; no 0x5008; 0x5007 only at arrival (also arrival = final maneuver & <=30 m); native 0x500f every s; road fallback ManeuverDescription.
## 2026-11-27 v6 WORKS (ST-Line): TEST ST popup then centre view with name; real drive perfect; multi-stop: goal then next leg.
- native 0x500f accepted (rc=0, 1512 DistTimetoDest log lines). Folder record_2 in ~/work/r6.
- Next: permanent FMods mod (boot autostart + persistent guidance cfg) + uninstall stick, Titanium (hybrid cluster) test, private GitHub repo (eliant-code).
## Permanent mod planning (2026-11-27)
- Intermediate stop showed goal 0.0 m + chequered flag (type 12 at 0 m), then next leg on "next stop". OK.
- /tmp/iap2_device.cfg = generated from /fs/mp/etc/mm/iap2_device_static.cfg (+[accessory], applaunch enable=no, extra eap protocols, [vehicle]). Generator unknown.
- System launcher: /fs/mp/etc/system/config/ss_launch_config.cfg (LaunchNNN=group|name|binary|prio|mask|args|logmask|isPASA|...|relaunch...). Candidate for autostart, risky.
- installed_mods.txt contains FANCY_ROTARY (overclock not listed?). Overclock mod zip no longer in uploads -> asked user to re-attach.
- recon5 stick (sync3_recon5_usb.zip): boot scripts, launch cfg, iap2 template, rwdata listing, mentions of iap2_device/installed_mods.
- Overclock mod (~/work/oc) = FMods mod template: checks /fs/rwdata/dev/mods_tools.txt (FMODS_TOOLS_x >= 3.3), instutility & + /fs/tmpfs/status
  ("PROGRESS n", text, "REBOOT"), remount_rw.sh / remount_ro.sh, scripts in /fs/mp/scripts/fmods/, entry in /fs/mp/etc/installed_mods.txt,
  Custom Settings QML pages in /fs/mp/fordhmi/qml/hmisettings/customsettings/ run shell via PUT file:///fs/tmpfs/commands (FMods daemon).
  No boot-autostart example in it. recon5 extended to /fs/mp/scripts/fmods, /fs/rwdata/dev scripts, /fs/tmpfs listing.
## FMods packages from user (~/work/fm): Tools 3.4 adds /fs/mp/scripts/launch/launch_fmodslauncher.sh to startup_gf.sh;
  at boot (late, ~1 min) it runs every /fs/mp/scripts/fmods/*.sh & and every /fs/mp/apps/fmods/* binary (no args).
  remount_rw.sh unmounts overlay imgs + mount -uw /fs/mp; remount_ro.sh reverse.
## Permanent mod v1.0 (CarPlay_Cluster_v1.0_install.zip / _uninstall.zip; src ~/work/mod_install, mod_uninstall)
- /fs/mp/apps/carplay_cluster/cpnav (bridge 1.0: log cap 1 MB, "-" = no log), /fs/mp/scripts/fmods/carplay_cluster.sh
  (disabled flag /fs/rwdata/fmods/mods/carplay_cluster/disabled; fallback patch of /tmp cfg; run --run 0; 5 restarts; log /tmp/carplay_cluster.log)
- template /fs/mp/etc/mm/iap2_device_static.cfg gets marked block; backup in /fs/rwdata/fmods/mods/carplay_cluster/. installed_mods entry CARPLAY_CLUSTER.
- Open: does template block reach /tmp/iap2_device.cfg (generator)? If not, guidance only after replug when phone connected at boot.
## 2026-11-27 INSTALLED on the ST-Line after FMods Tools 3.4 update. Works with iPhone plugged before and after start (template block reaches /tmp cfg). Removed DEV splash line.

## v1.1 (2026-11-28/29): hybrid cluster (Titanium), close-up timing, stale names, arrival
- Hybrid cluster showed only "Apple CarPlay": it follows the projection-navigation status (cmd 0x4005 from
  ProjectionManager to VS_CLUSTER_PROXY, 16 bytes {u32 DeviceType, u8 active@4, u8 b5, u8 b6, pad, u64 Supported@8}).
  CarPlay = {0,1,1,0, 0x2000}; Android Auto = {1,1,1,0, 0x0e3fa070}. With the AA status it shows the arrows.
- SYNC's own status: MM_ProjectionService (EXEC, size 610796, POSIX cksum 1049643778) CClusterInfo::SendNaviStatus
  stores each status at gClusterInfo(0x198620)+0x848 and then McSends it. The bridge reads it read-only via
  /proc/<pid>/as, uses the fix only after it has seen a valid CarPlay status there, and restores what SYNC last sent.
  A guessed status left behind once survived until a full SYNC restart, hence: never send a home-made one.
- Phone unplugged mid-guidance: ProjectionState[2]; the guidance PPS stops; the bridge ends guidance after 10 s and
  restores SYNC's current (disconnected) status, read at that moment.
- Close-up view: Ford switches ~30 s before the turn (400 m in town, ~700 m on faster roads) -> unit code 4 when
  distance < clamp(speed*30, 400, 1000), speed estimated from the falling distance, latched per maneuver.
- Stale street name (a previous trip's name shown for a turn): maneuver numbers are reused across routes. Cached
  maneuvers older than the last route change are ignored: during a trip, change of destination / maneuver count /
  state 3 or 5 (keep the last 5 s); new trip: anything from before Apple's guidance last stopped.
- Apple renumbers maneuvers from 0 on every reroute and sends ~5 ahead (more as you go); index can exceed 64 on long
  routes (cache is a ring keyed by index). JunctionElementExitAngle is published unsigned 16-bit (65446 = -90).
- Arrival: Ford's own arrival screen (chequered flag, no distance) not reproduced. Proxy-level sequence matches Ford
  (DistTimetoDest, DestInfo, native route status 0) and it doesn't appear even with the iPhone unplugged
  (cluster in embedded-nav mode, navActive 1). Remaining difference: Ford sends arrows/next street/DestInfo on its own
  channel (0x5002), the bridge on the Android Auto channel. Open. The bridge shows the destination flag at 0 m for 15 s.
- Start-up: FMods' launcher runs mods ~1 min after SYNC boots; guidance started before that misses its first turns.

## v1.1.2 (2026-12-01): review fixes
- PPS parsing used strtok from two threads (not thread-safe): rare lost/garbled maneuvers. Own line splitter now.
- Negative exit angles (unsigned 16-bit) gave roundabout-exit arrows 16 degrees off for left exits.
- Empty RouteGuidanceManeuverCurrentList was read as maneuver 0; maneuvers >= 64 were ignored.
- A maneuver that arrived late could start in the close-up view; decimal-comma display strings ("1,3") read as 1.
- Speed for the close-up view was measured with whole-second timestamps (same speed read as 17-25 m/s); now a
  sub-second clock between Apple distance updates >= 2 s apart (simulated 54 km/h: switch at 445 m, twice).
- Restore read SYNC's status from the first trip (wrong after an unplug); native path disabled itself for good on
  one failure (now pauses 60 s); GPS jitter around 30 m could restart guidance after arrival (now 30 m / 80 m).
- Installer/uninstaller: verify every step and show the error screen; backup always clean; uninstall removes exactly
  the mod's block (falls back to the backup), keeps the backup unless the template is clean; start-up script refuses
  to start a second copy.

## v1.1.3 (2026-12-02): review fixes
- Multi-stop: a next leg that started while the destination flag was held (within 15 s of arriving) never went
  inactive, so its arrival sent no DistTimetoDest 0 / DestInfo (cluster stayed on the last distance). Such a leg
  now starts like a new trip, without INACTIVE/ACTIVE (no hybrid-status flicker). Reproduced and checked on a host
  build with a recording stub and simulated PPS.
- Maneuver reader: a deleted guidance_maneuver object ("-@...", e.g. iPhone unplugged, if mm-ipod deletes it) now
  makes it reopen the object instead of waiting on a dead handle; reads with no changes no longer re-date the last
  maneuver (that let a stale street get past the route-change cut-off). Logs "maneuver object deleted".
- Installer: the template backup is taken afresh whenever the template has no mod block (e.g. after a SYNC update),
  via a .new file.
- Demo: close-up reset at the destination part no longer depends on hitting second 30 exactly.
- Left out: a start-up lock against two copies starting together, and reading the last line of mods_tools.txt;
  neither can happen on the car (FMods' launcher runs once per boot; Tools 3.4 writes that file as one line).

## v1.1.4 (2026-12-16): tester feedback (JaNeinHub #2, #3)
- Roundabout exit direction rounded to Ford's seven 45-degree values (JaNeinHub's rule); type 19 uses 180.
- Symbol sent on change (turn, distance, units, view) as well as once per second; 100 ms polls while guiding.
- Long routes: turn tracker for the truncated index list; ambiguous turns left blank; 5 s reroute window.
- Hybrid fix gated on known MM_ProjectionService size/cksum (ps_layout.h); unknown builds skip it.
- Failed sends retried; log rotates to .1 at 500 KB; status stick collects both logs.
- Not car-tested before release (maintainer's decision); v1.1.3 install stick is the rollback.
  Cold-start feed restart (iap2 0x2707/0x2708) still not implemented.
See [the development record](DEVELOPMENT.md) for the issue review, tests and cross-build.

## 2026-12-21: turns held back after a reroute (Ford Everest log, v1.1.4)
- Tester log (Everest, SYNC 3.4.23188, nav APIM; MM_ProjectionService same build as the known 610796 one):
  turns 3-8 shown normally; blank twice, both "guidance withheld: ambiguous".
  1. Trip start: Apple's list went [0,1] -> [2] (turn 1 was 4 m on); the tracker had 1..1, so
     "list [2] rules out every tracked turn" restarted it over 2..25.
  2. Reroute to a 41-turn route: count changed twice, the reroute guard set turn 0 aside, the
     tracker restarted over 1..19 on list [1] and stayed blank for 1+ min with turn 1 cached.
  Apple sent the new route's turns 0-4, then 8-12, then 5.
- Fix (host-tested only): a restarted tracker on a route whose turn 0 arrived < 30 s ago counts from
  the start; a list that runs up to 3 turns past the tracked range takes the one matching turn there;
  every range is capped at the highest turn Apple has sent + 1. Both log cases are in tests/live.c
  (fail on v1.1.4, pass now); coverage adds two 41-turn reroute scenarios; no wrong arrows in any run.
- Still open: right after a reroute the guidance object can keep the old route's list for one
  update ([8] in the log), read as the new route's turn 8 for about 0.1 s.
