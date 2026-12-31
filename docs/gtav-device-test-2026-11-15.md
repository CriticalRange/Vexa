# GTA V Legacy transfer and device test - 2026-11-15

Status: Rockstar CEF sign-in rendering fixed; genuine Epic ownership and Rockstar email verification completed. GTA V reached a real Story Mode 3D scene through GameActivity, with Michael inside his house. A short W press/release produced a changed character/camera frame. The observed 3D FPS was only 2.8-4.1; sustained playable performance is not achieved.

## Source and target

- PC installation: C:/Program Files/Epic Games/GTAV.
- Epic app: 9d2d0eb64d5c44529cece33fe2a46482; build 1.0.3889.0_v1.
- Official payload manifest: 444 files, 129185525417 bytes; launcher PlayGTAV.exe, game GTA5.exe.
- Manifest SHA-256: 0fdbb9279e50a22824e24ff0ae8b55b75591d9132a4efe16901aa80ae6ae895d.
- VEXA target: files/guests/epic-3c64657e8b54fe2f45e767a5440f676e.
- PC transfer plans, receipts and progress: C:/Users/zeytu/Documents/VEXA-Transfers/GTAV.

## Transfer evidence

Initial ADB sync staging preserved the first verified 3981039616-byte file, then failed on a subsequent USB write (65544-byte write failed). Resume verified and retained the first file.

A 256 MiB Wi-Fi ADB probe over the available 2.4 GHz link measured 4.55 MiB/s end-to-end. The user chose USB. Legacy TCP ADB was returned to USB mode; gnirehtet USB internet relay was restored.

The direct receiver writes straight into an app-private partial file, hashes while receiving using Android native crypto, fsyncs and atomically renames only on an exact Epic SHA-1 match. It binds an abstract AF_UNIX socket, accepts only the app/debugger user, authenticates the ADB-forward client with an ephemeral token, and rejects traversal and symlink parent components. It does not expose a LAN file service or copy account credentials.

Native receiver tests passed for nested paths, empty files, resume skips, bad checksums and preserving an existing good file after a bad payload. Two channels measured about 39 MiB/s aggregate versus about 31 MiB/s for one. Production channels run in opposite file-size order; combined receipts deduplicate verified paths.

scripts/epic_transfer_receiver.c is an on-device diagnostic CLI, not an application library dependency. scripts/transfer_epic_stream.py uses this receiver. scripts/transfer_epic_install.py remains the slower staged fallback transfer utility; no game renderer fallback is involved.

## Volume control update

The requested GameActivity volume-key dispatch guard already existed. LorieView could still route those events back into X11 after Activity.super.dispatchKeyEvent. LorieView now declines volume keys and GameActivity selects STREAM_MUSIC. Unit tests and assembleDebug passed; APK updated in place without clearing data. Device validation passed inside GameActivity: media volume 0 -> 2 -> 0 using KEYCODE_VOLUME_UP/DOWN. GameActivity now adjusts STREAM_MUSIC explicitly and consumes those keys; MODIFY_AUDIO_SETTINGS is declared. Evidence: build/gtav-volume-keys-verified.json.

## Launch plan and boundaries

After complete transfer verification, import through VEXA Epic library and launch visibly through GameActivity. Preserve the Epic/Rockstar authentication path. Rockstar officially documents -nobattleye for Story Mode: https://support.rockstargames.com/articles/eUgRHVRSN2V9gimBT32YX/gtav-title-update-1-69-notes-ps5-ps4-xbox-series-x-s-xbox-one-pc . This does not provide GTA Online support.

The user is asleep and requested no blocking questions, actual gameplay/progression verification, then the phone screen switched off. Report only outcomes actually observed. Do not mark gameplay successful based solely on process start, launcher display or transfer completion.

## Completed transfer

444 unique payload files / 129185525417 bytes verified against Epic SHA-1 receipts. Final size pass ran after both receivers stopped. Evidence: C:/Users/zeytu/Documents/VEXA-Transfers/GTAV/TRANSFER-FINALIZED.json. Imported through Epic UI; actual ownership authentication remains required.

## Launcher investigation

