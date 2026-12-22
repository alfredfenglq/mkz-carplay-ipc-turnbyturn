# Developer test sticks - not for normal use

These are the scripts from experimental USB sticks used while developing the mod (recording the
cluster program's traffic, surveying the system, early bridge tests). Some of them change SYNC
settings temporarily (for example the cluster program's logging), and they assume files that are
not in this repository. They're kept for reference only. To install or report a problem, use
`mod/install`, `mod/uninstall` and `tools/status-check` instead.

## What already records data?

| Question | Existing resource | What it saves |
|---|---|---|
| What does factory navigation send? | [Ford navigation recorder](test-sticks/record_ford_nav_autoinstall.sh) | Six-minute Ford navigation drive, then a parked 60-second bridge demo. Saves system and bridge logs in `record_N/`. |
| What does the bridge send while CarPlay is guiding? | [Bridge test v6b](test-sticks/bridgetest_v6_autoinstall.sh) | Parked 60-second demo, then six minutes of live CarPlay. Saves `cpnav.log`, system logs, process list and run details in `record_N/`. |
| What was happening when a fault appeared? | [Status stick](../tools/status-check/SyncMyMod/autoinstall.sh) | Copies the RAM log, both PPS objects once each, iAP2 configuration, process list, system log and service fingerprints into `status_N/`. The development version also copies the previous log generation when available. |
| What does the running bridge know? | [cpnav](../src/cpnav.c) | The [launcher](../mod/install/SyncMyMod/files/shell/carplay_cluster.sh) selects `/tmp/carplay_cluster.log`. Development builds log changed manoeuvres, state changes, withheld guidance, failures and sampled distances. Rotation keeps `.1`. The argument `-` disables logging. |
| How did SYNC start the services? | [Boot survey](test-sticks/recon5_boot_autoinstall.sh) | Copies selected boot scripts, configuration, listings, mounts and process information into `boot_N/`. |
| Which queue messages would simulated PPS input produce? | [Host simulation](../tests/live.c) | The recording McSend stub checks message order, payloads, failures and counts in memory. Its input is synthetic. |
| How much of a long route is shown, and is anything wrong? | [Route simulator](../tests/coverage.c) | Scores shown / blank / wrong turns and cluster off/on counts for modelled routes of 8–100 turns and harder cases. A model of Apple's behaviour, not a recording. Can score any cpnav.c revision. |

The two vehicle recorders follow `sloginfo -w` with a 30-second dump fallback.
Each takes one final `guidance_last.txt` snapshot. Both expect separate cpnav
and logmask binaries, can append to the RAM iAP2 configuration and use
[logmask](../tools/logmask.c) to change ClusterProxy logging in memory.
The logging addresses are build-specific. The self-check runs **after** the
write. It cannot validate the address beforehand. Use the status stick for
the [current vehicle trial](../docs/VEHICLE-TEST.md).

### Long-route evidence

The bridge already polls `guidance` in `run_live` and subscribes to
`guidance_maneuver?wait,delta` in `man_thread`. It merges deltas and logs
selected events. The status stick reads the two objects sequentially.
Neither the script outputs nor the event log guarantee a complete timeline
of both raw inputs. For issue #3, compare these existing logs with the
observed turn and time before deciding whether additional capture is needed.
Remove locations and other personal data from reports before sharing.

## Where to look before starting work

- [Engineering notes](../docs/NOTES.md) record the original logging failure,
  corrected self-check, Ford message sequence, street refresh, close-up view,
  arrival, rerouting and hybrid experiments. The original folders such as
  `~/work/r2` and `~/work/r6` are historical references outside Git.
- [Development record](../docs/DEVELOPMENT.md) links JaNeinHub's issues,
  test archive and separate display video. The archive includes the mapping
  test, variant table, ARM comparison harness and contributor test patch.
- [Host suite](../tests/run.sh) runs the [index and cache](../tests/index.c),
  [live loop](../tests/live.c), [projection](../tests/projection.c) and
  [route simulator](../tests/coverage.c) tests.
  Run `sh tests/run.sh` from the repository root. Pass the unpacked contributor
  archive directory to include the original roundabout test.
- [Build script](../src/build.sh) targets QNX 6.5 ARMv7 softfp. The bridge uses
  [framework exports](../src/pas_app_stubs.c), a [link stub](../src/stub/ns.c)
  and the [projection layout check](../src/ps_layout.h). Check for an existing
  compiler, sysroot and ignored outputs `src/cpnav`, `src/stub/out/` and
  `tools/logmask` before recreating the toolchain.
- The [installer](../mod/install/SyncMyMod/autoinstall.sh) packages its own
  bridge, launcher, artwork and [guidance block](../mod/install/SyncMyMod/files/other/guidance_block.cfg).
  Check the [uninstaller](../mod/uninstall/SyncMyMod/autoinstall.sh) alongside
  template or backup changes. The [main README](../README.md) covers normal
  use, compatibility, build settings and [licensing](../LICENSE).
