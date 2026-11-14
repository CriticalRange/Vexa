# Brawlhalla debugger warning investigation — 2026-11-14

## Status

The 99% loading deadlock is fixed in the tested offline configuration. Native float32 audio remains enabled without S16 conversion. A GameActivity launch reached the main menu, character selection and a four-character offline Couch Party match with active bots and changing stock counters. The installed APK was then relaunched through GameActivity with programId=steam-291550; training-mode movement, jumping and attacks were verified. No online/EAC compatibility or sustained performance claim is made.

## Reproduced compatibility defect

A standalone Windows x86_64 probe under the same Wine/FEX runtime reported IsDebuggerPresent=0, CheckRemoteDebuggerPresent=0, normal NtQueryInformationProcess(ProcessBasicInformation)=SUCCESS with PEB=0x7ffd0000, but the same native Windows service invoked with SYSCALL returned 0xffffffea (Linux EINVAL). This is independent evidence of incorrect NT syscall routing, rather than proof that every Brawlhalla failure has this cause. The live Linux game process also had TracerPid=0.

Wine logged that its seccomp NT interception was not installed because its Unix library addresses were below the expected native address threshold. Reference implementation inspected: https://raw.githubusercontent.com/ValveSoftware/wine/proton_10.0/dlls/ntdll/unix/signal_x86_64.c . The installed GE-Proton10-34 dispatcher prolog is checked at runtime; unsupported dispatcher prologs retain the old behavior.

## Change

FEX SyscallHandler now has an optional weak Vexa_TryWineDirectSyscall callback. It is only considered in 64-bit mode with no guest seccomp filter. VEXA enables it only via VEXA_WINE_DIRECT_SYSCALLS=1; normal Linux ELF mappings and unknown file-backed executable mappings retain their Linux ABI. PE and anonymous Windows syscall stubs can enter the existing Wine dispatcher from the shared data pointer at 0x7ffe1000. VMA permissions and the exact supported dispatcher rewind instruction are validated; the synthetic CALL return compensates for Wine's 11-byte prolog rewind. Guest stack arguments are preserved. FEX_NEEDSSECCOMP=1 prevents inline Linux syscall optimizations for this compatibility path. Host Android seccomp is unchanged.

The callback feature flag is reset per SetupSyscalls and read atomically on the syscall path. Existing guest seccomp filters retain their normal handling, without interception by this callback. This is a narrow, opt-in compatibility workaround; it does not provide a general Windows/Linux ABI discriminator for arbitrary mixed JIT runtimes.

ProtonLaunch enables the workaround for Brawlhalla app 291550, with explicit environment values taking precedence. Other apps do not inherit it. The Brawlhalla library arguments retain the official -noeac option for offline testing. winepulse.drv is disabled only for that profile to avoid a separately observed asyncns assertion; the ALSA bridge remains available. Brawlhalla EXE, DnaManager DLL and SWFs were not modified. The later offline Steam DLL replacement is documented below. No Steamwebhelper was started.

FEX patch: scripts/patches/fex-vexa-wine-direct-syscalls.patch, registered in scripts/apply_fex_compat.py. Source changes span both the dirty sibling FEX checkout and VEXA; neither was committed or released.

## Validation

- Android debug APK builds succeeded and the final build was installed.
- Expanded native Windows probe passed: normal and direct success status, equal PEB, fifth-argument ReturnLength=48, equal STATUS_INFO_LENGTH_MISMATCH for a short buffer, equal STATUS_INVALID_INFO_CLASS for an invalid class, exit 0. Source/build command: guest-tests/compat/wine_direct_syscall_probe.c and build_wine_direct_syscall_probe.py. Final output: build/brawlhalla-final-nt-probe.txt.
- ProtonLaunchTest passed, including default scope, other-game exclusion, explicit opt-out and DLL override precedence.
- Brawlhalla was launched visibly through GameActivity using both direct arguments and its saved library programId. NT routing was observed for 22 service calls before the later termination. The final library profile required no diagnostic manual NT flags.
- Hiding the hypervisor bit alone and combined with NT routing did not make the game start.
- Early full-SMC testing was inconclusive; later bounded diagnostics established progress past the hook error, and the default is now enabled only for Brawlhalla. A diagnostic WINEDEBUG=+seh run entered a large unwind-log loop and was stopped; oversized generated logs were removed after bounded excerpts were retained. That run is not considered evidence of normal game behavior.
- The temporary Wine relay registry edits were restored from build/brawlhalla-user-before-relay.reg. Original installed.json is backed up as build/brawlhalla-installed-before-fix.json.