GE-Proton10-34 displayed a generic close-all-launchers installer error. Direct installer produced the same error. Installer log showed failure at Init Page with error 203. GE-Proton10-30 installed the launcher successfully (visible Finished screen). The release archive SHA-256 is 4cd79c0f752d338b4dc1d2efe53b9a9c2c2272d60bced32f6671c2ccddc9da1a, matched against GitHub release metadata. Existing GE-Proton10-34 remains installed. Upstream issue describing the version regression: https://github.com/Heroic-Games-Launcher/HeroicGamesLauncher/issues/5690 .

A separate nsiproxy NULL access appeared in the Wine trace; the existing libvexa_netif.so helper is enabled for GTA. It alone did not fix the installer.

Rockstar then rejected the Epic parent-process chain. guest-tests/compat/epic_parent.c launches the original authenticated PlayGTAV command, preserves raw Win32 quoting, waits and returns child status, clears Steam bookkeeping IDs, and logs no arguments. Host validation passed for spaces, quotes, empty args, trailing backslashes, metacharacters and exit status 23. Device launcher log then reported Running from Epic Games Launcher. This does not implement or bypass entitlement/authentication. Heroic reference: https://github.com/Heroic-Games-Launcher/HeroicGamesLauncher/wiki/Rockstar-Games-from-Epic-Games .

Rockstar still failed graphics initialization. Scoped no-auth maintenance launch with DXVK logging revealed the real rejection: Mali-G720-Immortalis MC12 skipped because dualSrcBlend is required by stock DXVK. No GLES/software renderer was substituted. ESYNC-off comparison did not establish a fix; preserve GTA ESYNC=0 in normal launch profile.

Rebuilt existing customized ../dxvk source for amd64 with LLVM-MinGW 20261020. Build passed. Source provenance: build/gtav-dxvk64-source.json; installed DLL hashes: build/gtav-dxvk64-installed.json. Initial app-directory copies were not selected; Proton copies its DXVK pair into system32 on each launch. The GTA-specific GE-Proton10-30 files/lib/wine/dxvk/x86_64-windows pair was therefore updated, retaining .upstream-before-vexa backups. This custom runtime is experimental until launcher/gameplay validation.

## Windows network metadata fix

An actual PE64 probe under the same prefix initially returned WININET connected=0 and GetAdaptersAddresses=259 (ERROR_NO_MORE_ITEMS), despite successful HTTPS requests. This explained Social Club's repeated loss-of-internet notifications.

The opt-in GTA preload libvexa_netaddr.so preserves libc success and all non-permission failures. Only on EACCES/EPERM it enumerates real IPv4 addresses/flags/netmasks through permitted kernel interface ioctls. It allocates one contiguous list matching the pinned guest glibc freeifaddrs ownership (disassembled freeifaddrs is a direct jump to free). It also redirects a denied read-only /proc/net/route open to a private, atomic snapshot produced from actual Android ConnectivityManager LinkProperties. Network callbacks refresh it on link/capability changes. No fake gateway, forced connection return value, auth result or DNS answer is supplied. IPv6 enumeration and route metrics are not implemented by this permission fallback.

Native fixture tests passed for preserved libc success and ENOMEM, original ioctl errors/cleanup, real field copying, and route redirection restricted to read-only EACCES/EPERM on the exact path. Both guest ABI libraries built with -Wall -Wextra -Werror; Gradle unit tests and assembleDebug passed. The device PE64 probe then returned WININET connected=1 flags=18 and four actual adapters, including wlan0 with one gateway. Evidence: build/gtav-network-probe-after.txt.

The GTA persisted preload list is libvexa_netif.so:libvexa_netaddr.so (glxonce is added by normal Proton launch preparation). Epic library refresh now retains per-game compatibility environment entries. The experimental -scDisableGpu option was removed after diagnosis; normal game renderer remains DXVK/native Vulkan.

## Current Proton 11 diagnostic runtime

GTA alone selects GE-Proton11-12-x86_64 and an isolated proton11-rootfs. Official release asset SHA-256 0595159e417c3dbbfb7cc3ae0d3ed15a617cc607aa23ef756ea79029d7af5d70 matched GitHub metadata. Wine 11 required GLIBC_2.38 unavailable in the existing 2.36 rootfs. The new rootfs retains the old files separately and overlays Debian Trixie libc6 2.41-12+deb13u4, libstdc++6 and libgcc-s1 14.2.0-19; each package matched the SHA-256 from Debian Packages.xz (build/proton11-libs/provenance.json). Merged-/usr libc files also had to be placed in the cloned flat /lib layout. Existing shared rootfs and other games were not migrated. This is a diagnostic runtime, not a verified GTA compatibility release.

