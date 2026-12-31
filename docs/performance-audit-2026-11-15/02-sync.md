# 02 — Synchronization, syscall dispatch and Wine IPC (offline source audit)

Date: 2026-11-15. Scope: current VEXA and adjacent FEX worktrees, saved GTA evidence, local Proton entrypoint copies. No device, ADB, process, runtime configuration or source modification. Only this report was written. FEX/AGENTS.md permits AI code contributions; no additional VEXA AGENTS.md was present at repository root. Full Wine ESYNC/FSYNC source was not located in the local Documents tree (searched exact esync.c/fsync.c filenames); therefore Wine-internal waiter algorithms are not presented as audited implementation facts.

## Result and priority

The strongest actual evidence remains the functioning GE-Proton10-34 + ESYNC runtime combination. Saved `build/cef-diagnostics/ge1034-test/result.json` and `esync-confirmed.txt` establish the actual backend through `esync: up and running.`, 1424 eventfds and GTA's GE10-34 mappings. The same house-door composition showed 18.9 FPS versus earlier Proton11 2.8/4.1 snapshots; later changing angles reached roughly 30 with severe dips. This is not a same-Wine ESYNC-only A/B or a frame-time benchmark. Do not attribute the entire gain to ESYNC or interpret 1424 descriptors as 1424 wakeups per frame. `proton11-rootfs` is the rootfs name, not the selected Wine version: `game-process.json` explicitly selects GE-Proton10-34.

Current source does **not** show an unconditional VEXA mutex, filesystem lookup or remote wineserver RPC inserted around every amd64 eventfd/futex wait. Ordinary read/write, eventfd2, ppoll and futex handlers lead directly to host syscalls. There are conditional optimization candidates below, but none is established as the remaining GTA FPS cause.

| Priority | Finding | Certainty / impact boundary |
|---|---|---|
| 1 | Effective backend choice is materially different between tested runtimes | Backend evidence and runtime-combination improvement verified; sole ESYNC contribution unisolated |
| 2 | Opt-in Wine direct-syscall recognizer takes a VMA mutex for every eligible x64 syscall | Source-certain; GTA activation absent from saved narrow environment capture; FPS impact unknown |
| 3 | epoll wait wrappers allocate/initialize a conversion vector on each call | Source-certain; actual game call frequency and cost unknown; poll/ppoll path does not do this |
| 4 | Named shm uses rootfs files, with mapping hooks at object setup | Source-certain; paging/I/O pressure possible, no per-wait file I/O established |
| 5 | Signal-mask changes rescan required host signals and write host mask even if unchanged | Source-certain; timing/frequency unavailable and optimization needs signal correctness proof |

## 1. Active syscall paths and what they rule out

FEX paths below are relative to `C:/Users/zeytu/Documents/FEX/Source/Tools/LinuxEmulation/LinuxSyscalls/`.

- `Syscalls/Passthrough.cpp:69-84` implements the ARM64 three-argument passthrough with register arguments and `svc #0`. `:290-291` installs read/write; `:493-494` installs eventfd2/epoll_create1; `:618-619` installs amd64 sendmsg/recvmsg; `:641` installs amd64 futex; `:666-667` installs pselect6/ppoll. These handlers have no pathname translation, allocation, JNI/Binder roundtrip or VEXA session lock. FEX guest-to-host dispatch and kernel transition still cost time; passthrough does not mean free.
- `Syscalls/FD.cpp:31-38` poll validates writable pollfd memory then calls host poll. `:114-117` old eventfd translates to host eventfd2(count,0). Validation is an ABI/fault-semantics requirement, not demonstrated excessive synchronization.
- `Syscalls.cpp:967-1029` guest syscall dispatch checks a guest seccomp filter if installed, bounds the syscall number and invokes the registered handler. `:1034-1052` has the opt-in direct-NT recognizer before ordinary dispatch and advances guest RIP normally afterwards. Guest seccomp emulation must remain intact; removing its checks is not a safe general performance fix.
- x64 read/write, ppoll and futex do not call `VexaPrivateShmPath`. Named object path processing occurs on open/link/unlink, not eventfd readiness or shared-memory atomic accesses.

