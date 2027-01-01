# Proton process integration

## Scope and validation status

VEXA routes supported x86 Linux ELF executables through FEX and supported Windows
PE executables through a separate Proton session. Selection uses executable
headers rather than the filename extension. Downloaded Steam games already use
the catalog path: `InstalledSteamPrograms` -> `CustomGuestStore` ->
`GuestInstaller` -> `GameActivity` -> PE dispatch. Windows launch arguments and
working directories are carried from Steam metadata. An explicit Windows launch
entry takes precedence over an untagged entry; an untagged entry is considered
only when the app declares Windows support. If a configured Windows launcher
is missing or unsupported, installation reports that failure rather than
silently substituting another EXE and losing its launch contract.

Linux Steam client `execve` calls inside FEX use the native dispatch path. The
separate Android-side `SteamworksHost.launchExecutable` adapter has no caller,
but the catalog's Play action does not depend on it. Neither catalog dispatch
nor Android account login establishes a working guest Linux Steam IPC session
or third-party launcher authentication.

This implements launch orchestration and an experimental real-X11 transport,
not complete Windows game support. On the connected Android device, a
GE-Proton10-34 `notepad.exe` window rendered through FEX and genuine headless
X11 after the recorded FEX fixes. Device artifacts also contain a later
`review-d3d11/proton-session.json` with Proton and wineserver exit codes 0 after
31.244 seconds. That successful process result alone does not verify correct
rendered frames. `review-wined3d-verified` instead records Proton exit code 3.
These historical artifacts have not been matched to the current source and
packaged binary hashes. No graphical game or FPS result is established by
those records.

Android does not provide Linux `/dev/shm`. Proton launch preflight creates a
private rootfs `dev/shm` directory (0700, with symlink directories rejected).
The Android FEX hooks map POSIX shared-memory create/reopen/unlink operations
there only during a tagged compatibility session. This is file-backed shared
mapping, not a tmpfs mount; ESYNC performance and crash-recovery behavior still
require device validation. `guest-tests/compat/proton_shm_test.c` exercises
cross-exec sharing, unlink and directory-FD operations. Enabling ESYNC alone
without the matching FEX hooks is insufficient: creation normally bypasses
FEX's read-oriented rootfs lookup.

## Process model

```text
Android runtime worker / Steam launch request
  -> inspect executable header
     -> x86 ELF: existing FEX runtime
     -> x86 PE: native session supervisor
          -> standalone vexaloader process
             -> FEX executes guest x86-64 Python
                -> VEXA Proton session script
                   -> upstream Proton entrypoint
                      -> Wine, wineserver, game and helper processes
```

The entrypoint is the upstream Python program, not a reimplementation of Proton
in Kotlin or C++. The installed bundle controls prefix setup, migrations, Wine
configuration and its DLL components. Guest Python keeps subsequent Linux
process execution inside FEX; Android's kernel is not expected to execute an
x86 Wine ELF through system-wide binfmt registration.

The standalone loader and FEX reexec integration are therefore essential for
subprocesses. Interpreter scripts, ELF architecture, descriptor-backed execution
and inherited environment must survive those transitions. A successful initial
Python launch is insufficient if a later Wine or wineserver exec fails.

Current support is pathname-based exec. FD-backed PE exec explicitly returns
`ENOTSUP`; descriptor-backed Linux re-exec and dirfd-relative execveat are not
claimed by the current trampoline ABI. These need a separate descriptor/argv
protocol extension before accepting an application that depends on them.

The supervisor isolates a process group and tags the session for cleanup.
Persistent compatdata is separate from transient process lifetime. The session
wrapper must account for Wine helpers and wineserver lifetime, rather than
assuming the first launcher process represents every game process.

## Deployment prerequisites

1. Install a **complete, pinned x86-64 Linux Proton distribution** using the
   modern `files/` layout. Keep the entire distribution, its modules, libraries,
   default prefix resources and version metadata together. A copied `proton`
   script or a standalone Wine executable is not sufficient. Legacy `dist/`
   packages and a separate ARM64EC Wine/FEX-DLL installation are different
   deployment models and are not this launch contract.
2. Supply a compatible guest glibc rootfs with **x86-64 Python 3 and its matching
   full standard library**, including native extension modules, plus the Linux
   userland and shared libraries needed by the selected Proton release. Python
   must run under FEX. Android Python, Android shell utilities and bionic
   libraries are not substitutes for these guest dependencies. Static inventory
   checks cannot prove dynamic-linker or runtime compatibility.