The customized DXVK amd64 and validated packaged i386 pairs were installed in this dedicated runtime, with upstream copies retained. Wine 11, Rockstar browser, GPU, network utility and renderer subprocesses ran. Social Club detects online and its initial IPC channel connects in roughly two seconds. Both the online login page and vendor offline HTML subsequently time out waiting for page-loaded notification. Renaming the CEF Renderer profile to a dated backup and allowing a clean profile did not solve it. A temporary argument-preserving CEF logging wrapper did not produce usable diagnostics and was removed; the vendor helper was restored. No game authentication or entitlement result was patched.

An actual PE64 DNS/WinINet probe in the Wine 11 prefix resolved rgl.rockstargames.com, signin.rockstargames.com and www.google.com successfully and retrieved https://rgl.rockstargames.com/launcher with HTTP 200. Evidence: build/gtav-windows-dns-https-probe.txt. The logged GetLastError after successful InternetOpenUrl is stale and is not a failure result. This excludes a general DNS/HTTPS outage for that probe; it does not prove Chromium networking works.

Pause-free FEX qVexaThreads plus bounded stack reads captured browser/renderer threads without attaching a pausing debugger. Evidence: build/gtav-cef-browser-deep.json and build/gtav-cef-renderer-deep.json. Waiting in libc/ntdll alone does not establish a deadlock root cause.

## ESYNC comparison: new verified distinction

The first profile-only ESYNC-off comparison was invalid: Legendary config.ini still supplied PROTON_NO_ESYNC=0, and proton_session.py applies that environment after the Android profile. Reading only the three synchronization environment keys from an actual SocialClubHelper process confirmed WINEESYNC=1. After setting the game-specific Legendary setting to PROTON_NO_ESYNC=1 as well, actual helper environment was WINEESYNC=0 / WINEFSYNC=0.

With that verified configuration, Wine 11 reached the second IPC channel, WAITING_FOR_PAGE_READY, PAGE_READY, START_SIGN_IN and FINISHED in about 16 seconds. A repeat with the vendor scDisableGpu option also reached FINISHED in about 14 seconds. Thus the previous page-load timeout is sensitive to the real synchronization setting; the exact ESYNC defect is not yet established. This is a GTA-specific exception; other games retain their ESYNC settings.

The remaining visible result was a black launcher surface. xwininfo confirmed a vendor-created Rockstar Games - Sign In window (700x732 at +290+0), initially IsUnMapped. A diagnostic XMapRaised call made it visible but still black, so mapping it is not a working UI fix. No invisible credentials were entered. Disabling only CEF GPU acceleration did not restore the form. Proton10-30 with the verified ESYNC-off configuration produced the generic Unable to launch game dialog and did not improve this result. The final profile therefore returns to GE-Proton11-12 with the isolated rootfs and GTA-specific ESYNC disabled. scDisableGpu/scDebugLogging and the temporary CEF wrapper are removed. The actual vendor helper is restored.

At this point no GTA5.exe gameplay has been observed, no 3D control/progression can be claimed, and the remaining launcher window/rendering issue is unresolved. Evidence includes build/gtav-proton11-noesync-socialclub.log, build/gtav-noesync-cef-off-socialclub.log and the corresponding screenshots.

## Final repeat and shutdown

A later clean restart with the same real ESYNC-off setting again timed out loading the page. Therefore the two PAGE_READY/FINISHED observations above are intermittent progress, not proof that disabling ESYNC fully fixes CEF. Do not describe the launcher issue as solved. GTA remains on the isolated Proton 11 diagnostic profile with ESYNC disabled for further investigation; no synchronization default of other games was changed.

A concurrent no-auth Win32 EnumWindows/ShowWindowAsync diagnostic confirmed the main launcher HWND was hidden. Showing it yielded a blank white client area. A separate temporary X11 reparent/map test exposed the already-rendered connecting splash but no usable login form. These UI experiments were not installed as permanent workarounds and were ended with the session. DXVK logs warn that some formats are unavailable for shared resources, but this has not been established as the cause.