## Scope

Tests cover offline startup and a short local match. They do not establish online matchmaking, EAC support, long-session stability or subjective audio quality.

## Follow-up investigation (same day)

The remaining hard error was recovered using an opt-in, bounded diagnostic observer of Wine's stderr write (VEXA_WINE_HARDERROR_DIAGNOSTICS=1). It does not change the guest syscall or result. Its payload was `Error at hooking API "NtProtectVirtualMemory"`, followed by the original Wine NT stub bytes. With FEX_SMCCHECKS=full, startup proceeded beyond that failure; this setting is now scoped to app 291550 and can be overridden. No protected game code was patched.

The next failure was Steam initialization. The old Goldberg artifact lacked `SteamInternal_SteamAPI_Init`. For the user's offline test, the original game-root steam_api64.dll was backed up both on the phone and in third_party/goldberg-offline/brawlhalla-steam_api64.original.dll. The regular x64 GBE fork release-2026_09_27 DLL was installed only in Brawlhalla, configured offline with Steam networking disabled, overlay disabled, and DLC unlock_all=0. Exact source URL, archive/DLL hashes and INI contents are in third_party/gbe-offline/provenance.json. EXE and DnaManager remain original.

The subsequent startup crash was in xaudio2_9.dll at FAudio_AudioClientThread+0xca, releasing a null render client after ALSA rejected format 14 (FLOAT_LE) with EINVAL. The ALSA bridge now supports native float32 through AL_EXT_FLOAT32: capability detection, FLOAT_LE negotiation, 4-byte sample/frame sizes, float silence and direct mono/stereo OpenAL float-buffer upload. A temporary float-to-S16 conversion was discarded at the user's request. The final implementation does not quantize, clip or copy float samples to S16. Upload failures return EIO without queueing/reducing the free buffer pool. Native S16 remains supported.

The Android recording-sink test in guest-tests/audio/pcm_float_test.c verifies pointer identity and unchanged float samples, mono/stereo format selection, correct byte lengths, silence boundaries, unsupported capability rejection, upload-failure buffer accounting, overflow rejection and the old S16 path. It passed on the phone. The final APK build passed. Device logging confirms `native float32=1 (no PCM conversion)` and ongoing writes with OpenAL error 0. This establishes the guest-to-OpenAL transport format, not the DAC's hardware output bit depth or subjective audio quality.

Additional native NT probe coverage passed for direct NtProtectVirtualMemory, its old-protection output, and execution of modified code. ProtonLaunchTest passed with the scoped full-SMC default and explicit override checks.


## 99% loading deadlock fix

Repeated main-thread snapshots after loading stopped showed DeviceIoControl -> nsi -> iphlpapi -> SteamAir.dll. The nsiproxy worker was waiting on its own `if_list_lock` (futex value 2, owner equal to the waiting worker TID). Wine's `update_if_table` dereferences the result of glibc `if_nameindex` without checking NULL while holding this mutex. Android denies the guest route-netlink access; the failed enumeration leaves the Wine lock held after exception handling, so later enumerations cannot complete. This explains why an earlier startup request returned but the later game request hung.

`guest-tests/compat/libvexa_netif.c` preserves the original libc implementation on success and for failures other than EACCES/EPERM. On these access failures it enumerates actual interface names and indices using SIOCGIFCONF/SIOCGIFINDEX, which were verified to work under the app UID. It bounds buffer growth, removes duplicates, preserves errors, and allocates names separately to match glibc if_freenameindex ownership. It does not fabricate network adapters, addresses or online connectivity. SIOCGIFCONF reports IPv4-configured interfaces; this is not a complete replacement for unrestricted netlink or a fix for all network APIs.

