# Windows games: Proton VEXA

Windows games run on Proton VEXA: Wine built as native ARM64 code, so only the game itself is emulated, by
FEX's Windows modules (`libarm64ecfex.dll`, `libwow64fex.dll`). There is no setting for it. The launcher reads
the executable's header, not its name: PE files come here, x86 Linux ELF files go through FEX directly.

Steam and Epic games take the same way, and there is no other one: the x86 Proton that ran inside FEX was
removed on 2027-01-02. Dated reports in this directory may still describe it.

Direct3D 8 to 11, Vulkan and OpenGL work. Direct3D 12 is untested.

## Process model

```text
GameActivity -> ProtonLaunch.prepare -> ProtonVexa.prepare (environment, prefix, links)
  -> runtime worker -> RunProtonVexa (runtime/compat_launch.cpp)
     -> Wine (ARM64) -> wineserver and helper processes, through protonvexa/exec_bridge.c
        -> game code, translated by FEX inside Wine
```

- Program: `files/proton-vexa`. `deploy.py` keeps it equal to the Wine tree on the PC (`vexa.wineTree` in
  `local.properties`); `scripts/build_proton_vexa.py` builds that tree from Valve's source and
  `scripts/patches/proton`.
- Prefix of a game: `files/compatdata-vexa/<SteamAppId>/pfx`. Keep the same ID to keep the prefix. Games
  outside Steam need a stable private ID.
- Graphics: our DXVK for ARM64EC (64-bit games) and i386, a real X server at 1280x720, and `x11/vulkan_wsi.cpp`, which
  passes hardware buffers to it without copying frames through the CPU.
- OpenGL: see below.
- Environment: `ProtonVexa.environment`. Paths of the runtime cannot be overridden by a launch; `PROTON_*`
  variables have no effect.
- `scripts/launch_windows_game.py` starts one executable on the phone for tests.

## OpenGL

Android's driver only knows OpenGL ES. FEX's GL library (`third_party/FEX/ThunkLibs/libGL`) translates desktop
OpenGL for x86 Linux games; Wine uses the same code without the emulator:

```text
opengl32.dll -> win32u (EGL, WINE_USE_EGL=1) -> libEGL.so.1 = libvexaegl.so (protonvexa/egl.cpp)
  -> libvexagl.so (protonvexa/native_guest.cpp: FEX's guest half, compiled for ARM64)
     -> thunks/host/libGL-host.so (VEXA_GL_HOST) -> Android's driver
```

- The two halves find each other by hashes. Build them from the same FEX tree.
- `libEGL.so.1` must be loaded with `RTLD_LOCAL` (patch 0011): its names are the driver's own.
- There is one config, RGBA8 with D24S8, and every context has the version the translator reports.
- The host half draws the finished frame into a shared buffer, turned for the panel when it goes straight to
  Android, and hands it over with a fence. Nothing waits for the GPU with `glFinish`.

Brotato for Windows on the 144 Hz phone, 2027-01-02: 144.0 FPS in the menu and 142.2 in the first wave, 98.7 % of
the frames on time. The same menu through the X server had 127.5 FPS, 86.6 % on time.

## Windows without the X server (winevexa.drv)

With "Direct display" on a game's page, or `VEXA_GRAPHICS_DRIVER=vexa` in its environment, Wine shows its windows through a driver of our own
(`scripts/patches/proton/0010-winevexa-drv.patch`) and the game needs no X server. `x11` is the default. Linux games and phones older than Android 12 always use the X server.

Valve's Steam client does need one. `WineSession` then starts it for the client alone, without a renderer: nobody sees its
windows, and the game never connects to it.

The app side (`winedrv/compositor.cpp`, in the activity) only puts pictures where it is told: Wine itself
moves, stacks, resizes and activates windows, as in a virtual desktop. Each top-level window is a layer of
Android's compositor and a game's picture is a layer inside its window, so the X server's extra draw is gone.

- **Connections** (`winedrv/protocol.h`, 64-byte records). Each Wine process has one for windows, cursor, modes and
  clipboard. Each window's GDI content and each swapchain has one more, because receiving an `AHardwareBuffer`
  from a socket may swallow what follows it; the sender waits for `READY` after each buffer.