3. Supply a genuine **Linux Steam client installation**. Its
   `linux64/steamclient.so` is required by the launch preflight; retain the
   corresponding client installation and compatibility resources rather than
   copying only that file. VEXA's Android `libsteamclient.so`, JavaSteam login
   state and Linux x86 Steam libraries have different roles. Account login alone
   does not implement the Linux Steam IPC services required by every title.
4. Install the bundled VEXA guest session helper at
   `/opt/vexa/proton_session.py` in the deployed rootfs, or configure its path.
5. Provide writable persistent storage with Linux filename and symlink semantics
   for compatdata. Keep prefixes out of read-only runtime assets and document
   any per-game prefix migration before changing Proton versions.
6. Configure an explicit display backend as described below. The experimental
   real-X11 Vulkan bridge does not establish broad Wine or game compatibility.

For a trusted, already unpacked bundle, stage a new immutable version directory:

```sh
python tools/stage_proton.py --source /downloads/Proton \
  --destination /staging/proton-10 \
  --version proton-10 --rootfs /staging/proton-rootfs
```

`--source`, `--destination` and `--version` are required; `--rootfs` adds static
guest Python checks. The destination must be new and its final name must match
the version identifier. Use a filesystem that supports symlinks. The tool does
not download Proton, verify publisher signatures, or execute guest programs.
Its SHA256 manifest inventories staged content; it is not an authenticity or
game-compatibility certificate. A staging failure can leave a partial destination
for inspection. Packaging a complete rootfs and Proton bundle can substantially
increase artifact size; do not silently replace a user's existing runtime.

Deploy the staged distribution with a symlink/mode-preserving Linux archive
into the application's private directory. Do not put a full Proton distribution
through the current APK asset-tree copier: that copier does not preserve Linux
symlinks or executable modes. No Proton or Python binaries are bundled by this
change. The small VEXA session helper is installed independently by `ensureRuntime`.

Apply the checked-in external FEX changes, then rebuild both libraries:

```sh
python tools/apply_fex_compat.py --fex-root third_party/FEX
```

This adds PE-routing and standalone-exit hooks, preserves routing controls
across child environments, and transfers guest `LD_PRELOAD`/`LD_LIBRARY_PATH`
past the Android linker without applying them to native ARM64 binaries. It
also includes Android-specific filesystem, process-ID, memory-protection and
seccomp fallbacks needed by the observed Proton startup path. Rebuild
LinuxEmulation and VEXA together. The X11 Vulkan WSI hooks are no longer a
separate patch: they are committed in the VEXA FEX fork, and `tools/fex.lock.json`
pins the minimum commit. The check fails when the FEX checkout does not contain
that commit; Gradle runs it before configuring FEX:

```sh
python tools/apply_fex_compat.py --fex-root third_party/FEX --check
```

Every build writes `assets/build-manifest.json` (VEXA/FEX commits and dirty
diffs, patch states, FEX CMake options, static-library and thunk hashes). Each
launch writes `run_manifest.json` into the run's artifact directory, matching
the libraries mapped in `/proc/self/maps` against that build manifest.

## Configuration

The Android configuration file is `files/compatibility/proton.json`, relative to
the application's private files directory. Example device-side paths:

```json
{
  "protonPath": "/data/user/0/com.critical.vexaemulator/files/proton/proton-10",
  "rootfs": "/data/user/0/com.critical.vexaemulator/files/proton-rootfs",
  "steamClientPath": "/data/user/0/com.critical.vexaemulator/files/steam-linux",
  "dataRoot": "/data/user/0/com.critical.vexaemulator/files/compatdata",
  "python": "/usr/bin/python3",
  "displayBackend": "external-x11",
  "display": ":1"
}
```

These are examples, not instructions to assume the package's private path is
identical on every Android installation. `protonPath`, `steamClientPath` and
`dataRoot` describe device host paths; `python` is a guest path. File presence
must be checked after extraction onto the device.

The corresponding launch environment contract is:

| Variable | Meaning |
| --- | --- |
| `VEXA_PROTON_PATH` | Absolute device host path to the full Proton directory. |
| `VEXA_STEAM_CLIENT_PATH` | Absolute device host path to the Linux Steam installation. |
| `VEXA_COMPAT_DATA_ROOT` | Persistent host parent for per-game prefixes; defaults to `compatdata` beside the rootfs directory. |
| `VEXA_PROTON_PYTHON` | Guest x86-64 Python ELF; default `/usr/bin/python3`. |
| `VEXA_PROTON_ROOTFS` | Optional separate pinned guest rootfs; defaults to the launch rootfs. Keeps real Wine/X11 dependencies separate from native-game fake libraries. |
| `VEXA_PROTON_SESSION_SCRIPT` | Guest helper; default `/opt/vexa/proton_session.py`. |
| `VEXA_PROTON_DISPLAY_BACKEND` | Explicit `external-x11` or `headless`. |
| `DISPLAY` | Required for `external-x11`; must reach the actual configured server. |
| `SteamAppId` | Required nonzero numeric ID; use a stable private ID for non-Steam games. |

Each game uses `<dataRoot>/<SteamAppId>` as `STEAM_COMPAT_DATA_PATH`; Proton's
Windows prefix is its `pfx` subdirectory. The dispatcher sets the Steam client
and game installation paths and defaults `SteamGameId` to `SteamAppId` when
absent. Keep the same stable ID to retain that game's prefix. Do not point
`STEAM_COMPAT_DATA_PATH` directly at `pfx` or share one default prefix among games.

Proton controls its Wine DLL and library configuration. Do not insert Android
host `.so` directories into guest `LD_LIBRARY_PATH` or manually force a global
`WINEDLLPATH`. Version-specific overrides should be explicit game settings.
`PROTON_LOG=1` enables upstream logging; VEXA directs Proton logs to the launch
artifact directory.

## Graphics boundary

PE launch fails explicitly until a display backend is configured:

- `external-x11` requires `DISPLAY`, a genuine accessible X server, compatible
  guest X11 client libraries and a working Vulkan/GL presentation transport.
  VEXA can start the pinned Termux:X11 server from the headless activity. The
  experimental WSI shares Android hardware buffers with the server through
  DRI3/Present; a Wine Notepad window has rendered, but no game frame has.
  The guest rootfs must provide working Linux graphics and audio libraries.
- `headless` permits non-GUI process/prefix probes. It does not make graphical
  games render into VEXA's Android Surface.

The existing fake X11 libraries remain suitable only for their native-game
path. Wine uses real shared X server state, so compatibility sessions route to
the genuine server. Native Linux ELF games retain their existing direct
Android Vulkan/ANativeWindow path and do not pay for the Proton X11 path.

The Android `ANativeWindow*` stored in the runtime worker is process-local.
After standalone exec, a numeric pointer or inherited environment value cannot
restore it. Native Surface Parcel helpers require API 34 and real Binder object
transport. Raw Parcel bytes do not transfer those object references, and ordinary
apps cannot register arbitrary global native Binder services.

The current bridge imports `AHardwareBuffer` images into Vulkan and passes them
to the X server through DRI3/Present. It does not copy every frame through CPU
memory. Headless PNG capture is an optional diagnostic mode, disabled by
default. The WSI is still limited to a narrow set of surface and swapchain
features. Basic KHR v2 acquire, capabilities and format queries map to the
existing surface behavior; unsupported extension chains fail explicitly.
Presentation waits for the relevant Vulkan release
submission to complete before handing its buffer to X11; it no longer waits
for the entire queue to become idle. This still blocks the presenting thread
per frame. Explicit fence transfer to X11, pipelining and actual frame timing
remain follow-up work.

Pin DXVK/VKD3D to the supported driver capabilities of the chosen deployment.
Do not automatically select the newest component based only on Vulkan being
present: current DXVK 3.x advertises Vulkan 1.4 requirements and no first-party
Android/mobile driver support. Native Linux Vulkan rendering in VEXA does not
validate Wine's Vulkan WSI or Windows game feature requirements.

## Device acceptance still required

The headless Wine GUI, normal exit-code propagation and Stop cleanup probes
now pass. Next check direct and Steam-originated ELF/PE routing, arguments
with spaces, input, audio, and representative games. Descriptor-backed PE
exec remains unsupported. Record actual frame timing before making performance
claims.

## Checks and observations through 2026-10-16

