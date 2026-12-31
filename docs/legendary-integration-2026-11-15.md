# Legendary integration validation - 2026-11-15

## Delivered

Account > Epic Games supports browser authorization, owned Windows library, downloads/resume, verification/repair, PC-folder import and Play through GameActivity. Legendary 0.21.1 and Linux CPython 3.11 dependencies are pinned in scripts/legendary.lock.json; the packaged runtime includes wheel metadata and licenses.

Account state is private and excluded from backups. Authorization input is consumed from a private request file; exchange authentication is requested inside the supervised Proton session. Credentials are not persisted in GuestProgram settings. Epic identifiers use a SHA-256-derived namespace for game directories, prefixes and shader caches. Steam launch behavior retains numeric identifiers.

Android resolves backend DNS over an authenticated loopback bridge; HTTPS certificate verification remains enabled. Downloads run in a foreground service, with a private process group for worker cancellation. Download UI currently shows indeterminate progress; percentage and speed are not implemented.

## Device evidence

- Existing debug signing key recovered and matched to the installed application's certificate. APK updates succeeded without uninstalling or clearing data.
- Real Epic sign-in and owned Windows library verified on the connected Android device.
- Backend AES, cross-process shared memory, multiprocessing Queue and HTTPS health checks passed. FEX adds narrowly scoped atomic semaphore publication when Android denies hard links; this preserves the existing mapped inode.
- A Short Hike Windows downloaded successfully (about 310 MiB). Its installation remained present after APK updates.
- Verify/repair completed successfully. Stopping an active repair preserved the installation and displayed the stopped state; cancellation result handling was corrected to avoid reporting an expected stop as a backend startup failure. A discovered post-download reauthentication omission was fixed and covered by a regression test.
- Play entered GameActivity and the actual Unity 2019.4 / D3D11 engine initialized against Mali. The game then crashed; visible gameplay was NOT established.

## Unresolved game crash

Saved artifacts under ignored build/: epic-short-hike-crash_last-log, epic-short-hike-runtime_worker-maps and epic-short-hike-player-sanitized.log. The crashing game process was 29064, thread 29102. SIGSEGV at host PC 0 indicates a null indirect branch. Saved guest register x20=0x784955cf maps inside the 32-bit syswow64/d3d11.dll image. This is a diagnostic clue, not proof of the root cause. The game process exited after about 25 seconds. Do not report this title as playable.

## Limits and reproducibility

Rockstar and other third-party launchers remain required by their games; this integration does not implement or bypass them. GTA V has not been downloaded or tested. PC import validates paths, PE header, manifest file presence and size; full cryptographic verification uses Verify/repair. Download cancellation/resume and repair cancellation are separate acceptance cases; record only the outcomes actually observed.

Both VEXA and the adjacent owning FEX checkout contain uncommitted implementation changes. The FEX semaphore compatibility changes must be preserved together with this VEXA implementation; an unchanged FEX checkout is not sufficient. Normal Gradle FEX compatibility verification passed; strict clean-source pin validation is not claimed.

## Automated validation

- :app:testDebugUnitTest and :app:assembleDebug passed with normal compatibility guards.
- guest-tests/compat/epic_backend_test.py: 4 tests passed.
- guest-tests/compat/epic_network_test.py: 3 tests passed.
