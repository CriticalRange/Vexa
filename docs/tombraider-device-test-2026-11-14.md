# Tomb Raider (2013) Windows device test — 2026-11-14

## Current result: menu and benchmark 3D rendered; audible sound confirmed

Latest installed debug APK launches the Windows PE32 game visibly through GameActivity with native DXVK/Mali Vulkan. No renderer fallback is enabled. The user personally accepted the Square Enix acknowledgement on the phone. The main menu, fonts, animated background and keyboard navigation work; starting the benchmark displayed a textured 3D scene of Lara. Benchmark completion, measured performance and sustained interactive gameplay have not been established.

The initial null-image crash described below was resolved by rebuilding the existing customized DXVK owning checkout (`../dxvk`, HEAD `c3dd74be6baec53786d4e064a572185b70347a17` plus its preexisting local compatibility changes) with the existing LLVM-MinGW toolchain. The old build predated a modified device header. This supports a stale-artifact diagnosis; it does not establish that Mali implements robustness2/nullDescriptor. Temporary diagnostic logging, an experimental dummy-image GPU clear and forced dedicated-image allocation were removed after the latter experiments caused missing fonts. The bridge now leaves explicit dedicated-image allocations to the native driver rather than automatically importing DMA heap memory for them.

The APK packages the rebuilt i386 d3d11.dll/dxgi.dll with source and payload provenance. GuestInstaller installs them only for Tomb Raider's PE32 executable, backs up existing game-local files and refreshes changed payloads atomically. The game executable remains unchanged. Tomb Raider defaults now include ESYNC, the offline network-interface helper and WINEDEBUG=-all; explicit environment overrides remain supported.

ALSA is built and refreshed for both i386 and x86_64. Android showed an active VEXA audio track but STREAM_MUSIC was 0/30 and muted, explaining the user's initial report of silence. After raising media volume to a moderate level, the user explicitly confirmed audible sound. This verifies sound output, not long-duration freedom from stutter.

Validation: FEX compatibility checks passed; host32/host64 and guest32 Vulkan builds passed; Gradle unit tests passed (58 tests, zero failures) and assembleDebug/install succeeded. The earlier i386, Windows PE32 and amd64 bridge probes remain the targeted coverage listed below, not full Vulkan conformance.

Latest DLL SHA256: d3d11 `3b23a63f9becc3f3121c13827b93abd882b192aa4f0b794b8b86b456f9761741`, dxgi `338d1cb52c86343e922225ed2c5e767acea998b56b0cf585938afe1b729b9858`. Provenance: `app/src/main/assets/compat/dxvk/provenance.json`; Vulkan payload audit: `app/src/main/assets/runtime/vulkan32-runtime-audit.json`.

Screenshots: `build/tombraider-after-ack.png` (main menu), `build/tombraider-benchmark-selected.png`, `build/tombraider-benchmark-loading.png` and `build/tombraider-benchmark-progress.png` (3D scene), `build/tombraider-sound-check.png` (live menu). The game is left visible for the user.

## Earlier bridge validation and failure (superseded by the result above)

The debug APK now builds and packages both i386 Vulkan thunk halves, and was installed with `adb install -r`. The Gradle FEX target list and i386 runtime staging include Vulkan, so this is no longer a temporary device-only copy. APK and installed payload hashes are recorded in `runtime/vulkan32-runtime-audit.json` and the local build validation files. The FEX checkout remains a dirty development tree; no release pin or commit was created.

Implemented dispatchable-handle IDs (no truncation of AArch64 pointers), i386 guest function entry points, native proc binding, native X11/AHB WSI, const input preservation, queue arrays, low-address shared DMA-buffer mapping, Vulkan 1.3 transfer structures/arrays, graphics and compute pipeline arrays, specialization data, inline shader materialization, descriptor-template payload conversion, and secondary command-buffer handle/inheritance conversion. Queue gates survive native GDPA refreshes. Caller imports are preserved instead of adding a second import node. Per-command diagnostic logging was removed and allocation diagnostics are bounded.

Device tests through GameActivity:

- Native i386: instance/device/queue, mapped CPU-visible GPU memory, two compute pipelines (including inline shader and specialization data), const input preservation, two-record descriptor template, two secondary command buffers executed by a primary buffer, two-region Vulkan 1.3 copy, GPU submit/wait/readback: **passed**, `VULKAN_I386_BRIDGE_OK`, first/last values `deadbeef`.
- Windows PE32 through Wine: instance/device/queue, two-record descriptor template, two primary command buffers, record/submit/wait: **passed**, `VULKAN_WIN32_BRIDGE_OK`.
- Native amd64 regression through GameActivity: **passed**, pointer_bits=64, compute/inline shader, descriptor template, secondary commands and GPU readback `deadbeef`.
- Android host32 and host64 builds: **passed**. Full `:app:assembleDebug`: **passed**; existing FEX compatibility patch checks also passed.
- Tomb Raider launched visibly using `.GameActivity`, `programId=steam-203160`, ESYNC enabled, `WINEDEBUG=-all`, offline Steam API and `libvexa_netif.so`. No WineD3D/OpenGL renderer substitution was used. DXVK creates the native Mali device and 1280x720 BGRA swapchain; AHB transport reports `cpuPresent=0`. Graphics pipeline creation now passes the earlier missing-function and inline-module failures.

