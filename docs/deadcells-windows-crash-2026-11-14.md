# Dead Cells Windows crash investigation â€” 2026-11-14

User requested fixing Dead Cells now; download throughput work is deferred.
All launches use the visible GameActivity direct-launch interface.

## Verified fixes

- Installed real Debian bookworm i386 runtime libraries into the separate Proton rootfs. The missing `/lib/ld-linux.so.2` failure is gone. `scripts/stage_wine_runtime.py --arch i386` resolves a separate architecture lock; no native-app rootfs overlay.
- Refreshed official Valve Steam legacycompat PE DLLs and linux32/linux64 Steam libraries, retaining symlinks rather than writing their target text as DLL contents.
- Fixed runtime `SetupConfig` replacing inherited stdout/stderr on every guest exec. `Paths.preserveGuestStdio` is enabled by the loader on non-bootstrap execs; only initial launch owns output capture. This fixes shell command substitution and explicit redirects.
- `guest-tests/compat/exec_stdio_test.py` passed on the phone under FEX (`EXEC_STDIO_PASS`): nested uname command substitution, subprocess pipe capture, stdout file redirect and stderr file redirect.
- Debug APK builds passed and were installed. Extensive unrelated working-tree edits predate this investigation; no commit or reset performed.

## Initial client-dependent failure (superseded by offline validation below)

Windows GL executable exits 53. Wine module trace loads game/libhl/Steam DLLs, reports `steamclient_init_registry Failed to connect to Steam` and forwarding `steam://run/588650//` to native Steam fails with status c0000005. Android JavaSteam authentication does not establish a Linux Steam client IPC session.

Diagnostic Linux Steam bootstrap is isolated in device `/opt/vexa/proton_session_steam.py`, selected by `VEXA_PROTON_SESSION_SCRIPT`; production helper remains unchanged. Client files were fetched from Valve client-update manifest with SHA256 verification. Codec/UI packages and executable file modes were corrected. Native Steam now reaches thread initialization, but asserts `Function not implemented` / `Thread synchronization object is unuseable` before login. No game binary or Steam API authentication checks were patched.

Artifacts: device `files/artifacts/deadcells-real-steam-review/`, `files/artifacts/deadcells-windows-module/`, `files/steam-linux/logs/console-linux.txt`; local `build/deadcells-module-current.log`. Temporary FEX ENOSYS tracing was removed after a guest API interposer confirmed the unsupported semget call.

Steam client preparation is a diagnostic path, not a completed product integration. Dead Cells gameplay is not yet validated.

## Later verified runtime fixes

- Native Steam/CEF SIGSYS was traced to Android blocking arm64 pkey_alloc (289). The Android FEX handlers now return ENOSYS for optional protection-key calls; tracked in scripts/patches/fex-vexa-android-pkeys.patch.
- The rootfs certificate extraction helper now builds the CA bundle from the package's shipped Mozilla certificates. Host SSL parsed all 142 roots. Device DNS configuration exists, but guest getaddrinfo still fails even though a manually encoded UDP DNS query succeeds; this was not resolved before the user deferred Steamwebhelper.
- ALSA bridge exported snd_pcm_hw_params_set_period_size_near under the wrong symbol version; corrected to ALSA_0.9.0rc4. Every libcef.so ALSA import now resolves by name AND version.
- Missing text was NOT missing font files: guest fc-match returns DejaVuSans.ttf. Fixed primary-unit GL_TEXTURE_2D sampling in the fixed-function shader, passing texture coordinates/matrix/environment through a version-2 1200-byte packet. Paired guest/host 32/64 thunks rebuilt/staged, all 336 Wine GL exports pass. Native shader regression passed on Mali-G720; 19 portable tests passed. The actual Steam error window became readable, verified in build/deadcells-font-window-checked.png.

## User-requested clientless offline path