Removed scDisableGpu/scDebugLogging from Legendary start parameters and restored the original vendor CEF helper. Stopped VEXA plus every remaining task-owned vexa-loader/libvexaloader.so process; verified none remained. No task ADB forwards or fex_gdb.flag remained. Sent Android KEYCODE_SLEEP (223). Power reports mWakefulness=Dozing, mScreenState=DOZE_SUSPEND and mHoldingDisplaySuspendBlocker=false (normal sleeping/AOD state). Screen is no longer showing GameActivity. No 3D gameplay or progression occurred.

## Resumed investigation: CEF and D3D9 fixes

A diagnostic CEF export-forwarding DLL enabled only logging and localhost DevTools (cef_settings_t size 440 matched exactly). It showed the browser JavaScript and native read-only GetClientConfig query worked. requestAnimationFrame and screenshot callbacks did not complete. Chromium netlog showed an HTTP 200 response from the sign-in site; a separate Wine WinINet TLS failure was not sufficient to explain CEF's behavior (the same guest Linux Python and desktop Python reached the site). Do not identify general network failure as the established cause.

Temporary helper EXE wrappers interfered with Chromium child IPC and were removed. C API callback-hook experiments crashed and were removed. No proxy DLL, modified helper EXE, extra CEF process wrapper, PEB override, external-frame override or local DevTools listener is part of the final device configuration.

Primary compatibility reference: https://github.com/tarikbc/gtav-android/blob/main/docs/how-it-works/CEF-PATCHES.md . The installed unsigned CEF is 143.0.14+gdd46a37+chromium-143.0.7499.193, 249328128 bytes, SHA-256 4a657e4c2e521278cb1c276e270b796284ebd12d4365bb26fe4d40bb4ffed2b1. Its hash differs from the referenced artifact. The exact compare instruction was independently disassembled, the stack-profiler module string checked, and the WebGPU feature pointer verified to point to WebGPUService before replacement and SpareRendererForSitePerProcess afterwards. Four compatibility changes were applied only to this exact hash: V8 reservation threshold, stack-sampler disabling, optional WebGPU disabling, and software composition for the CEF UI. GTA continues using native Mali Vulkan through DXVK; its renderer is not changed to software. Patched SHA-256: 1a562f602bda9b32dc496d98b7c5dfc14e3ec501ed3e8cb64e3626f5ea031290. Original retained as libcef.dll.vexa-original. socialclub.dll, authentication/entitlement APIs and game binaries were not patched.

After these changes, the actual Rockstar sign-in and email verification form rendered. The user entered the verification code directly on the device. Rockstar's genuine entitlement mirroring and title-access services returned success, then GTA5.exe ran (observed Linux PID 25791 for the first run). GameActivity displayed Build 3889.0, the legal startup screen, main menu and Story Mode loading artwork. No 3D gameplay claim is based on those screens.

The no-auth maintenance trace also exposed an unhandled exception in stock native d3d9.dll during dxdiag. Rebuilt amd64/i386 D3D9 from the existing customized DXVK source and installed them in the GTA-specific Proton11 distribution, preserving upstream backups. A PE64 probe with WINEDLLOVERRIDES=d3d9,dxgi,d3d11=n created a native Mali/Vulkan D3D9 device and completed eight hidden-window Present calls. An earlier probe without the override selected wined3d and is not counted as DXVK validation. The red rectangle the user observed was this diagnostic draw; its process was ended before relaunch. The i386 D3D9 build passed; device execution of that ABI is not claimed.

## Persistent preparation and low graphics restart

rockstar_cef.py now runs before acquiring fresh Epic launch credentials and only for the exact GTA Epic prefix. It accepts only the observed stock/patched hashes, verifies every replacement, preserves the original, checks the final hash, publishes atomically, and leaves unknown vendor versions unchanged. GuestInstaller stages it beside proton_session.py. Five filesystem/version tests, seven Epic backend tests and three DNS bridge tests passed. The production recipe was also exercised against the real vendor DLL: prepared, exact patched hash, idempotent second call, original hash preserved. Gradle unit tests and assembleDebug passed (30 seconds); APK updated in place. Device report rockstar-cef-compat.json returned already-compatible with the expected hash.

