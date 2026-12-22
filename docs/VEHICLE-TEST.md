# EliAnt CarPlay Cluster Directions · v1.1.4-dev vehicle trial

> Historical: v1.1.4 has since been released through the normal installer. The checks below still describe what to compare on a car.

This separate QNX test binary comes from 4f081e8 on fix/tester-feedback-v1.1.4.
It is for experienced testers. It is not a USB installer. The production
installer still runs v1.1.3. Keep the normal uninstall stick available.
No test results for this build have been recorded on a vehicle.

## Before driving

1. Start with JaNeinHub's Fiesta (21194, digital, metric, non-navigation).
   Repeat on EliAnt's Australian Focus vehicles, including the hybrid and HUD.
   Record SYNC build, APIM, cluster, HUD, FMods Tools, app, region and units.
   Use wired Apple Maps first. Repeat the short control in Google Maps.
2. Use a known working v1.1.3 installation for its guidance template. While
   parked, use the documented disabled file and a full restart to keep the
   installed bridge stopped. Confirm with pidin that no cpnav is running.
   Leave Ford startup files and the installed binary alone. Do not use
   logmask or the historical recording sticks.
3. In your existing developer launch environment, copy the verified test
   executable to /tmp/cpnav-dev, make it executable and use the library path
   below. The SHA-256 of the executable must be
   646a58d6b42be5dddf1f1a634121d277ac6e02dd6d1186c8e035dcd53cec79e8.
   Only run one instance. Start parked with no navigation active.

```sh
export LD_LIBRARY_PATH=/apps/lib:/fs/mp/apps/usr/lib:/fs/mp/usr/lib:$LD_LIBRARY_PATH
unset CPNAV_ARRIVE_AA CPNAV_PS_PID
/tmp/cpnav-dev /tmp/carplay_cluster.log --demo 60
```

4. Confirm TEST ST, the right arrow, close-up, flag and final clearing on
   the digital cluster. For the live trial use the launcher's PID lookup
   below. Verify it identifies the running MM_ProjectionService. If in doubt,
   leave CPNAV_PS_PID unset and skip the hybrid trial. Keep the car parked
   for the first active route, cancellation and disconnect checks.

```sh
CPNAV_PS_PID=$(pidin ar | awk '/MM_ProjectionService/ && !/awk/ {print $1; exit}')
export CPNAV_PS_PID
/tmp/cpnav-dev /tmp/carplay_cluster.log --run 1800
```

The trial expires after 30 minutes. Finish the route before expiry and let
the process exit normally. Use a longer bounded run for a long route. Avoid
killing the bridge during a hybrid override. After an unexpected exit,
check for a stuck status and fully restart SYNC before further trials.

## Observations to record

Use a passenger or fixed camera. The driver should follow road signs and the
primary navigation display. Stop the trial safely on any wrong instruction,
stuck display, CarPlay interruption or SYNC instability.

- Start and cancel a short route. Record first-arrow time, next street, close-up,
  destination distance/time, and whether both name and icon clear. Repeat
  unplugged during active guidance while parked, then reconnect. Check that
  hybrid status returns to SYNC's actual connected or disconnected state.
- Compare the screen and cluster across turns 9→10, 19→20 and, if practical,
  99→100. Record missing arrows as well as wrong ones. An ambiguous list may
  blank the display even early on. Verify the previous name and icon disappear
  and a fresh turn returns when uniquely known. Record the visible instruction
  and elapsed time at each transition, including when the list stays unchanged.
- Try a legitimate route change, same destination reroute and two stops.
  Start the next leg during the 15-second flag hold. Confirm the final stop
  reaches zero, and check for stale names, hybrid flicker or HUD disagreement.
- Compare both views for left, straight, right, sharp and near-back roundabout
  exits where available. Check entry/exit and driving orientation. Compare
  ordinary turns, ramps and forks. Record metric and, if supported, imperial
  distances. Measure lag from paired frames. Check for recurring flashes.
- After a full restart, start phone guidance before the test process. Note
  missing early turns and whether the audio title stays in place. While
  parked, compare a reconnect and fresh route. No resubscription is attempted.
- Run the updated read-only status stick while the problem is visible and
  before restarting. Record the timestamps, status_N/sync_details.txt,
  guidance.txt, guidance_maneuver.txt and both installed_mod_log files if
  present. Keep private location data out of public reports. Compare process
  CPU and memory with the original under similar routes if available.
- After the run, remove the disabled file you created and fully restart to
  return to the original installation. Verify one installed process and
  normal behaviour. No test binary needs to be installed permanently.