No complete locally available Wine server implementation was audited. The efficient syscalls above do not prove every Windows wait avoids wineserver: unsupported handle types, wait-all/mixed objects, APC and other semantics may retain server interaction depending on the actual GE Wine build. Existing CPU-only unsymbolized JIT samples do not provide server request counts or blocking-time attribution.

### Conditional direct-NT recognizer overhead

VEXA `app/src/main/cpp/runtime/init/syscalls.cpp:42-48` latches `VEXA_WINE_DIRECT_SYSCALLS == 1` at setup. `:160-178` checks that atomic and, when enabled, enters `GuardSignalDeferringSection(tracking.Mutex, frame->Thread)`, locates the current VMA and scans resource mappings for an ELF header. `:179-224` rejects normal ELF code after the lock/lookup; `:225-239` verifies PE/dispatcher resources. Thus normal Linux ELF read/write/futex syscalls also pay this recognizer cost when the feature is enabled, even though they ultimately continue through Linux dispatch. This creates a shared per-process serialization point with VMA mutation and other recognizer calls.

Conditions/counterevidence: `ProtonLaunch.kt:121-127` defaults the flag only for appid 291550 (Brawlhalla). It is **not** a universal GTA default. `build/cef-diagnostics/ge1034-test/game-process.json` captured only selected keys and cannot establish absence or presence of this flag. Disabled cost is an atomic load and return inside the hook, not the VMA mutex. Active guest seccomp bypasses the recognizer at `FEX Syscalls.cpp:1037`. Consequently this is a specific conditional hotspot, not an established GTA regression.

Safe plan: first inspect a saved full GTA environment if one exists or add a bounded sanitized manifest of this single flag in a later authorized runtime test. If active, count recognizer hits and lock contention using bounded/thread-local counters, rather than logging every syscall. Preserve actual direct-NT callers. A safe optimization would require stable mapping-generation invalidation for ELF classification; never retain raw VMA pointers across unlock or assume every syscall with a Linux-looking number is Linux (NT numbers overlap). Offline checks should cover anonymous executable PE trampolines, normal ELF syscall sites, unmap/remap concurrent races, low-address dispatcher validation and guest-seccomp behavior. Do not simply enable this flag as an FPS feature; it is compatibility handling.

## 2. ESYNC, FSYNC and NTSYNC

`FEX Syscalls/Passthrough.cpp:548-563` returns ENOSYS for futex_waitv only on Android with a nonempty VEXA_COMPAT_SESSION, even if the host kernel is new enough. The code comment identifies Android app seccomp SIGSYS. The source patch mirror is `scripts/patches/fex-vexa-android-fsync.patch:8-22`. Older kernels also return ENOSYS. This is a deliberate supported fallback, not proof of a generally slow futex implementation: ordinary amd64 futex remains passthrough at `:641`.

`ProtonLaunch.kt:108` pins PROTON_NO_FSYNC=1 at Android preparation. `:113-118` chooses ESYNC opt-in and validates 0/1; explicit overrides can enable it. `:131-139` filters pinned keys and publishes the final Android-side list. However this is **not** the last environment writer (section 6).

The latest device document records that Proton11 removed ESYNC support, actual futex_waitv probe returned ENOSYS and /dev/ntsync was absent. Those are historical saved device findings, not probes rerun during this audit. Consequently neither setting WINEESYNC=1 nor renaming a rootfs creates a functioning fast backend in that Proton11 runtime. Keep the Android futex_waitv guard. A user-space fake successful futex_waitv or unsupported NTSYNC advertisement would risk deadlocks/lost wakes/crashes. NTSYNC requires a real permitted driver and matching Wine support; no source-only toggle supplies it.

Most valuable causal experiment, when device work is separately authorized: same GE10-34 binaries, same DXVK hashes, same prefix/settings, same saved scene, ESYNC genuinely on versus off, backend verified by log and fd inventory, warmup and time-weighted frame times. Stop the entire session between arms so an existing wineserver cannot preserve its previous backend. This isolates ESYNC far better than the existing GE11-to-GE10 comparison. No such experiment was performed here.

## 3. epoll conversion allocation

`FEX x64/EPoll.cpp:30-41`, `:60-74`, `:77-92` create `fextl::vector<epoll_event>(max(0,maxevents))` on every epoll_wait/pwait/pwait2, call the host and copy ready events into packed x86 structures. The x32 wrappers have the same allocation structure (`x32/EPoll.cpp:34-45,66-104`). `Types.h:56-75` defines packed 12-byte x86 events; host ARM64 alignment/layout differs, so directly passing the guest array is not a valid blanket optimization.