The first Story Mode load used SMC_AUTO / TextureQuality=2 (Very High), 800x600 exclusive fullscreen and VSync=2 (half rate). DXVK's actual Mali heap is 10.89 GiB device-local unified memory; DXGI reports its largest device-local heap as DedicatedVideoMemory. This can mislead desktop auto-detection; the exact proprietary GTA selection algorithm has not been reverse engineered. The loading animation dropped below 3 FPS; no definitive cause or sustained gameplay rate was established.

At the user's request the game was stopped, settings.xml was backed up locally and on-device, and graphics were set to the lowest levels: Texture/Shader/Shadow/Reflection/Grass/Water/Particle/PostFX/Tessellation/AA/SSAO and density/LOD sliders at their minimums, 800x600, VSync off, configSource=SMC_USER. DX11 and fullscreen mode retained. PauseOnFocusLoss=0 avoids Android overlays pausing the load. The restarted device settings were read back and confirmed; no account or save data was cleared.


## Low-settings display regression follow-up

After the user completed the second Rockstar verification, genuine title access succeeded and the launcher found the GTA window. With the lowest settings at 800x600 exclusive fullscreen, the user heard game audio but the screen remained black. DXGI recorded an 800x600 mode switch; X11 showed a 1280x720 GTA parent with a 960x720 child at +160+0. This is a display-path suspect, not a proven cause. Alt+Enter did not recover the picture. Stopped the session and changed only ScreenWidth/Height to 1280/720 and Windowed to 1, retaining the low quality values, then relaunched through GameActivity. No 3D success is claimed yet.


The 1280x720 windowed restart reused the genuine Rockstar session without another verification code. The launcher initially remained on screen although its log said the game window was active. A one-shot XRaiseWindow + XSetInputFocus on the observed GTA X11 window exposed the real main menu at 53.9 FPS. This intervention was diagnostic, not a persistent code fix. Clicked Story Mode via XTest; entering-story animation was observed at 47.2 then 25.8 FPS, followed by a real 3D scene with Michael at the house entrance at 2.8 FPS. A 1.5-second W press/release was delivered through XTest; the following frame showed changed character/camera position at 4.1 FPS. Evidence: build/cef-diagnostics/low-720-focused.png, low-720-story2.png, low-720-story4.png and low-720-movement.png. No broad world traversal, mission completion or sustained performance acceptance is claimed. Game remains running and screen on for the active user. GTA ESYNC is still disabled in this diagnostic profile.


## Synchronization investigation and requested ESYNC test

Delivered a bounded 10-second W press/release. Michael walked from the house into the driveway; screenshot gtav-walk-10s.png showed 0.4 FPS at capture. The previous game process 14219 had WINEESYNC=0, WINEFSYNC=0, PROTON_NO_ESYNC=1. CPU top showed one hot game thread plus command-stream work, not proof of a GPU bottleneck. Cached thermal readings were stale (93 C) while current HAL temperatures were about 64 C with status 0; do not attribute this result to the cached temperature. Simpleperf app-UID recording was unavailable because security.perf_harden could not be changed; no sampling profile was obtained.

At user request, backed up and changed only the GTA synchronization settings in both custom-programs.json and the Legendary game env section: PROTON_NO_ESYNC=0, WINEESYNC=1; FSYNC remained off. Restarted through GameActivity, authentic Rockstar startup completed, and actual GTA5 process 30098 inherited the requested values. A real Story Mode scene again appeared, screenshot esync-request-story-current.png at 3.7 FPS. This IS NOT an effective ESYNC on/off comparison: binary inspection and official Proton documentation established that Proton 11 removed ESYNC. The earlier commentary that environment WINEESYNC=1 proved activation was corrected promptly.

Installed GE-Proton11-12 wineserver contains FSYNC and NTSYNC support strings, not ESYNC. A guest Linux Python syscall probe under the same VEXA_COMPAT_SESSION returned futex_waitv=-1 / errno=38 (ENOSYS); /dev/ntsync does not exist. The FEX source Android compatibility-session guard in Passthrough.cpp explicitly returns ENOSYS for futex_waitv to avoid Android app seccomp SIGSYS. This guard must not simply be removed or a feature falsely advertised. Thus the current Proton11 session cannot use ESYNC, cannot use FSYNC through this path, and has no NTSYNC device. The missing fast synchronization backend is a concrete strong bottleneck candidate; no functioning-backend A/B FPS result has yet established its exact contribution.