User explicitly deferred Steamwebhelper/online games. Native Steam experiments stopped. The ordinary Proton helper still does not start Steamwebhelper.

- Official Goldberg artifact commit 475342f0d8b2bd7eb0d93bd7cfdd61e3ae7cda24, ZIP SHA256 8465984b01b42a75f5faea8f2d884bbd6085a695c40c2b90eb0385f0a5081266, obtained from the official GitLab CI link. Device original steam_api.dll SHA256 8ab5de0d61197a5bba6a7e36c54136d97c728642dcce4e83bf9d5d4cabaa7539 is backed up both locally and at files/review-proton-20261114/deadcells-offline/steam_api.original.dll.
- Only Dead Cells has the offline DLL/config applied. offline.txt, disable_networking.txt, disable_overlay.txt enabled. DLC.txt is empty (no automatic DLC unlocking); local_save.txt scopes emulator saves into vexa_offline_saves.
- Original EXEs preserved. Their .bind SteamStub layer still requires a Steam client before SteamAPI is reached. Official atom0s Steamless v3.1.0.5 produced separate local unpacked copies; device candidates are deadcells_gl.offline.exe and deadcells.offline.exe. Sources/hashes are in third_party/steamless/provenance.json and third_party/goldberg-offline/provenance.json. No unpacked game binary is committed or redistributed.
- GameActivity-only offline tests now reach the actual game: GL candidate shows Failed to create window; DX candidate shows D3D11 initialization failure. DX failure is missing 32-bit Vulkan thunk support (both host and guest absent, so Wine returns VK_ERROR_INCOMPATIBLE_DRIVER). Do not claim gameplay works yet.
- WGL trace showed WGL_ARB_create_context_profile missing: Android host advertises it and returns core profile, but guest GLX extension list omitted it. Added the matching guest GLX_ARB_create_context_profile capability and rebuilt paired GL thunks. Current next validation: install build/deadcells-glx-profile-apk.log build and rerun build/launch-deadcells-offline-wgl.py.

## Validated clientless result — supersedes initial failures above

- GL window failure was caused by HashLink SDL requesting D24S8 while GLX reported zero stencil and EGL selected depth-16. Host GLX EGL selection now requires depth 24/stencil 8 and guest GLX_STENCIL_SIZE reports 8. Real Mali regression verified framebuffer bits and transparent/opaque texturing. The matching GLX core-profile extension was also added to the guest list.
- Paired 32/64 GL changes were installed. Windows OpenGL offline candidate reached logo, main menu, save-slot selection, introduction and first-level gameplay. Keyboard Enter/Space worked; later screenshot shows an armed character and gameplay HUD (79/100 health). No native Steam or steamwebhelper processes were running.
- Evidence: build/deadcells-offline-stencil-screen.png, build/deadcells-offline-menu-check.png, build/deadcells-offline-selection-check.png, build/deadcells-offline-gameplay-check.png and build/deadcells-offline-validation.json. All game launches used GameActivity.
- Device steam-library/installed.json now points ONLY Dead Cells to deadcells_gl.offline.exe, retaining Windows metadata. Manifest backup: files/review-proton-20261114/deadcells-offline/installed.before-offline.json. Original EXEs are unchanged and original steam_api.dll is backed up. Other games were not changed to the emulator.
- Original GL EXE SHA256 d29f14e50d0e29217c11309674787411a25aca1696f329dfcb6bab64afb69e0b; offline candidate SHA256 fb80d323218c1362353608920ff1f066c62a3174c8667c633aab2a95eae3ed4f.
- Game left running. Current diagnostic process uses WINEDEBUG=+wgl; normal library launches do not inherit that test-only override.
- Limits: audio output not verified (real 32-bit ALSA reports absent hardware; Proton helper currently refreshes only the 64-bit bridge). Long play and save/reload not verified. Online Steam/CEF and guest DNS issues explicitly deferred. This offline configuration is tested for this one owned title, not all Steam games.