- Rebuilt patched FEX `LinuxEmulation` for Android ARM64 successfully.
- Built and linked VEXA `vexa` and `vexaloader` targets successfully.
- Kotlin `compileDebugKotlin` passed with the new Steam request adapter/settings.
- Native strict syntax checks and Python byte-compilation passed. Classifier
  fixtures were syntax-checked, not executed on this host.
- Verified the linked library exports the PE, standalone-loader and loader-main
  entrypoints; verified the FEX patch is applied and whitespace checks pass.

- On the connected Android device, real headless X11 exposed an X.Org window;
  a FEX child process returned successfully. GE-Proton10-34, a Linux Steam
  client and a Debian x86-64 rootfs were staged for probes.
- A Proton prefix was created. A first wineserver attempt died under Android
  seccomp on host syscall 449 (`futex_waitv`). With the Android fallback patch,
  wineserver reported server-side synchronization but next failed to load
  `l_intl.nls`. The file existed in the staged Proton distribution.
- Subsequent FEX PID, mmap and seccomp patches check as applied, including the
  optional X11 Vulkan patch. Remaining Bionic-cached PID calls in the startup
  and thread path were changed to the raw-safe FEX helper. Steam SDK links now
  fail preflight explicitly if they cannot be created.
- Android launch routing now reads executable headers: catalog PE requests
  enter the real-X11 Proton activity; ELF requests retain the direct Android
  Surface path. A Steam-origin request can use the new adapter, but no Android
  callback invokes it yet. Guest Linux Steam client `execve` is handled by FEX.
  Headless PE launches select real X11 automatically.
  The focused classifier tests and combined debug APK/unit-test build passed.
- On Xiaomi 2407FPN8EG, the 2026-10-16 debug APK ran Proton
  `files/lib/wine/x86_64-windows/notepad.exe` as App ID `90000006` via
  `HeadlessLaunchActivity`, FEX, GE-Proton10-34 and the real X server. The
  headless capture showed the Notepad menu, blank editor and status bar.
  Wine loaded `wineboot.exe`, `user32.dll` and `gdi32.dll`; the previous
  `l_intl.nls` error and syscall-449 SIGSYS did not recur in this attempt.
  This probe used `PROTON_USE_WINED3D=1`; it does not validate DXVK or Vulkan
  game presentation.
  Issuing the activity's Stop command removed the standalone loader and
  X-server processes. `proton-session.json` remained at `starting` because
  Stop intentionally terminates the session rather than recording a normal
  exit. This is a GUI smoke test, not Windows game compatibility proof.
- Reusing the `90000006` prefix, `cmd.exe /c exit 0` ended normally after
  71.783 seconds. `proton-session.json` recorded `proton_exit=0`,
  `wineserver_exit=0` and `exit_code=0`; no standalone loader processes
  remained. This validates the normal session completion path on this device.

## Upstream references