- **GDI content** goes from Wine's bitmap into up to three RGBA buffers, only where it changed.
- **Vulkan**: `winedrv/driver_wsi.cpp` stands before `x11/vulkan_wsi.cpp` and takes Xlib surfaces without a display,
  whose window number is the driver's surface number (always above 32 bits). The game draws in its own format, BGRA
  included; the GPU turns the frame into one of six RGBA buffers. This holds for windowed games too.
- **OpenGL**: `x11/gl_present.cpp` sends the frames over the same kind of connection. `vexa_surface_size` in `egl.cpp` tells it
  the window's size, and a surface gets a 32-bit stand-in number from `kGlDriver` on, because the translator has no room for more.
- **Input** goes to the oldest process, the one that owns the desktop. The app keeps the cursor's position, so moving
  it costs no round trip. A hidden cursor that the program keeps putting back is taken for a camera, and then only
  distances are sent.
- **Modes**: programs get a list of usual sizes, and the display hardware scales.
- When the app goes away, the driver and the swapchains drop what they have and the game runs on unseen.

`python guest-tests/winedrv/run.py <clang++>` tests the protocol and the logic on the PC, and that the headers in
the patch are the app's.

## Saves and the user's name

The Windows user is `steamuser`, as in Valve's Proton (patch 0012). GameNative's patches call it `xuser`, and the
builds of 2027-01-01 and 2027-01-02 did so, too: games then saw an empty profile next to the one with their saves.

## FEX changes

The checked-in FEX changes are applied with the first command; the second only checks, and Gradle runs it
before configuring FEX. `scripts/fex.lock.json` pins the minimum commit.

```sh
python scripts/apply_fex_compat.py --fex-root third_party/FEX
python scripts/apply_fex_compat.py --fex-root third_party/FEX --check
```

Every build writes `assets/build-manifest.json` (commits, patch states, FEX options, hashes). Each launch
writes `run_manifest.json` into the run's artifact directory, matching the mapped libraries against it.

## Steam transport and CDN (2026-11-14)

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

## Epic games (2027-01-02)

`files/tools` is a 56 MB Debian tree with Python 3.11 and the X server's keyboard data
(`scripts/stage_tools.py`, pinned in `debian-bookworm-tools.lock.json`). Legendary runs there under FEX:
Android's own C library lacks the shared memory and semaphores its downloader needs.

- `LegendaryBackend.prepareLaunch` runs the action `launch` of `epic_backend.py` before each start. It signs in,
  applies the Rockstar preparation where needed, and writes folder, program and arguments to a private file.
- The arguments hold Epic's one-time exchange code. `RunProtonVexa` reads the file and deletes it; the result,
  the logs and the run manifest never contain them, and `WINEDEBUG` is `-all` for Epic games.
- Prefix: `files/compatdata-vexa/epic-<hash>/pfx`. `SteamAppId` is 0, never a made-up identity.

Checked on the phone: the backend check with network, a start with Epic's arguments from a local offline test
entry, and the message without an account. Not checked yet: a real account, a download and an owned game.

## Valve's ARM64 Steam client (2027-01-01, for all Steam games since 2027-01-02)

Games wrapped by Steam's own protection (an executable section named `.bind`) refuse to start without a
running Steam client. For these VEXA starts Valve's ARM64 Linux client, signs it in with the saved
session, and lets the game continue when the client is logged on.

Other games quit without Steam too (Bloons TD 6: `SteamApi_Init failed`), and their files do not tell.
So every Windows game with a Steam app id started from the library gets the client. The switch "Steam
client" on the game's page turns it off; the game then starts faster and offline. Epic games and direct launches by scripts only follow the `.bind` rule.
`VEXA_STEAM_CLIENT=1` or `=0` in the launch environment overrules the choice. Nothing of the protection
is removed or emulated.

- `scripts/steam_client.py` builds the client's tar from the packages pinned in
  `scripts/device/steam-arm64.lock.json`; `deploy.py` installs it to `files/steam-arm64`. The client is
  Valve's and is in neither Git nor the APK. `--update` pins the version Valve offers now.
- `steam_loader.c` (`libvexasteamld.so`) is the only program Android has to start. It maps the client's
  glibc loader and answers the system calls Android kills apps for.
- `steam_compat.c` is preloaded into the client (`libvexasteamcompat.so`): shared memory, name lookup, paths
  and programs the client starts.
- `SteamClientHost.kt` starts it after the X server is up, watches `logs/connection_log.txt`, writes
  `sipc/ready` (or `sipc/failed`), and stops it with the game. `RunProtonVexa` waits for that file.