Primary sources: https://github.com/ValveSoftware/Proton (noesync obsolete in Proton11); https://github.com/tarikbc/gtav-android/blob/main/docs/how-it-works/PERFORMANCE.md (author measured a major esync-off regression on different Adreno hardware; not a VEXA result); https://github.com/utkarshdalal/GameNative/discussions/2173 (different Mali hardware with ntsync, memory-budget/BC changes). Source DXVK includes GPU BC decode with a CPU fallback, so its generic 'decoding BC textures on the CPU' log alone does not prove the actual per-texture decode path. No same-device GameHub/GameNative baseline was measured. Game remains running for the user.


## GE-Proton10-34 with effective ESYNC comparison

At the user request, stopped VEXA and task-owned Wine/FEX processes, archived the prefix registries and GTA settings/save directory to artifacts/before-ge1034-prefix-state.tar, and backed up the launch profile. Switched only this GTA profile to installed GE-Proton10-34, with WINEESYNC=1 / PROTON_NO_ESYNC=0 and FSYNC disabled. Kept the upgraded proton11-rootfs, 1280x720 windowed mode and lowest graphics unchanged. Preserved the GE10-34 amd64 DXVK originals as .before-gtav-comparison and staged the same customized DXVK files used by the working Proton11 test. Actual GTA mappings and hashes confirmed the loaded game-folder d3d11.dll (a9de41079e8061f3c9cb377668559af6b2c74ffc0e7d2a09b60ed00ca98fc75f) and prefix dxgi.dll (c8c0d8d1b7801e7721f16abf63b6abdd6e8b1c6794593b9f030e5b6aa3452faa) matched that pair. Launched via GameActivity, with genuine Epic/Rockstar authentication; no further OTP needed in this run.

Effective ESYNC evidence: root process 19876 fex_stderr.log recorded "esync: up and running."; actual GTA5 PID 22410 mapped GE-Proton10-34 ntdll.so/dll and had 1424 eventfds at capture. This is actual backend evidence, unlike the earlier Proton11 environment-only test. A one-shot X11 focus/raise again exposed the game window; no persistent focus workaround was added.

At the initial same Michael house-door composition, the HUD showed 18.9 FPS compared with earlier Proton11 observations 2.8 and 4.1 FPS. The user then moved into the driveway: captures showed 27.4, 5.7 and 19.8 FPS. The user confirmed that the character was stationary but the automatic panoramic camera was turning. Six further captures at roughly five-second intervals showed 6.4, 21.9, 29.4, 30.9, 29.5 and 30.3 FPS. These latter views change angle and cannot be treated as identical-frame samples. They are HUD snapshot observations, not a time-weighted benchmark mean or 1-percent-low result. The large improvement is established for the runtime/backend combination, but Wine version changed too, so this test does not isolate ESYNC's sole contribution. Deep dips remain; sustained stable 30 FPS and long-session stability are not established.

Evidence and machine-readable result: build/cef-diagnostics/ge1034-test/result.json, esync-confirmed.txt, game-process.json, loaded-sync-and-dxvk.txt, story-loading.png (the 18.9 FPS door scene), same-scene-1/2/3.png (driveway), sample-0 through sample-5.png and fps-samples.png. Read-back settings-after.xml confirmed 1280x720, Windowed=1, TextureQuality=0, ShadowQuality=0, SSAO=0, MSAA=0 and VSync=0. Left GTA running with GE-Proton10-34 + ESYNC for the active user; did not switch off the screen or change global game defaults.


## Follow-up: profiling scope and orphaned-session memory

User questioned the remaining 30 FPS and suggested a memory leak. Obtained a 12-second live simpleperf cpu-clock profile through the shell --app debuggable-app path (unlike the earlier failed direct run-as invocation): 954 samples, none lost. Files live-cpu.perf.data / live-cpu-profile.txt / cpu-by-library.txt / cpu-by-thread.txt. About 79.04 percent of on-CPU samples are unsymbolized executable anonymous/JIT regions, 14.26 percent libvexa and 2.62 percent CPU-side Mali driver code. This does not measure GPU execution time and cannot identify the dominant guest routine without JIT symbol attribution. Do not call these percentages per-frame overhead or infer that the GPU is idle from its driver CPU share.