This adds allocator traffic and work proportional to requested capacity even for a timeout returning zero. Whether it matters depends on actual epoll call rate/capacity; ESYNC descriptor count alone does not establish epoll usage, and ppoll bypasses this wrapper. Do not call the allocation a leak: the vector is automatic and freed on return.

Safe plan: small stack-backed buffer for common capacities with a heap fallback, keeping exact copy/errno/fault semantics and negative/maxevent validation. Avoid an unbounded shared scratch buffer because waits block concurrently. A thread-local buffer needs careful nested/signal reentry handling. Offline harness should test ready/zero/timeout/EINTR, packed canaries, EPOLL_CTL_ADD/MOD/DEL, invalid capacity, large capacity and concurrent waiting threads. Profile first; no expected FPS percentage can be assigned from source.

## 4. Shared-memory mapping and publication

`FEX VexaShmPath.h:28-38` calls getenv and checks `/dev/shm` before constructing rootfs+path. It uses the existence of a compatibility session, but does not include the session token in the resulting path. Objects therefore share a directory among sessions using the same rootfs; actual object names/prefix separation remain Wine's responsibility. Do not insert a token into paths without checking Wine cross-process sharing and restart cleanup semantics.

`FileManagement.cpp:894-896`, `:1171-1173`, `:1209-1212` intercept Open/Openat/Openat2 early; creation/reopening reaches the same backing path. The Openat2 hook honors explicit resolve semantics. `Syscalls/FS.cpp:42-58` and `Syscalls/Passthrough.cpp:459-477` map link/unlink variants. The restricted hardlink-to-RENAME_NOREPLACE fallback matches glibc's temporary semaphore name publication; it is not a generic success stub. Existing tests and 1424 active eventfds are counterevidence to the previously fixed blanket shm-open failure remaining present in the tested session.

VEXA `runtime/compat_launch.cpp:167-179` provisions private rootfs dev/shm, rejects symlink directories and chmods it 0700. It is a directory on storage, not Android tmpfs. Shared MAP_SHARED pages can be dirty/file-backed and may incur faults/writeback under pressure; no fsync/msync is added by these path helpers. An mmap-backed atomic does not reopen its file at every wait. The saved heavy SwapPss/orphan finding is not evidence of a shared-memory hotpath leak.

Safe follow-up: use existing `guest-tests/compat/proton_shm_test.c` cross-exec tests plus publication races/EEXIST, directory-fd reopen/unlink, and crash/restart ownership tests offline where a matching Android emulator is available. A memfd-based replacement requires descriptor brokering and stable name/inode identity; simply returning a new memfd per shm_open breaks sharing. Optimize rootfs-path construction only if object-churn measurements show it is hot. Never periodically delete active shm names as an FPS fix.

## 5. Signals, thread creation and atomics

- `FEX Syscalls/Signals.cpp:27-39` routes mask/pending/suspend through the signal delegator. `SignalDelegator.cpp:1574-1617` updates per-thread guest state, scans required host signals, writes host rt_sigprocmask for every nonnull set, then checks pending signals. A read-only query avoids the host mask syscall. The loop uses relaxed required-flag loads; these are not a global mutex. This may be frequent in Wine, but no per-frame rate was captured.
- Potential optimization is a cached required-host-signal mask or avoiding unchanged mask writes. Both need invalidation when Required handlers change and correct pending-signal delivery. Ordinary equal guest masks do not automatically prove host masks unchanged after signal return. Preserve aliased set/oldset behavior, SIGKILL/SIGSTOP rules, required FEX signals, suspend and pending delivery. Current source complexity alone is not a correctness defect or FPS cause.
- `Syscalls/Thread.cpp:154-191,193-278` creates a native execution thread and performs initialized/start/response handshakes. These are startup costs per clone, not every frame or every thread wait. Removing the response handshake would leave the parent-stack `ExecutionThreadHandler` lifetime unsafe. It only becomes a frame-time suspect if the game creates/destroys threads repeatedly.
- `Syscalls.cpp:1091-1105` fork lock acquisition retries with a 10 ms sleep after contention. It can cause fork/startup latency, not a steady FPS ceiling without frequent forks. Preserve mutex ordering and child reset behavior.
- `Syscalls/Passthrough.cpp:669-696` stores guest robust-list metadata on Android rather than installing a denied guest list in the host. `Syscalls/Thread.cpp:62-150` performs bounded robust cleanup on exit, owner checks, atomic compare_exchange and wakes; `:561-568` cleans before atomic clear_child_tid and futex wake. These operations are exit/recovery paths, not extra work at each normal lock/unlock. Do not weaken atomic ordering or remove owner-death handling as a performance shortcut. The PI/list compatibility limitations warrant functional tests independently of FPS.