- The game's side is Proton's own: Wine replaces `steamclient.dll` with its `lsteamclient`, which loads Valve's
  Android library `files/steam-arm64/androidarm64/libsteamclient.so` (`WINE_ANDROID_STEAMCLIENT`) and needs
  `libc++_shared.so`. That library reaches the client over TCP on 127.0.0.1, ports 57343 and 57344, so the game
  needs no shared memory with it. Proton's `steam.exe` writes the registry keys and starts the game from the
  game's own folder.
- The protection turns off data execution prevention. Wine then makes all memory executable, which Android
  refuses for the stack in use; `mprotect` in `protonvexa/exec_bridge.c` leaves that stack as it is.
- Output of the last run: `files/steam-arm64/logs/vexa-client.log`.

Checked on the phone on 2027-01-02: Dead Cells (app 588650, 32-bit) plays, 143 FPS at the start of a run, with
sound and its earlier save. Sign-in takes about 12 s.

Many games keep their saves in a folder named after the Steam account, and in another one (`0`, `user`) without the client.
Brotato carries its old saves over by itself; Megabonk does not.

Limits: an internet connection is needed at each start. The client uses 660-860 MB (PSS and swap, nine processes) and
about 4-10% of one core beside a running game.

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

The X server owns the windows, the pointer and the input. It never gets a game's frames: drawing each one
once more, at the full size of the phone's screen, cost half a CPU core. All Vulkan, DXVK and OpenGL games
send their buffers to the activity (`x11/direct_present.h`, `x11/vulkan_wsi.cpp`, `x11/gl_present.cpp`),
which hands them to Android's compositor as layers over the X server's view (`x11/direct_display.cpp`).
There is no other way and no switch.

One thread of the activity asks the X server ten times a second where each game's window is and which
windows are in front of it, and follows the pointer, which has a layer of its own. A game's layer is
stretched to its window; where something covers it, only the rest is shown, as several cropped layers of
the same buffer. What windows draw without Vulkan or OpenGL still comes from the X server's view below. A
window in front with transparent parts shows that view through them, not the game.

Without the view (the app is in the background, or the headless launcher runs the game) frames are dropped
at about 60 per second and the game runs on. The headless launcher's screenshots therefore lack the game.
The log says `frames go straight to the display`, `the game view went away` or `nobody shows the frames
yet`; logcat's `VexaDirect` has the window's place.

What the phone (Mali-G720, MT6989, Android 16) taught, and the code relies on:

- **Only RGBA buffers.** SurfaceFlinger aborts when it composes a `HAL_PIXEL_FORMAT_BGRA_8888` buffer with
  the GPU (`Unable to generate SkImage`) and takes the phone's whole interface down. The activity refuses
  every other format. On Arm GPUs `vulkan_wsi.cpp` lists `R8G8B8A8_UNORM` first and our DXVK takes the
  first of the two 8-bit orders; a game that chooses BGRA or sRGB gets it, and the turning converts it.
- **Turned buffers.** The panel is upright, and the display hardware turned a landscape layer only 64 times
  a second whatever its size. The GPU turns the frame at the game's resolution (`x11/quarter_turn.cpp`),
  and then 144 Hz is reached. That small pass is the one copy left.
- **Six images.** Android holds a buffer for about 30 ms, so these swapchains get six.

Dead Cells, standing in the first room at 1280x720 with the phone at 39 C: 139 FPS and 96% of the frames one
refresh after the last one, against 110-121 FPS and 71-82% through the X server. The VEXA process itself
fell from 49% to 12% of a core.

Direct only, measured on 2027-01-02 in the menus at 1280x720 with the pointer visible, 38-40 C:

| Game | FPS | Frames on time |
|---|---|---|
| Brotato (OpenGL) | 143.9 | 99.5% |
| Brotato after six times Home and back | 143.7 | 99.4% |
| Dead Cells for Windows (Steam's client) | 143.6 | 99.4% |
| The same, a window over a corner of it | 142.4 | 98.8% |
| The same, left windowed and partly off the screen | 142.9 | 98.8% |
| Megabonk | 50-58, less the warmer the phone | |

Pressing A during Dead Cells' logos leaves it windowed, 23 pixels too low. That is the window's real place
on the X screen, not the display's doing. Dead Cells for Linux draws on a surface of its own, without X.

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
