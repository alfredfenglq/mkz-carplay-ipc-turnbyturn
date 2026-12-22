# SYNC 3.4 CarPlay Cluster Directions

**By EliAnt.** Shows CarPlay turn-by-turn directions in the instrument cluster of Fords with SYNC 3.4, the way Ford's own navigation does: the turn arrow and distance, the next street, the close-up view about 30 seconds before each turn, distance to destination, and the destination flag on arrival. On cars with Ford's head-up display, the directions show there too, exactly as Ford's navigation does it.

Status: **beta**. Software-only: nothing on the car's hardware is added or changed.

## Tested on real vehicles, not bench units

Developed and tested by EliAnt on his own cars, in everyday driving with an iPhone over wired CarPlay:

| Car | Navigation | Cluster | Notes |
|---|---|---|---|
| Ford Focus Mk4 ST-Line | Factory SYNC 3.4 navigation | Factory hybrid cluster, retrofitted with a fully digital cluster | |
| Ford Focus Mk4 Titanium | Factory SYNC 3.4 navigation | Hybrid cluster with navigation sub-screen | Factory head-up display |

Both run SYNC 3.4 with the FMods jailbreak and FMods Tools.

| Navigation app | Result |
|---|---|
| Apple Maps | Works (both cars) |
| Google Maps | Works (Titanium) |
| Waze | Not supported: other projects report that Waze doesn't send CarPlay route guidance |