Subsequent thread-stat and scheduler-memory captures overlapped the user leaving the game for Android Home. Activity exit-info recorded xserver/worker endings around 17:01:31, runtime LOW_MEMORY at 17:01:32 and main UI LOW_MEMORY at 17:01:35. The user explicitly confirmed they had gone Home/closed it; do not call this an unsolicited gameplay crash. Post-background main-thread poll wait / low CPU clocks / scheduler deltas are invalid evidence for foreground-game bottlenecks. dumpsys game had no explicit FPS intervention for VEXA. Direct GED GPU utilization/frequency sysfs access was denied. No live GPU-time attribution was established.

A separate actual lifecycle issue is verified: after all managed VEXA UI/runtime/xserver processes had ended, 10 remaining task-owned Wine/FEX processes all had PPID=1. Their smaps_rollup sum was approximately 43 MiB PSS and 4198 MiB SwapPss (not 4 GiB physical RAM). GTA PID22410 alone had ~2141564 KiB SwapPss. Saved after-ui-exit-memory.json. This establishes orphaned session resources, not a monotonically growing per-frame allocation leak. compat_launch.cpp currently cleans tagged Wine descendants in the waitpid return path and StopCompatibilitySession; abrupt death of the worker skips its in-process cleanup. A source audit also found Host.cpp's external-X11 present early return bypasses the later ADPF call, whose current thread-name selection is Unity-specific. This is a code-path gap, not a proven explanation for the FPS ceiling. No code change, restart, forced orphan cleanup, or new APK was performed in this read-only follow-up.


## Verified orphan-session cleanup fix

Added runtime/session_guard.h and a --vexa-watch-session entry in the native loader trampoline, before libvexa/FEX loading. RunProton starts this lightweight native guard before its guest and requires a startup acknowledgement. Only the worker owns a CLOEXEC socket endpoint; its close or abrupt death wakes the guard, which kills only matching random 32-hex VEXA_COMPAT_SESSION entries owned by the same UID. Three short scans catch in-flight forks, including daemonized/setsid Wine helpers. The guard has its own process group, does not receive guest credentials/environment and exits after cleanup. Normal Stop/waitpid cleanup uses the same tagged-process scan. Java onDestroy is no longer the sole route for this cleanup. Failed guard setup prevents an unguarded guest launch.

Meaningful native device regression test guest-tests/compat/session_guard_test.c passed: invalid token/spawn failure; normal owner channel close; SIGKILL owner death; both child and grandchild escape into their own process groups; a different-session control survives. Android returned EACCES for a nonexistent loader path, so the failure assertion correctly checks nonzero failure and closed/reset handles rather than assuming ENOENT. Evidence build/session-guard-device-probe.txt. The temporary native fixture was executed under adb shell; the real integration below separately validates production app UID behavior.

Gradle assembleDebug and testDebugUnitTest passed, then APK installed in place. Removed eight remaining processes from the previously closed GTA session by its exact session tag, not by generic executable name. Started the real GE-Proton10-34 GTA profile through GameActivity. Production worker PID21797 had native guard21862 and root21863, with daemonized Wine children already at PPID1. Killed ONLY worker21797 with SIGKILL through run-as. Without manual descendant cleanup, the guard and all matching session processes disappeared by the 0.633-second post-kill observation. A final process inventory contained no live vexa-loader/libvexaloader.so processes. Guard memory observation before kill was 19 KiB PSS plus 600 KiB SwapPss (RSS includes shared Bionic pages); it does not run FEX or game libraries.

Evidence: build/session-guard-live-before.json, session-guard-live-after.json, session-guard-result.json and session-guard-build.log. This fixes stranded session processes after worker death; it is not proof that all in-game allocations are leak-free, and no FPS improvement is claimed. GE-Proton10-34/ESYNC and game graphics settings were retained. The game was deliberately stopped by the integration test and is not currently running. No commit or push performed.