## 6. Environment precedence through the real launch

1. Android `ProtonLaunch.kt:28-35` combines configured settings/request to choose rootfs; runtime selection remains `VEXA_PROTON_PATH`, separately. `:91-139` builds session environment; pinned FSYNC=off and ESYNC validation apply at this stage.
2. Native `runtime/compat_launch.cpp:242-250` replaces trusted session/rootfs/artifact/runtime values. `:253-264` transfers LD_PRELOAD/LD_LIBRARY_PATH as VEXA_GUEST_* so Bionic does not load x86 libraries. `:270-290` passes the complete environment to native loader via posix_spawn. Its sessionMutex protects spawn publication/cancellation, not game wait calls.
3. `runtime/loader_main.cpp:97-115` reconstructs guest env while inherited native env retains normal flags. `runtime/launch.cpp:85-105` mirrors only an explicit host-control allowlist. Absence of VEXA_WINE_DIRECT_SYSCALLS from that list does **not** prove it is disabled in the spawned Proton path: the native loader already inherits it in envp. In a direct in-process launch this distinction can matter. `runtime/init/syscalls.cpp:47-48` reads native getenv once.
4. Guest `assets/compat/proton_session.py:55-64` obtains Legendary launch parameters then `os.environ.update(params.environment)`. This can overwrite Android PROTON_NO_ESYNC or PROTON_NO_FSYNC. `:73-79` subsequently forces PROTON_LOG=0 and WINEDEBUG=-all for normal Epic launches.
5. Upstream Proton interprets the final environment/config and assigns the actual Wine variables. The local `build/ge-proton-entrypoint.py:1929-1940` copy removes or sets WINEESYNC/WINEFSYNC from compatibility flags. This copy illustrates the precedence; it is not independently hash-matched to installed GE10-34 and must not serve as installed-version attestation. Saved actual GTA environment plus backend log/fds provides that attestation.
6. Existing wineserver lifetime matters: the Python wrapper holds a nonblocking per-prefix flock (`proton_session.py:24-30`) and waits for wineserver after launch (`:81-90`). This prevents duplicate prefix launches and retains cancellation ownership; it does not lock each game IPC call. The wait process being asleep is expected, not a bottleneck.

The earlier Android-only ESYNC-off result was invalid specifically because step 4 overwrote it, as the latest device document explicitly records. Any future comparison must inspect final game/helper values and actual backend after all writers. A useful source improvement is a sanitized resolved sync/runtime manifest emitted immediately before calling Proton, plus backend confirmation; avoid logging Legendary credentials or full argv/env.

## 7. Offline validation performed and remaining limits

Performed read-only source inspection of both worktrees, root instructions, current GTA test document including final effective ESYNC and lifecycle sections, saved GE10-34 result/game-process/backend evidence, local Proton entrypoint behavior and exact syscall handlers. No full Wine source implementation located; no live device evidence generated; no benchmark or unit test was rerun because no implementation changed. Existing dirty work was preserved.

No source-only finding establishes the remaining 5-30 FPS dips as synchronization-bound. Existing 79% unsymbolized executable/JIT CPU samples cannot distinguish translated game math, shared-memory spinlocks, Wine wait preparation, driver-related guest code or JIT/cache work. CPU sampling excludes time asleep, and post-Home scheduler waits are invalid foreground evidence. Needed causal evidence is bounded syscall counts/latencies by thread, wakeup/blocked-time attribution and guest symbols aligned to frame times under a controlled same-runtime ESYNC A/B. Until then the correct conclusion is: the missing-fast-backend runtime was materially worse, effective ESYNC is retained, and remaining synchronization optimization hypotheses are conditional and unmeasured.