The helper is built for x86_64 and i386 by `guest-tests/compat/build_netif_bridge.py`, packaged under assets/compat/netif, refreshed by GuestInstaller, and added by soname only to Brawlhalla's Proton profile. Existing custom preloads are retained and duplicate netif paths removed. Other games' defaults do not change. The phone's Brawlhalla entry retains -noeac and now includes its own supported -forceoffline option. Other installed library entries are preserved; backup: build/brawlhalla-installed-before-netif.json.

Validation:
- Both guest ABI libraries compiled with -Wall -Wextra -Werror.
- Android app-UID ioctl probe returned real names/indices for lo, ccmni2, wlan0 and tun0.
- Android recording-fixture tests passed for deduplication, growth, empty lists, bounded overflow, ioctl error preservation and preservation of original libc success/non-permission failures.
- ProtonLaunchTest passed for scoped preload defaults, custom preload preservation and other-game exclusion.
- APK build and installation succeeded.
- First fixed GameActivity run reached the offline menu and Couch Party match; bots moved and stock counters changed over several minutes. A pause/resume interaction worked.
- Evidence: build/brawlhalla-netif.log and build/brawlhalla-netif-screen.png; source/log stack evidence in build/brawlhalla-nsi-diag-current.log and build/brawlhalla-main-samples.txt.

Final packaged validation: `am start -W -n com.critical.vexaemulator/.GameActivity --es programId steam-291550` launched with the saved library profile, without directEnv overrides. The game's mappings contained libvexa_netif.so. It reached Training Mode. After the user handed over controls, XTEST input through the app-private X11 socket verified left/right movement, jump (captured airborne), and repeated attacks against the training dummy (recoil/damage visible). XTEST was used because adb printable-key events were intercepted by the Android IME. All injected keys were released; no debugger was attached and no port forwards remain. The game was left running in training for the user. This does not establish that every Android keyboard/gamepad input path is correct.

Final screenshots: build/brawlhalla-training-before.png, build/brawlhalla-training-moved.png, build/brawlhalla-training-hit.png and build/brawlhalla-training-jump.png. Final normal-launch manifest: build/brawlhalla-final-run_manifest.json. The helper's packaged behavior and short offline gameplay passed; online and long-session testing remain outside this result.


## Performance investigation after gameplay validation

With ESYNC disabled, Miami Dome training presented approximately 42.1 FPS in one sample and 34.7 FPS in a later sample. Actual-present p95 was about 41.5 ms and p99 about 48.4 ms. A 15-second simpleperf CPU-clock profile collected 1,958 samples with no loss: libvexa.so 27.02%, unnamed/JIT regions 62.26%, and Mali's userspace driver 3.93%. The unnamed/JIT share is not evidence that all that time is emulator overhead. A separate scheduler sample found main-thread runqueue delay of 1.38 s in 9.92 s and frequent blocking Wine server reads. Bounded Wine-frame sampling associated most sampled main-thread reads with NtSetEvent in the AIR synchronization path.

The main thread was restricted to CPUs3,5 in the first run and CPUs4,5 after relaunch; other measured worker threads could use all8 CPUs. The source/owner of this dynamic affinity is not established. A change attempt was denied and did not change the mask. Current thermal status was0; stale cached severe temperatures are not evidence of current throttling. GPU utilization files were denied, so GPU contribution cannot be excluded from the CPU profile alone.

A temporary min/peak120Hz request did not establish an actual120Hz display transition (present intervals still reflected144Hz); it is not a valid refresh-rate A/B result. Both settings were restored to their original144 values. Simpleperf temporary properties were restored after profiling.

For the experimental ESYNC-on run only, PROTON_NO_ESYNC=0 was supplied through GameActivity directEnv; all existing Brawlhalla fixes including full SMC remained. The Wine log confirmed esync up and running. The user independently reported substantially smoother gameplay. Starlight Falls training measured60.02 presented FPS, p95 27.65ms, p99 27.85ms, with8 intervals above33.34ms out of1,085 intervals. Scene/character/overlay conditions differed from the first run, so no exact speedup ratio or single-cause proof is claimed. The evidence strongly implicates Wine event synchronization as a performance contributor. ESYNC is active in the currently running test; the persistent application default has not yet changed.

Evidence: build/brawlhalla-performance-findings.json, build/brawlhalla-frame-esync.json, build/brawlhalla-perf-report.txt, build/brawlhalla-scheduler-profile.json and build/brawlhalla-wait-samples.json.