At that earlier stage, the remaining failure was: DXVK supplies null sampled-image descriptors (bindings 1–3 in a four-binding update). Mali crashes while consuming a null image view. The native Android capability probe, without FEX/Wine, reports robustness2 buffer=0, image=0, null=0 and no `VK_EXT_robustness2` extension. The DXVK log also reports `nullDescriptor: 0`. Correct descriptor ABI repacking alone cannot supply missing null-descriptor semantics. No capability spoof, silently skipped descriptor writes or renderer fallback was added. At that stage Tomb Raider had **not reached a menu/gameplay**. Its log also reports no audio drivers in this prefix; audible audio is unvalidated.

This is targeted bridge validation, **not** Vulkan CTS conformance or a claim that every core/extension function is implemented. In particular sparse resources, external-memory variants, full callback/allocator coverage and all device/extension combinations are not certified. That diagnosis was superseded by the rebuilt existing DXVK compatibility implementation and the audio verification above. Sustained gameplay validation remains outstanding.

Evidence: `build/vulkan-i386-probe-validation.log`, `build/vulkan-win32-probe-validation.log`, `build/vulkan32-final-build.log`, `build/vulkan32-apk-build.log`, `build/tombraider-vulkan32-final.log`, `build/tombraider-vulkan32-final-crash.log`, `build/vulkan-native-caps.log`.

## Initial investigation (before bridge implementation)

The Windows Steam app 203160 was copied from the PC into files/guests/steam-203160. All 47 original files matched the source file-size list, totaling 15,318,582,472 bytes. The temporary full transfer copy was removed. The EXE was not modified; SHA256 f36b8dd2bd74d48c14bf910ad9bd4ac9f4024433523ffc7e46d5c85c3dd618f5.

Registered in files/steam-library/installed.json with TombRaider.exe and -nolauncher. Original library metadata and Steam API DLL are backed up at files/review-proton-20261114/tombraider-offline. The existing Goldberg x86 offline API was applied only to the phone copy, with networking/overlay disabled, empty DLC allowlist, local saves, and interfaces extracted from the original DLL. PC installation unchanged.

Two visible GameActivity launches used programId steam-203160, extraEnv PROTON_NO_ESYNC=0 and PROTON_LOG=1. ESYNC reported up and running. Both exited with Proton code 3 before reaching a menu. The game log confirms executable startup, EOS platform initialization and asset mounts. No gameplay or audible audio validation was possible.

DXVK 2.7.1+ x86 fails at instance creation. The diagnostic +vulkan trace exposes only VK_EXT_debug_report, VK_EXT_debug_utils and VK_KHR_portability_enumeration; VK_KHR_surface is absent. vkCreateInstance returns -9 (incompatible driver). Installed thunks/guest_32 and thunks/host_32 contain GL and OpenAL but no Vulkan bridge. Proton rootfs i386 libvulkan.so.1 points to the stock Linux loader libvulkan.so.1.3.239. This indicates a missing 32-bit Vulkan driver/bridge path; it does not establish which additional limitations will appear once that path is implemented. No renderer fallback was applied.

Evidence: build/tombraider-first-screen.png, build/tombraider-startup-screen.png, build/tombraider-first-proton.log, build/tombraider-vulkan-proton.log, build/tombraider-vulkan-session.json. Device artifact logs remain small (about a few MB), no games left running after the failures. Free /data space after prefix creation was about 32.8 decimal GB.

## Fossilize enabled for all Proton games

Removed the Brawlhalla-only shader-preparation gate. Each validated nonzero SteamAppId now gets its own `shadercache/<appId>/v1` capture and replay environment. GameActivity still waits for preparation before starting the Proton session. Its loading checklist shows a dedicated active Preparing shaders step with the real preparation status; first-run recording, merge, elapsed replay, completion and failures retain their existing status messages. No artificial minimum duration or fabricated percentage was added. Fixed a mixed-encoding Turkish merge-status string while editing the preparation source.

Validation on the connected phone: updated debug APK installed successfully; all 58 unit tests passed. Launched Tomb Raider through GameActivity, confirmed capture and persistent driver-cache writes, and loaded the existing save to record a 3D cutscene. After restarting GameActivity, Fossilize merged the captured database and replayed all 354 graphics and 1 compute pipelines, with zero errors/skips, exit 0, state complete. Preparation took 926 ms with the existing warm cache. The resulting 2,570,501-byte driver cache was loaded by the game (disk-cache loaded=2570501 enabled=1), not merely written by replay. Replay covers recorded pipelines only; no measured cutscene-stutter improvement or coverage of unseen scenes is claimed.

Evidence: `build/tombraider-shader-preload.json`, `build/tombraider-shader-preload.log`, `build/shader-all-proton-preload-3.png` (visible shader preparation), `build/shader-all-proton-captured-scene.png` (recorded 3D scene), `build/shader-all-proton-build.log`. No other game's cache or install was deleted.

