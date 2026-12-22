# 1.1.4 development record · 14 December 2026

**Experimental.** EliAnt's v1.1.3 remains in the installer. No new vehicle results yet.
This record supplements [NOTES.md](NOTES.md). The differences below apply to
the development source on `fix/tester-feedback-v1.1.4`.

## Evidence reviewed

- Reviewed the history back to 7043c55, including the separate 316ac8f rebuild,
  installer, launcher, uninstall and diagnostics. Main was 00201a1. Its bundled
  cpnav has MD5 97dd2db50327b2033b07007247778278. The only initial branch
  change was f9a0d970002aace67b4deb214d3c599efd8e30fe in src/cpnav.c.
- [JaNeinHub #2](https://github.com/eliant-code/sync3-carplay-cluster/issues/2),
  [test archive](https://github.com/user-attachments/files/35916065/eliant-attachments.zip),
  [separate display video](https://github.com/user-attachments/assets/00126ac9-5d5c-4a17-9f70-a5038439400a)
  and [#3](https://github.com/eliant-code/sync3-carplay-cluster/issues/3).
  No issue comments or private route logs were available. The archive contains
  patches, variant table, display scripts and emulator tools. Sampled normal
  and close-up video frames agree with the reported missing icons at unsupported
  angles. JaNeinHub tested a separately patched v1.1.3 binary on the Fiesta,
  including a send every 250 ms. That car test did not exercise the new loop.
- No Ford service binaries, previous local work directories or captured PPS
  timelines were present. Driver findings and service addresses below come
  from those reports and EliAnt's notes. I could not independently compare
  Ford's binaries. Only 21194 and 23188 are reported to share the faulty driver.

## Which turn can we show?

Issue #3 describes the driver advancing two bytes per list element regardless of
decimal width. Individual Index is intact. No other full **current** index was
found in the source history, available SDK, issue materials or recordings.
The latest guidance_maneuver can point several turns ahead. A cache miss can
mean late startup, loss, eviction or a delayed update. Neither highest Index
minus four nor a distance increase identifies the current turn. ManeuverState
changes, if present, are logged for investigation.

77a384e and ae4c68c use the following conservative interpretation in
`current_index` and `man_lookup`.

1. Require a well-formed list. Zero is unique. Any multi-digit token in the
   same list excludes the reported all-single-digit formatter for that read.
2. Otherwise intersect the possible decimal prefixes with the remaining
   zero-based index range. For example, 1 could mean 1, 10–19, 100–199, etc.
   The lower bound is the least index still possible from previous observations
   in this route. The upper bound is the reported count, or the uint16 range
   if unavailable. Do not count a missing cache entry as an eliminated choice.
   Reject single-digit selections if fresh objects contradict the count.
3. Require a unique result and a fresh matching cache entry. With count 11,
   after 9, [1] resolves to 10. With count 35, [1,1] after 9 remains ambiguous.
   After an explicit 99, [1] with count 101 resolves to 100. The ring still
   checks the full index across wrap. A list containing [12,13] selects 12.
4. Use receipt sequence numbers instead of second-resolution ages. On a
   detected route change drop objects through the previous guidance snapshot,
   including a turn used during that poll. A host test caught the latter race
   when a new destination reused index 0. Also reset on a return to index 0
   after progress. Deleting the manoeuvre object invalidates the cache.
5. Keep logical trip accounting separate from GAL activation. Wait for a
   known turn before activating. Clear a lost instruction with a blank next
   street and GAL INACTIVE (zero, per the v2/v3 vehicle observations). Retry
   a failed INACTIVE before reactivation. Preserve arrival hold and leg
   accounting. A successful queue send cannot confirm physical clearing.

**Limits and choices.** This assumes the count describes the whole route,
zero-based indices do not decrease within a route, and the list formatter is
consistent within each snapshot. These are working assumptions, not a new
protocol guarantee. Unmarked route changes and independent PPS object timing
remain risks. The narrower cutoff can discard legitimate early updates.
A transient drop now clears the arrow immediately even inside the existing
ten-second trip grace period. This can flicker or require fresh data to resume.
The approach trades coverage for correctness. It can suppress most of a long
route, including early single-digit turns, even on an unaffected build.
A missing count can also suppress nonzero single-digit turns on a short route.
This is containment of #3, not complete reconstruction. Do not release until
coverage and clearing have been measured. A time-aligned sequence of both
PPS objects and the actual next instruction is needed to evaluate less
conservative alternatives.

## Symbols, timing and RAM

f9a0d97 matches JaNeinHub's seven-direction rounding, including the type 19
U-turn. Exactly ±180° maps to 0x60 for right-hand traffic and 0xA0 for
left-hand traffic. Near-back angles retain their side. Missing angles on
numbered exits give direction zero. Types 6 and 7 keep Ford's entry/exit
behaviour. Unsigned 65438 becomes −98°, then 0x40. Physical Australian
compatibility remains open.

e6d180c adds side, angle, angle presence and close-up checks to the initial
index/type/distance/display/units comparisons. Only successful sends advance
the symbol snapshot. A changed name or turn that fails to send triggers a
clear to avoid mixed instructions. Failed distance sends retry on the next
poll. Refresh remains once per wall-clock second for symbols and destination
distance/time, every four seconds for the next street, once on arrival for
destination details. Active polls sleep 100 ms, idle polls 250 ms. Actual
intervals include synchronous reads and sends. No new worker or message queue
was added. An unresponsive service can still delay guidance.

With logging enabled, successful unchanged symbol refreshes are silent.
Distance-only changes are sampled at most once per monotonic second. Turn,
unit, close-up, recovery and error events bypass that limit. Symbol samples
include monotonic time and encoded view. One previous generation is retained
at .1, rotating at 500,000 bytes per file plus the crossing line. Rename
failure falls back to truncation. The old '-' option still disables logging.
The status stick retrieves installed_mod_log.1.txt and installed_mod_log.txt.
The boot line may have aged out of both. The logs and PPS snapshots contain
location data. Redact before sharing.

## Remaining engineering questions

- **Cold start.** FMods can launch after indices 0–4 were published. The
  first delta read retains only 4. JaNeinHub confirmed a replug can resend
  the batch. The supplied sysroot's ado_pcm/ipod_devctl.h covers audio, with
  no guidance control API. Issue #2 traces guidance_start/stop to iap2_msg
  commands 0x2707/0x2708 and describes libipod's _IO_MSG subtype 0x10.
  The mm-ipod resource path, connection setup, subtype handler, payload
  layout, resend effect and impact on CarPlay remain unverified. Next inspect
  the matching mm-ipod executable, configuration, libipod.so.1 and
  ipod-drvr-iap2.so together. Trace dispatch before any isolated parked test.
  No control payload, subscription restart or startup-script change was added.
- **Hybrid.** 4a3fd9d checks the installed non-PIE ARM ELF once, using a
  temporary allocation of about 611 KB. src/ps_layout.h requires exact size,
  POSIX cksum and a defined gClusterInfo dynamic object in writable allocated
  storage covering the field. A symbol alone cannot establish the offset.
  The original 610796 / 1049643778 file uses 0x198620 and 21194's
  610620 / 281817400 uses 0x198570. Both reportedly store 16 bytes at +0x848.
  Unknown layouts skip the override, even if previously functional by chance.
  Checksum identifies a build, without authenticating it. The live CarPlay
  validation, fresh read on restore and saved fallback remain. Failed restores
  are retried after five seconds while running. Verify actual symbol sizes,
  service PID lifetime and the installed file on both cars. No other feature
  relies on these addresses.
- **Unexpected exit.** A fresh process loses the override ownership flag,
  original validation and saved status. A host reset of those variables
  reproduced the missing restore. There is no reliable evidence of the
  proxy's last accepted status on restart. The launcher retries after 15 s.
  Avoid replaying a guessed status or treating a stale marker as ownership.
  A restart during guidance may reacquire the live status. If the trip has
  already ended, stale projection or GAL state can persist until SYNC resets.
- **Blocking.** QNX 6.5 [MsgSend](https://www.qnx.com/developers/docs/6.5.0SP1.update/com.qnx.doc.neutrino_lib_ref/m/msgsend.html)
  and [ChannelCreate](https://www.qnx.com/developers/docs/6.5.0SP1.update/com.qnx.doc.neutrino_lib_ref/c/channelcreate.html#Unblock)
  document signal interruption and the _NTO_CHF_UNBLOCK exception. A
  REPLY-blocked sender on such a channel needs server cooperation even with
  a kernel timeout. Actual McSend implementation and channel flags unknown.
  Retained the best-effort alarm, pause and timeout counter. GAL sends and
  McClose also have no proven upper bound.
- **Diagnostics.** Do not run logmask or historical recording sticks against
  unverified builds. The original proxy g_PasLogParams is 0x17f258. JaNeinHub
  reports 0x17f1b8 on 21194. The old utility writes at the former address
  and +0x2f14. No new write addresses were introduced. Use the read-only
  status stick for this trial.

## Reproduction and results

Run `sh tests/run.sh` on Linux. Pass the unpacked issue #2 archive directory
as the optional first argument to add JaNeinHub's unmodified test_rb.c.
The test programs include the production C file. tests/live.c substitutes
the clock, PPS reads, thread startup and queue calls. It exercises the actual
live loop with scripted text, without real-time waits or QNX thread scheduling.

- Host GCC compilation with -std=gnu99 -O2 -Wall -Wextra -Werror passed.
  tests/index.c exercises 300 indices, ring overwrite, malformed lists,
  missing counts, collisions, conflicting counts and 9→10, 19→20, 99→100.
- tests/live.c and 08c8f2f cover short and 150-turn trips, changing and
  missing instructions, skip/reroute, cancel, disconnect/reconnect, cold
  start with only turn 4, two legs during the arrival hold, GPS jitter,
  failed status/road/symbol sends, metric and assumed imperial encoding,
  views, time/distance data and rotation. One simulated hour of unchanged
  guidance produced 36,000 polls, 3,600 symbols, 3,600 destination updates
  and 900 road messages. Ten simulated minutes at ten distance changes per
  second produced 6,000 symbols and 62,889 log bytes. These are stub counts.
  Physical latency, target CPU and queue pressure remain unmeasured.
- tests/projection.c exercises synthetic ELF headers, size and checksum gates,
  real-time versus saved status, failed restore retry, missing PID, invalid
  status and lost ownership. No actual service memory is accessed.
- JaNeinHub's test_rb passed 13,718/13,718. Apply the supplied patch to
  main's cpnav.c in a temporary directory. Compile test-build/dump_map.c
  with -DCPNAV_SRC pointing to each source as a quoted filename and -pthread.
  The initial branch and patched C output matched over 88,084 inputs
  including type 0–60, both sides, angle presence/absence and −180…180°.
  Assembled rb.s in temporary storage with Keystone (numeric label renamed
  for compatibility), ran make_testbuild.py on a copy of the bundled cpnav
  and compared with emu_map.py in Unicorn. Original v1.1.3 and JaNeinHub's
  patched copy each matched the respective host output 88,084/88,084.
  No changes to any Ford executable or the bundled cpnav.
- Read the [toolchain notes](https://gist.github.com/bigunclemax/7f431fad223232b9c9e59ce0fbef4760).
  No pre-existing SDK. Used GNU binutils 2.42, bigunclemax/gcc
  a07570b654eb6e70adaf5af813b73799d94c9df8, and the linked
  qnx_6.5_sysroot_24.05.zip (SHA-256
  9f392153741b6de5802eb935dea3f6080919739b9e04e2efb10397bfeccc625d).
  Followed README target settings. Built host compiler tools with -O0 -g0,
  local MPFR/MPC headers, flex, bison and m4. Only GCC and target libgcc
  are required after binutils. Production build flags remain in src/build.sh.
- Final code revision 4f081e8 extends the reset check to any definite
  backward jump. The live test verifies that 149→100 after an ambiguous
  read cannot reuse the earlier street. Host tests passed under AddressSanitizer
  and UndefinedBehaviorSanitizer (leak detection off for the final sandbox
  run, enabled successfully outside tracing on ae4c68c). Shell syntax passed.
- QNX cross-build succeeded using `sh src/build.sh` for both 00201a1
  and 4f081e8. Rebuilt main matched the bundled v1.1.3 byte for byte.
  Experimental src/cpnav SHA-256
  `646a58d6b42be5dddf1f1a634121d277ac6e02dd6d1186c8e035dcd53cec79e8`.
  readelf reports ARMv7-A, EABI5 soft-float calling convention and VFPv3.
  Dynamic dependencies remain libNS_FrameworkUnified.so and libc.so.3.
  Kept an unstripped link for nm and verified stripping produced identical
  bytes. For this build only, changed the contributor emulator's function
  address from 0x101344 to 0x101484 per nm. The new ARM map_maneuver
  matched all 88,084 host outputs. No full QNX runtime, firmware integration
  or physical display tests were performed here.

## Vehicle trial and release decision

See [the trial procedure](VEHICLE-TEST.md). Block release pending evidence of
actual clearing, usable route coverage, hybrid status restoration and stable
long-running message rates. Cold-start feed restart and crash recovery remain
open. No merge, release, public issue update or production installer change.

## Repository audit · 14 December 2026

Reviewed the 36 tracked files at bd3ca7f and the history reachable from the
local branch, all three GitHub branches and both release tags. The original
three test scripts moved from `test-sticks/` to `dev/test-sticks/` unchanged
in d8c44ba. The Claude branch tip 316ac8f and v1.1.3 (00201a1) have identical
trees. See the [recording and development inventory](../dev/README.md) before
planning new diagnostics.

Compared all six public ZIPs with their respective tags. All v1.1.3 files
matched. The v1.1.2 installer ZIP contains the later FMods Tools 3.4 check
from 302056f, while the tag checks for the launcher alone. The other v1.1.2
files matched. Both released status sticks collect the current log only.
The development script gained backup collection in e6d180c.

Git integrity, PNG verification, shell syntax, the host suite and JaNeinHub's
13,718-case test passed during this audit. No vehicle scripts were run.

## Long-route tracking · fix/long-route-tracking · 16 December 2026

**Host simulation only.** Branched from 11e7316. No QNX build (no toolchain in
this environment) and no vehicle results. The installer still carries v1.1.3.

### Following the current turn

Implements JaNeinHub's proposal from
[#3](https://github.com/eliant-code/sync3-carplay-cluster/issues/3).
`trk_step` in src/cpnav.c keeps a range lo..hi of turns the car can be on.
It is consulted only when `current_index` is ambiguous and the route has more
than ten turns, so shorter routes take exactly the old path. The truncated
list narrows the range (first digit) and vetoes it (every further entry
must match the first digit of the next index). Guidance is shown only when one
turn remains and the veto passes; otherwise it is withheld as before.

A pass moves the range only when two independent signals agree within six
seconds: a distance jump (or a smaller rise near the turn) together with a
new highest Index, a ManeuverState return to continue, a list change, or the
route length beyond the next turn (DistanceRemaining − DistanceToNextManeuver)
shrinking by about the new distance. A single signal only widens the range.
A jump that falls straight back is undone as jitter. An update in which both
distances move together is treated as movement, not a turn. DistanceRemaining
is used only after it has tracked the next-turn distance to within 3 m for ten
updates away from turns; otherwise those checks are off. Once Apple has sent
the route's last turn, a jump followed by a steadily falling distance is
accepted on its own. A new turn that arrives without a jump either pairs with
a jump within 0.15 s (PPS race) or, with a usable DistanceRemaining, with the
next update that shows the pass. Otherwise the range stays wide until the
list's first digit changes (9→10, 19→20, …), which resynchronises it.

### Reroute cut-off

`route_changed_recent` replaces the previous-poll cut on destination, count,
recalculating and index-reset changes. It keeps what arrived in the last five
seconds (as v1.1.3), cut at the latest turn 0 in that window when that turn 0
must belong to the new route: it arrived after the old route had left its own
turn 0, since the previous poll, or after an earlier change of the same
reroute with the same destination. Any other turn 0 from before the change is
dropped. When no such turn 0 was in the window, the first turn 0 arriving in
the next five seconds drops everything older. Guidance-resumed and
object-deleted paths are unchanged. Maneuver and route-change log lines now
carry monotonic receipt times and serials.

The real reroute sequence has not been recorded. To settle it, a log of one
real reroute and one destination change needs, with sub-second times: each
guidance_maneuver Index as it arrives; when RouteGuidanceManeuverCount,
DestinationName, RouteGuidanceState and the list change; whether the new
turn 0 arrives before or after those; whether old-route turns arrive in the
seconds before; and whether Apple resends any turn later. The new log lines
`maneuver[i] t=… #serial` and `route changed (…) t=…` provide the first and
the cut; the guidance object itself is still polled, so its change time is
known only to 0.1 s.

### Simulation

tests/coverage.c drives `run_live` through modelled routes (14 m/s, one
guidance update per second, first five turns sent at the start and one more
per pass, list = first digits of [i, i+1]). Each turn has its own street name;
any other street on screen is a wrong arrow. It reproduces the user-measured
dev results (16 turns 9/7, 20 turns 9/11, 40 turns 7/33, 100 turns 1/99).
Run `COVERAGE_REMAINING=exact|coarse|none ./coverage` (built by tests/run.sh)
or build with `-DCPNAV_SRC='"other/cpnav.c"' -Isrc` to score another revision.

Per-turn results (turn shown when reached / blank / wrong):

| Route | 11e7316 | this branch, DistanceRemaining usable | this branch, not usable |
|---|---|---|---|
| 8 | 8 / 0 / 0 | 8 / 0 / 0 | 8 / 0 / 0 |
| 10 | 10 / 0 / 0 | 10 / 0 / 0 | 10 / 0 / 0 |
| 12 | 9 / 3 / 0 | 12 / 0 / 0 | 12 / 0 / 0 |
| 16 | 9 / 7 / 0 | 16 / 0 / 0 | 16 / 0 / 0 |
| 20 | 9 / 11 / 0 | 20 / 0 / 0 | 20 / 0 / 0 |
| 25 | 8 / 17 / 0 | 25 / 0 / 0 | 25 / 0 / 0 |
| 30 | 8 / 22 / 0 | 30 / 0 / 0 | 30 / 0 / 0 |
| 40 | 7 / 33 / 0 | 40 / 0 / 0 | 40 / 0 / 0 |
| 60 | 5 / 55 / 0 | 60 / 0 / 0 | 60 / 0 / 0 |
| 100 | 1 / 99 / 0 | 100 / 0 / 0 | 100 / 0 / 0 |

All required hard cases (missed distance jump, GPS spikes, stops with ±12 and
±30 m wobble, [1,1] for turns 10–12, reroute with either order, two legs, one
or no turns sent ahead, new turn 0.5 s early or 1.5 s late, one-entry lists,
ManeuverState, bridge started at turn 13, everything combined) show no wrong
arrow in either mode. Known gaps, reported by the simulator and not counted:
two turns passed within one update while the new turn arrives 0.8 s late
(0.8 s wrong per event); without a usable DistanceRemaining, also a turn
passed with no jump after Apple has sent the last turn (wrong until the next
pass), and a missed jump with a late new turn (0.8 s). tests/live.c `cutoff`
covers the maintainer's reroute case, which 11e7316 fails.

### Vehicle checks for this branch

Count `trip state=1 -> ACTIVE` and `sent status ACTIVE` per route (each extra
ACTIVE after INACTIVE is a cluster off/on, and flips the hybrid sub-screen).
Check whether `DistanceRemaining follows the route` appears, whether `turn
passed (jump+new turn…)` lines line up with real turns, how often `possible
turn` and `range stays wide` appear, and the reroute ordering above.

## Release v1.1.4 · 16 December 2026

Released from fix/long-route-tracking (which contains fix/tester-feedback-v1.1.4)
at the maintainer's direction, without a prior vehicle trial. The v1.1.3
install stick is the documented rollback. The toolchain was rebuilt from the
same sources (binutils 2.42 from the Ubuntu source package, bigunclemax/gcc
a07570b, sysroot SHA-256 9f392153…c625d). Rebuilding main reproduced the
bundled v1.1.3 cpnav byte for byte. The v1.1.4 cpnav (47,060 bytes) has
SHA-256 `3f04e78b3a357aa2e218e8856bec9140b5c18eb5c0e63d94f173e8c8078c79f3`
and depends only on libNS_FrameworkUnified.so and libc.so.3. Host tests in
tests/run.sh pass. Installer, start-up script and guidance block unchanged
apart from the version number. Cold-start feed restart remains open.

## Release v1.1.5 · 21 December 2026

Released at the maintainer's direction ("it's all beta anyway"), without a
vehicle trial. Fixes the blank arrows a Ford Everest tester (SYNC 3.4.23188,
nav APIM) and JaNeinHub reported for v1.1.4: the long-route tracker restarted
over the whole route when Apple's list ran ahead of it, and after a reroute.
Evidence and the change are in [NOTES](NOTES.md) (2026-12-21). Both cases from
the tester's status-check log are replayed with substitute street names in
tests/live.c (fail on v1.1.4, pass on v1.1.5). Coverage adds two 41-turn
reroute scenarios; no wrong arrows with DistanceRemaining exact, rounded or
missing, and one reroute case improves from 46/48 to 48/48 turns shown.
Installer, start-up script, guidance block and status stick unchanged apart
from the version number. The rollback is the v1.1.4 install stick. Toolchain
rebuilt from the same sources (rebuilt main matched the v1.1.4 cpnav byte for
byte). The v1.1.5 cpnav (48,196 bytes) has SHA-256
`61242db445cf17912cb4170f394da62463d8e025a82f885381e3430a63da13f9`.