- [Valve Proton entrypoint and environment handling](https://github.com/ValveSoftware/Proton/blob/proton_10.0/proton)
- [Valve Proton distribution and runtime options](https://github.com/ValveSoftware/Proton)
- [FEX Proton notes](https://wiki.fex-emu.com/index.php/Proton)
- [FEX exec and execveat handling](https://github.com/FEX-Emu/FEX/blob/main/Source/Tools/LinuxEmulation/LinuxSyscalls/Syscalls.cpp)
- [FEX ARM64EC unixlib architecture](https://fex-emu.com/FEX-2607/)
- [Wine X11 driver initialization](https://github.com/wine-mirror/wine/blob/master/dlls/winex11.drv/x11drv_main.c)
- [Wine X11 Vulkan WSI](https://github.com/wine-mirror/wine/blob/master/dlls/winex11.drv/vulkan.c)
- [Android native window APIs](https://developer.android.com/ndk/reference/group/a-native-window)
- [Android hardware-buffer transport](https://developer.android.com/ndk/reference/group/a-hardware-buffer)
- [Android Binder reference transport](https://developer.android.com/reference/android/os/IBinder)
- [AOSP application service registration restrictions](https://android.googlesource.com/platform/system/sepolicy/+/refs/heads/android15-tests-release/private/app_neverallows.te)
- [DXVK driver requirements](https://github.com/doitsujin/dxvk/wiki/Driver-support)

## 2026-11-14 implementation and device verification

The current debug build was built and installed on Xiaomi 2407FPN8EG. This
review changed the scoped Wine GLX once workaround, ABI-aware preload staging,
Steam Windows launcher metadata selection and old-swapchain retirement.
ESYNC remains off by default but accepts an explicit PROTON_NO_ESYNC=0;
FSYNC remains disabled because the Android FEX compatibility session deliberately
returns ENOSYS for futex_waitv to avoid seccomp SIGSYS.

Validation:
- assembleDebug succeeded; 18 focused Kotlin tests passed (4 ProtonLaunch,
  14 SteamDepotSelection).
- Android WSI state harness passed retirement, blocked-acquire wakeup,
  already-acquired presentation, synchronization and teardown regressions.
- x86_64 once regression under FEX passed 24-thread initialization, cancellation
  retry, ordinary recursive-once semantics and Wine-scoped reentry.
- GE-Proton10-34 ran vexa_d3d11_clear.exe through real X11 and DXVK: captured
  output shows D3D11CreateDeviceAndSwapChain S_OK, feature level 0xb000,
  render-target creation and successful Present with the colored surface visible.
  Session and wineserver exited 0 after 27.266 seconds; 20 captured frames.
  Evidence: build/proton-d3d11-20261114.png and
  build/proton-review-20261114/baseline-{session,manifest}.json.

This verifies a small D3D11 graphics program, not GTA V, Rockstar authentication,
full guest Steam IPC, 32-bit game runtime behavior or sustained game performance.
The i386 preload builds and has matching symbol versions, but only x86_64
execution was tested here. The Wine-module reentry exception remains a targeted
compatibility workaround rather than a replacement for a Wine-side root fix.

Final follow-up: ESYNC initially failed at shm_open (ENOENT), then bad-fd mmap.
Creating dev/shm alone did not help because O_CREAT skipped FEX rootfs lookup.
The new Android Proton-only /dev/shm mapping fixes create/reopen/unlink and
provisions private storage. The guest cross-exec shared-memory regression
passed on device. Rebuilt GE-Proton D3D11 with ESYNC enabled then rendered the
colored surface and successful Present, exited 0 (including wineserver) after
19.911 seconds. Evidence: build/proton-review-20261114/esync-frame.png,
esync-session.json and shm-probe.log. These timings are startup/probe durations,
not a controlled performance comparison. All 49 Kotlin tests pass; final
assembleDebug succeeds. ESYNC remains opt-in pending actual-game validation.

## Brotato color and audio correction (2026-11-14)

Windows Brotato uses the GL/X11 path on this device. Both GL and Vulkan
presentation buffers now use BGRA storage, matching pinned Xlorie's channel
interpretation; the Vulkan surface advertises the BGRA UNORM/sRGB pair.
The Mali device accepted BGRA AHB allocation. This replaces the earlier RGBA
restriction; other GPU stacks still need device validation.

The ALSA bridge previously restarted its stopped source repeatedly. Playback
accounting now uses OpenAL's actual sample offset, including zero remaining
samples at the queue end; reclaim no longer restarts already-played buffers.
The buffer pool accommodates Wine's small writes, and period negotiation uses
at least 20 ms with four periods of capacity to tolerate the host mixer cadence.
Restart waits for two periods of data. The separate Proton rootfs receives the
updated audio bridge via the compatibility-helper installation path.

Validation: debug build and 49 Kotlin tests passed. WSI state regressions passed
on Android. Guest audio accounting regression passed under FEX. Visible
GameActivity Brotato reached WAVE 2 with correct red logo/text/enemy markers.
At approximately 113 seconds of audio feeding, the log contained only the
initial source start (AL_INITIAL), no stopped-source restart loop; the PCM queue
stayed supplied. This is objective underrun evidence, not a claim of a recorded
listening test or exhaustive long-session validation. Evidence is in
build/brotato-visible-review/{color-audio-final.png,gameplay-fixed.png,audio-fixed.log}.
No headless game or instrumentation lifetime was used for this run.

## Steam transport, CDN and Windows Dead Cells verification (2026-11-14)

Steam CM health now survives client replacement; failed handshakes complete
pending waits instead of waiting out the full deadline. Prefer directory-provided
WSS endpoints on port443, retaining normal fallback. The Android WebSocket
adapter uses OkHttp so domain-specific network policy uses hostname-aware TLS
verification. Ktor CIO previously failed with CertificateException requiring
hostname-aware checkServerTrusted. No certificate validation was disabled.

SteamPipe uses the logged-in client CellID and filters eligible CDN/SteamCache
servers for this app. Endpoint selection follows current DepotDownloader:
retain the working endpoint and advance on failure; stale simultaneous errors
do not skip the healthy replacement. Android HTTP permission is scoped to
steamcontent.com and steampipe.akamaized.net, which Steam advertises for encrypted,
checksummed content. JavaSteam Client.close must not shut down the shared
configuration HTTP dispatcher. Download cancellation now distinguishes explicit
user cancellation from transport interruption. Shared metadata queries survive
navigation from catalog to game details.

References:
- https://github.com/SteamRE/DepotDownloader/blob/master/DepotDownloader/CDNClientPool.cs
- https://github.com/SteamRE/SteamKit/blob/master/SteamKit2/SteamKit2/Steam/WebAPI/ContentServerDirectoryService.cs

Device observations: OkHttp Steam login completed approximately one second after
CM selection. CellID190 returned three global CDN endpoints despite a request
limit of32. Transfer reached roughly9-12.5MB/s and completed the Windows
Dead Cells install (app588650, deadcells.exe, PE i386). VPN became active during
the transfer; this was not a controlled comparison, so improvement cannot be
attributed solely to code changes. Build/unit checks:51 tests passed.

Visible GameActivity tests: default deadcells.exe exited1 after19.585s; packaged
Windows deadcells_gl.exe exited1 after9.625s. Diagnostic launch recorded
/lib/ld-linux.so.2: could not open in the Wine child process; Proton rootfs has
no i386 loader and only the GLX once shim in its i386 directory. Main native
rootfs does have an i386 runtime, but blindly copying native fake X11 libraries
into the real Wine rootfs would be incorrect. Gameplay, sound and controls were
therefore not validated. Evidence: build/deadcells-dx-review.tar and
build/deadcells-diagnostic.tar. No headless game launches were used.

## Valve's ARM64 Steam client for protected games (2027-01-01)

Games wrapped by Steam's own protection (an executable section named `.bind`) refuse to start without a
running Steam client. For these VEXA starts Valve's ARM64 Linux client, signs it in with the saved
session, and lets the game continue when the client is logged on. Other games never start it.
`VEXA_STEAM_CLIENT=1` or `=0` in the launch environment overrules the choice. Nothing of the protection
is removed or emulated.

- `scripts/steam_client.py` builds the client's tar from the packages pinned in
  `scripts/device/steam-arm64.lock.json`; `deploy.py` installs it to `files/steam-arm64`. The client is
  Valve's and is in neither Git nor the APK. `--update` pins the version Valve offers now.
- `steam_loader.c` (`libvexasteamld.so`) is the only program Android has to start. It maps the client's
  glibc loader and answers the system calls Android kills apps for.
- `steam_compat.c` is preloaded into the client (`libvexasteamcompat.so`) and, in a small variant, into
  the emulated game (`libvexa_steam_game.so`): shared memory, name lookup, paths and programs the client starts.
- `SteamClientHost.kt` starts it after the X server is up, watches `logs/connection_log.txt`, writes
  `sipc/ready` (or `sipc/failed`), and stops it with the game. `proton_session.py` waits for that file.
- Output of the last run: `files/steam-arm64/logs/vexa-client.log`.

Limits: an internet connection is needed at each start, and the client works only with the x86 Proton
runtime, so these games do not use Proton VEXA yet.

## Fast x87 for 32-bit Windows games (2027-01-01)

Dead Cells stalled for 50-60 ms about eight times a second in gameplay. Its sound thread spent most of its
time in FEX's software 80-bit arithmetic while holding a lock that the main thread needs. 32-bit Windows
games now start with `FEX_X87REDUCEDPRECISION=1`; Windows itself starts programs with 53-bit x87 precision.
FEX's stack pass keeps 64-bit integers exact when they are only copied with `fild`/`fistp`.

Measured on the phone: an x87 filter went from 66.3 ms to 2.6 ms with the same result, and Dead Cells from
50-59 FPS to 84-114 FPS over about 110 seconds of play. `FEX_X87REDUCEDPRECISION=0` in the launch environment
restores the exact mode.

### Frames queued ahead (2027-01-01)

Dead Cells (D3D11, blit model, one back buffer) ran the CPU and the GPU in turns: DXVK capped the
frame latency at the back buffer count, so at one frame. Our DXVK now allows one more for blit model
swap chains, as its D3D9 side always did. The game thread's wait for the GPU fell from 1.4 s to
0.01 s per 5 s. The frame rate stayed near 100 because the phone's power limits then leave the game
thread as the bottleneck: about 11.7 million cycles per frame at 1.3 GHz, 64% of it in the game's own
code. Measured without a gain worth having: esync (fewer wineserver waits, no fewer cycles) and no TSO
(7% fewer cycles, unsafe). Loading a save is 47% HashLink memory management and 24% PNG decoding;
translating code is 1.4%, so a translation cache would not help there.

### Loading work as native code (2027-01-01)

Four guest routines that dominate loading in Dead Cells run as ARM64 code inside FEX: PNG Paeth filter,
zlib `inflate_fast`, and HashLink's allocator and garbage collector mark loop
(`FEX/Source/Tools/LinuxEmulation/NativeRoutines.h`). FEX recognises them by size and hash when it first
translates them, so a different library version simply runs as before. Rare cases (new page, full mark
stack, broken heap) go on in the guest code in the middle of the routine. `VEXA_NATIVE_ROUTINES=0` turns
them off. Each was compared with the game's own DLL code on random and broken inputs: no difference.

| Same save, phone warm | off | on |
|---|---|---|
| Loading the save | 25.9 s, 24.7 s | 20.4 s, 20.4 s |
| Main thread CPU time up to the menu | 25.2 s, 26.1 s | 20.9 s, 21.0 s |

Measure allocator changes on real heap pages, not on made-up ones. A version that looked at 16 blocks at
once was 2.4x faster on full synthetic pages but 20% slower than the guest's algorithm on pages copied
from the game, where there is a gap after every 2 to 11 objects. The version in use is 25 to 32% faster there.

### Frames without the X server

The X server draws each finished frame once more, at the full size of the phone's screen, and that costs
half a CPU core. While a game's window fills the X screen exactly, no other window is over it and the
pointer is invisible, its frames go to Android's compositor instead (`x11/direct_present.h`), as a layer
over the X server's view (`x11/direct_display.cpp`, in the activity). This is checked twice a second;
otherwise the X server draws as before. The log names the route and the reason: `frames go straight to the
display` or `frames go through the X server: ...`. `VEXA_DIRECT_PRESENT=0` in a game's environment turns it
off. OpenGL games always use the X server.

What the phone (Mali-G720, MT6989, Android 16) taught, and the code relies on:

- **Only RGBA buffers.** SurfaceFlinger aborts when it composes a `HAL_PIXEL_FORMAT_BGRA_8888` buffer with
  the GPU (`Unable to generate SkImage`) and takes the phone's whole interface down. The activity refuses
  every other format. On Arm GPUs `vulkan_wsi.cpp` lists `R8G8B8A8_UNORM` first and our DXVK takes the
  first of the two 8-bit orders; games that still choose BGRA keep using the X server.
- **Turned buffers.** The panel is upright, and the display hardware turned a landscape layer only 64 times
  a second whatever its size. The GPU turns the frame at the game's resolution (`x11/quarter_turn.cpp`),
  and then 144 Hz is reached. That small pass is the one copy left.
- **Six images.** Android holds a buffer for about 30 ms, so these swapchains get six.

Dead Cells, standing in the first room at 1280x720 with the phone at 39 C: 139 FPS and 96% of the frames one
refresh after the last one, against 110-121 FPS and 71-82% through the X server. The VEXA process itself
fell from 49% to 12% of a core.

### Performance overlay

The line at the bottom of the screen shows frames per second, the slowest frame of the last second, the
load of all VEXA processes over all cores and the battery temperature. It is on by default and has a switch
in the side menu that works during the game. Every route that shows a frame calls `Vexa_FrameShown`
(`runtime/frame_counter.cpp`), which counts it in the shared file `tmp/vexa-frames`; `GameStats.kt` reads it once
a second. Linux games that present through Vulkan themselves are not counted. Android gives applications no
GPU load on this phone, so that is only in the DXVK overlay below.

The "DXVK details" switch sets `DXVK_HUD=fps,cpuload,gpuload,compiler,left=20`. `cpuload` and `left`
exist only in our DXVK: the load of the whole process over all cores and of the thread that created the
swap chain, and an offset in percent of the width that keeps the text between the touch buttons.