## Detailed DXVK overlay preference and optional instance-info fix

Added Detailed performance overlay to global Settings and to Windows game details. The preference is persistent, with a per-game override of the global default. Proton preparation adds DXVK_HUD=full when enabled; an explicitly supplied DXVK_HUD remains authoritative. This changes the next launch, not an already-running process. The setting was observed on the phone, and a normal GameActivity Tomb Raider launch displayed the full HUD without an extraEnv HUD override. No shader profiling is enabled by this setting.

The user confirmed Graphics Options exists in-game and reported a crash on resolution change. Captured host32 crash PID12762 has null fault, guest libvulkan entry, and host PC at libvulkan-host.so file offset 0x100ed4. Correcting for the executable ELF segment's +0x4000 virtual offset resolves PC 0x104ed4 to fex_custom_repack_entry(VkInstanceCreateInfo), dereferencing pApplicationInfo. That member is optional. The repacker now preserves null and only allocates/converts it when provided; the existing non-null path and cleanup remain intact. This fixes a concrete crash path, with in-game resolution retest still pending at this report entry.

Validation: Android host32/host64 builds passed, FEX compatibility patch checks passed, 59 unit tests passed (zero failures), APK assembled and installed. Extended the native i386/amd64 bridge probe to create/destroy an instance with omitted application info and verify the caller input stays null, then run the existing device/compute/descriptors/secondary-command/GPU-readback checks. Both architectures passed VULKAN_OPTIONAL_APPINFO_OK and GPU deadbeef readback. Evidence: build/vulkan-optional-appinfo-i386-validation.log, build/vulkan-optional-appinfo-amd64-validation.log, build/tr-res-crash-12762.log, build/dxvk-hud-settings.png, build/dxvk-hud-option-game.png, build/dxvk-hud-options-build.log.

## Apply-time resolution corruption reproduced

After the optional-application-info fix, the user reported repeated colors instead of a process crash. Reproduced in the actual in-game Graphics Options: selected 960x540 from 1280x720 and held Apply for 250 ms. Immediately requested a screencap after the input command returned (request delay ~8 microseconds; screenshot acquisition itself took about one second), followed by five further captures. First frame shows repeated colored vertical bands across the game surface. Timing is recorded in build/tr-after-apply-timing.json; first image build/tr-after-apply-0.png.

The application log repeatedly reports [X11-WSI] imageUsage 8 unsupported and vkCreateSwapchainKHR failing with VK_ERROR_FEATURE_NOT_PRESENT at the new extent. WSI currently permits COLOR_ATTACHMENT/TRANSFER_SRC/TRANSFER_DST and rejects STORAGE (8). This is a distinct, still unresolved presentation/recreation path from the fixed null pApplicationInfo crash. Do not describe resolution switching as fully fixed. Evidence: build/tr-resolution-apply-repro.log and the screenshots above.

## Resolution-switch fix in progress

Native Mali format queries confirm optimal-tiling storage support for both BGRA8 UNORM and RGBA8 UNORM. The WSI now accepts STORAGE usage, reports it only when both native unorm formats support it, and accepts the unorm RGBA scaler target. Existing AHB GPU transport remains in use (cpuPresent=0). The first build got past swapchain creation but exposed a separate driver crash during submit.

The 32-bit vkCmdPipelineBarrier wrapper previously used one-element generic pointer repacking for count-qualified memory/buffer/image barrier arrays. It now receives guest array pointers explicitly, converts every element, forwards native arrays through the existing WSI queue path and frees temporary pNext chains without modifying const guest inputs. The i386 device probe adds a two-buffer-barrier submission before existing GPU compute/readback and verifies caller values remain unchanged; it passed VULKAN_BARRIER_ARRAY_OK and deadbeef GPU readback. FEX compatibility checks passed.

After that fix, resolution switches no longer crashed in the observed run, but repeated color bands remained until automatic mode revert. Investigating X11 scanout found that Caps advertised UINT32_MAX extent rather than the real Xlib window extent. The current build queries the actual X11 window geometry outside the registry lock and reports that concrete extent, so Wine can distinguish guest render dimensions from real fullscreen scanout. Native WSI state tests cover storage acceptance, unsupported-usage rejection, truthful storage capability, actual window extent and the existing acquire/retire/queue/cleanup contracts. Final in-game verification is still pending at this entry.


## Follow-up: real-window extent did not resolve bands

The real X11 window currentExtent build was installed and tested through GameActivity. Changing 1280x720 to 960x540 with Apply still produced repeated color bands, captured in build/tr-extent-apply-0.png through -2.png. The game continued presenting and automatically reverted to a correct 1280x720 image. This rules out reporting the extent change as a verified corruption fix. No renderer fallback was enabled. A native 960x540 WSI probe completed 120 cycles, but its window was obscured by the game, so this is submit/lifecycle validation only, not visual validation. User paused work after this investigation, then resumed with FPS diagnosis as the immediate priority.