[JaNeinHub](https://github.com/eliant-code/sync3-carplay-cluster/issues/2) also tested **v1.1.3** on a 2018 European Fiesta Mk8 with a 16 GB non-navigation APIM, SYNC 3.4.21194, a retrofitted 12.3-inch digital cluster and FMods Tools 3.4 and 3.5. Wired CarPlay with Apple Maps and metric units showed turns, streets, close-ups, distance to destination, arrival and multiple stops after enabling turn-by-turn display in FORScan. This car had no HUD or hybrid cluster. See the limitations below.

Other configurations remain unverified. Reports are welcome (see [Reporting a problem](#reporting-a-problem)).

## Why this was possible

Everything needed was already in the car.

- **The iPhone already shares turn-by-turn directions.** CarPlay sends route guidance (each turn, the street name and the distance) to any car that asks for it.
- **SYNC 3.4 already had the pieces to receive it.** Its iPhone connection software supports route guidance; it just isn't switched on in Ford's settings, so SYNC never asks the iPhone for it.
- **The instrument cluster already knows how to show it.** On cars with factory navigation, SYNC already sends turn arrows, street names and distances to the cluster for Ford's own navigation and for Android Auto.

This mod connects those parts. It turns route guidance on, then passes the directions to the cluster in the form SYNC already uses. The capability was there all along on Ford's side; it was never connected for CarPlay. That's likely down to timing or certification rather than the hardware, and nothing here is a criticism of Ford's engineering. If anything, it's a credit to how complete the platform is.

## Requirements

- SYNC 3.4, jailbroken with **FMods** (Jailbreak + FMods USB Installer), and **FMods Tools 3.4 or newer**, the version it was tested with. The mod uses the Tools' start-up launcher and installer screen program. With older Tools the installer stops and says so, without changing anything.
- A car with factory navigation, or a cluster configured for turn-by-turn display. The non-navigation Fiesta needed the cluster setting enabled in FORScan. Other non-navigation configurations may need additional setup.
- An iPhone on wired CarPlay, or through an aftermarket wireless CarPlay dongle. Dongles are untested so far: they'll work only if the dongle passes CarPlay's route guidance through to SYNC. Reports welcome.
- Metric units are tested; miles/feet are untested.

## Install

1. Copy the contents of `mod/install/` (the `DONTINDX.MSA` file and the `SyncMyMod` folder) onto an empty USB stick.
2. With the engine off, plug in the stick, then start the car.
3. Wait for the install screen to say it's finished, then remove the stick. SYNC restarts.

The iPhone can be connected before or after SYNC starts. To upgrade, install the new version over the old one; there's no need to uninstall first.

**Going back to an earlier version:** install that version's install stick over the current one the same way, for example [v1.1.3](https://github.com/eliant-code/sync3-carplay-cluster/releases/tag/v1.1.3). There's no need to uninstall first. It's worth keeping a v1.1.4 stick handy when you try v1.1.5.

**After a SYNC software update:** reinstall FMods Tools first (FMods requires this after any SYNC update or downgrade), then reinstall this mod, because an update replaces the files the mod changes. The install stick keeps a log, `install_log.txt`, including this SYNC's software details.

## Uninstall

Do the same with `mod/uninstall/`. It removes the bridge program and the start-up script, removes exactly the block the mod added to the iPhone settings template (or restores the backup taken at install if that block was damaged), and removes the `CARPLAY_CLUSTER` entry from the installed-mods list. Keep an uninstall stick handy.

To pause the mod without uninstalling it, create the file `/fs/rwdata/fmods/mods/carplay_cluster/disabled`. Installing the mod again removes that file, which switches the mod back on.

## Known behaviour

- **Long routes.** Fixed in v1.1.4: on routes with more than ten turns, v1.1.3 could show an earlier turn's arrow and street ([issue #3](https://github.com/eliant-code/sync3-carplay-cluster/issues/3)). v1.1.4 follows the current turn instead. If it can't tell which turn is next, it leaves the arrow blank rather than showing a wrong one. v1.1.4 did that far too often, especially after a reroute, so the cluster kept dropping back to the compass. v1.1.5 fixes that. Use the CarPlay screen to verify directions.
- **Roundabouts and delay.** Fixed in v1.1.4, reported by JaNeinHub ([issue #2](https://github.com/eliant-code/sync3-carplay-cluster/issues/2)): roundabout exits are rounded to the directions every Ford cluster draws, and the cluster updates as soon as CarPlay does instead of up to ¾ second later.
- **Cold starts.** If navigation starts before FMods launches the bridge (about a minute after SYNC starts), several initial turns can be missing. Unplugging and replugging the phone brings them back.
- **Hybrid cluster fix on other SYNC versions.** The "arrows instead of Apple CarPlay" fix for hybrid clusters turns on only for SYNC builds it has been checked on (3.4.21194, 3.4.23188 and EliAnt's). On other builds it stays off safely.
- **Hybrid cluster:** the navigation sub-screen shows "Apple CarPlay" until a route starts. That's Ford's normal behaviour with CarPlay connected.
- **Arrival:** the destination flag counts down to 0.0 m and stays for about 15 seconds, or until you start the next leg of a multi-stop trip. Ford's own arrival screen (a chequered flag with no distance) isn't reproduced yet.

## Reporting a problem

`tools/status-check/` is a read-only diagnostic stick. It changes nothing. Copy its contents onto a USB stick and plug it in **while the problem is showing**, without restarting SYNC first (a restart clears the log, which is kept in memory). After about 20 seconds a popup says it's done; the results are in a `status_N` folder on the stick, including this SYNC's software details.

The results include your destination and street names, so share them privately or remove those lines first.

## Disclaimer

This project is not affiliated with, endorsed by or supported by Ford, Apple, Google or FMods. It requires a jailbroken SYNC unit. You install it at your own risk. It's provided as-is, with limited support.

## What it changes on SYNC

| Item | Location |
|---|---|
| Bridge program | `/fs/mp/apps/carplay_cluster/cpnav` |
| Start-up script (run by FMods' launcher) | `/fs/mp/scripts/fmods/carplay_cluster.sh` |
| Route guidance turned on for CarPlay | marked block appended to `/fs/mp/etc/mm/iap2_device_static.cfg` |
| Backup of the original template | `/fs/rwdata/fmods/mods/carplay_cluster/` |
| Mod entry | `CARPLAY_CLUSTER` in `/fs/mp/etc/installed_mods.txt` |
| Log (in memory, capped at 1 MB) | `/tmp/carplay_cluster.log` |

## How it works

1. **Get the directions.** SYNC's iPhone driver (mm-ipod) can already receive iAP2 route guidance, but Ford leaves it switched off. Adding `[gdisplay]` and `[guidance]` sections to the iPhone settings makes the iPhone send each maneuver, distance and street name, which mm-ipod publishes under `/pps/services/multimedia/ipod-cp/guidance*`.
2. **Translate them.** `cpnav` reads those, converts the maneuver types into Ford's cluster symbols, and sends them to the cluster program (`VS_ClusterProxyServer`) by two routes:
   - **Android Auto's route:** arrows, distance and next street, sent through `MM_GalService` (Ford's Android Auto service).
   - **Ford navigation's own route:** distance and time to destination, and "route ended". Android Auto's route can't carry these.
3. **Hybrid clusters.** The hybrid cluster only shows the arrows when SYNC reports Android Auto's projection-navigation status; with CarPlay's it shows "Apple CarPlay". While guiding, the bridge reports Android Auto's status, and when guidance ends it puts back exactly the status SYNC last sent, which it reads (read-only) from SYNC's projection service. If it can't read a valid one, it leaves the status alone.
4. **Match Ford navigation's behaviour.** A recording of Ford's navigation talking to the cluster showed what the bridge copies:
   - As you approach a turn (from about 400 m in town, further out on faster roads), Ford switches the distance unit code from 5 to 4. That's what brings up the close-up view with the street name. The bridge does it about 30 seconds before the turn, based on your speed (400 m to 1 km).
   - Ford sends the next street every 4 seconds, sends the current street blank, and sends the destination details once, on arrival.

Full reverse-engineering notes are in [`docs/NOTES.md`](docs/NOTES.md).

## About the installation screens

The install and uninstall sticks use FMods' installer screen program (`instutility`, part of FMods Tools), which every FMods mod uses. `instutility` displays a picture from SYNC's `/tmp` folder in place of its built-in one when the file is there, so this mod's sticks copy their own artwork (with the "Developed by EliAnt" credit) into `/tmp` just before the screen starts; SYNC's restart at the end clears it. Nothing of FMods' is changed. The line "FMods.net Installer Utility – Developed by Au{R}oN (A-TEAM)" in the top-left corner is drawn by `instutility` itself and credits the installer program.

## Repository layout

| Path | Contents |
|---|---|
| `mod/install`, `mod/uninstall` | Ready-to-copy USB stick contents |
| `tools/status-check` | Read-only diagnostic stick for problem reports |
| `src/cpnav.c` | The bridge |
| `src/pas_app_stubs.c` | Entry points and settings blocks that Ford's framework library expects every program to provide |
| `src/stub/ns.c` | Link-time stand-in for Ford's `libNS_FrameworkUnified.so` |
| `src/build.sh` | Build script |
| `tools/logmask.c` | Diagnostic: switches on the cluster program's detailed logging (in memory only) |
| `dev/test-sticks/` | Experimental sticks from development. **Developers only**: some change SYNC settings temporarily. |

## Building

The toolchain is a cross-compiler for QNX 6.5 on ARMv7 (softfp). It was built from:
- binutils 2.42 (Ubuntu source package);
- GCC 11.2 from [bigunclemax/gcc](https://github.com/bigunclemax/gcc), commit `a07570b`;
- the `qnx_6.5_sysroot-master` sysroot.

binutils configure line:

```
../configure LDFLAGS=--static --target=arm-fmods-nto-qnx6.5.0eabi --disable-nls --enable-lto \
  --disable-gdb --disable-gdbserver --disable-sim --disable-gprofng --prefix=$PREFIX
```

GCC configure line:

```
../configure --target=arm-fmods-nto-qnx6.5.0eabi --with-sysroot=$SYSROOT --prefix=$PREFIX \
  --with-float=softfp --with-arch=armv7-a --with-fpu=vfpv3 --enable-threads=posix --enable-languages=c++ \
  --enable-__cxa_atexit --with-default-libstdcxx-abi=gcc4-compatible --enable-shared --enable-static \
  --enable-multilib --disable-libgomp --disable-tls --disable-libssp --disable-libstdcxx-pch \
  --disable-libsanitizer --disable-nls --disable-werror --enable-gnu-indirect-function=no --disable-bootstrap
```

Then build the bridge and the diagnostic tool:

```
PATH=$PREFIX/bin:$PATH SYSROOT=/path/to/qnx_6.5_sysroot-master sh src/build.sh
```

This produces `src/cpnav` and `tools/logmask`. Copy `src/cpnav` to `mod/install/SyncMyMod/files/apps/cpnav` for a release. Do not use the build-specific logmask tool on unverified firmware.

## Credits

- Created by EliAnt.
- JaNeinHub: Fiesta testing and feedback (issues #2 and #3).
- FMods jailbreak, FMods Tools and the installer screen program: Au{R}oN / A-TEAM ([fmods.net](https://fmods.net)).
- The QNX GCC port: bigunclemax.

## Support the project

The mod is free and always will be. If it made your drive a little better and you'd like to say thanks, you can [buy EliAnt a coffee](https://buymeacoffee.com/elianto). ☕

## License

MIT with a no-selling agreement, the same terms FMods uses for its tools. See [`LICENSE`](LICENSE).

In short: free to use, share and modify for personal use, as long as you credit EliAnt and include the licence. You may not sell it, modified or not, or use it in a commercial product or service, without EliAnt's written permission. For commercial use, contact [EliAnt on GitHub](https://github.com/eliant-code).
