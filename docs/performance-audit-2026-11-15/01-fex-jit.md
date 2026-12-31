# 01 — FEX JIT / CPU translation audit (offline, 2026-11-15)

## Scope and result

Read-only source and existing-artifact audit of `C:/Users/zeytu/Documents/FEX` and `C:/Users/zeytu/Documents/vexa`. No ADB/phone calls, build, deployment, configuration change or source fix. Only this report was written. FEX AGENTS.md permits AI contributions; no additional local instructions were found for this scope. Existing dirty FEX changes in FS.cpp, Passthrough.cpp and VexaShmPath.h were preserved.

**No confirmed FEX code-generation defect explains GTA's FPS ceiling.** The strongest actionable candidates are (1) dispatch/L3 locking with the memory-saving default that disables L2, (2) process-wide invalidation work on ordinary memory mapping/protection operations, and (3) JIT buffer rollover plus cold multiblock compilation. Existing samples establish that dispatch/invalidation work executes, but do not isolate its wall-time or prove any one mechanism causes the deep dips.

Evidence must be interpreted against the latest sections of `docs/gtav-device-test-2026-11-15.md`: GE-Proton10-34 with genuine ESYNC is the current reference, 1280x720 windowed low settings. Earlier Proton11 ESYNC environment-only experiments were not actual ESYNC. The 18.9–30.9 FPS snapshots and deep dips are changing views, not a frame-time distribution. Post-Home scheduler captures are excluded.

## Active launch/configuration chain

1. `vexa/app/src/main/java/com/critical/vexaemulator/x11/ProtonLaunch.kt:29-87` builds the compatibility environment and dedicated rootfs. `:97-136` pins display/FSYNC keys, permits per-game ESYNC, and adds **full SMC only for Steam app 291550 (Brawlhalla)**. The Epic GTA cache key does not match it.
2. `vexa/app/src/main/cpp/runtime/compat_launch.cpp:94-110,254-287` builds the per-session environment and posix_spawns the native loader with it. Thus the Proton child receives actual FEX environment controls, rather than only Java-side guest strings.
3. `vexa/app/src/main/cpp/runtime/loader_main.cpp:97-125` reconstructs launchEnv from native environ and enters LaunchGuest. `runtime/launch.cpp:77-105` mirrors a limited VEXA list for in-process launches; it does not strip inherited FEX variables from the posix_spawn child.
4. `runtime/init/config.cpp:396-404` calls LoadConfig with null envp. This does **not** disable environment overrides: `FEX/Source/Common/Config.cpp:289-337` falls back to getenv for each FEX option; `:485-526` loads main, executable/app, optional user and environment layers.
5. `config.cpp:416-419` sets the artifact fexcfg paths **after** LoadConfig. These setters alone do not establish that the already-loaded global/app configuration was absent. Accordingly this audit distinguishes checked-in defaults from verified effective runtime settings. `:449-450` explicitly forces strict split locks on unless the opt-out file exists; `:455-462` turns JIT naming on only with fex_jitnames.flag. No generic FEX disk-cache setting exists here.
6. `runtime/init/core.cpp:17-38` fetches host features, creates Context, applies kernel modes, and initializes the real FEX core. The saved GTA profile (`build/cef-diagnostics/ge1034-test/profile-ge1034.json:1-29`) has no FEX codegen/cache override. This is evidence for defaults, not a complete effective-config dump.

Checked-in defaults (`FEX/FEXCore/Source/Interface/Config/Config.json.in`): Multiblock=true (:4-12), MaxInst=5000 (:13-20), DiskCache=false (:161-168), DisableL2Cache=true (:316-324), DynamicL1Cache=true (:325-333), SMC=mtrack (:564-576), TSO=true (:577-585), VectorTSO=false (:586-593), MemcpySetTSO=false (:594-602), HalfBarrierTSO=true (:603-611). The WIP ahead-of-time code-cache subsystem (:21-46) is distinct from DiskCache.

## Prioritized findings

### 1. L1 misses may take C++/L3 locks with L2 disabled — plausible bottleneck, high source confidence, moderate GTA relevance

**Execution condition:** default DisableL2Cache=true; indirect branches/returns miss the dynamically sized L1. Direct linked branches can bypass this entirely.

- `FEXCore/Source/Interface/Core/JIT/BranchOps.cpp:96-107` implements direct branch linking/backpatching. `:195-238` tries call-return stack and L1 for indirect destinations, then dispatches on mismatch.
- `Core/Dispatcher/Dispatcher.cpp:187-190` jumps straight to NoBlock if DisableL2Cache is set. `:316-342` spills state, calls CompileBlock and restores state.
- `Core/Core.cpp:851-878` takes the code-invalidation shared lock, calls LookupCache::FindBlock, and may return a preexisting translation. **CompileBlock is not synonymous with code generation.** Actual CompileCode is later at :922.
- `Core/LookupCache.h:174-229` retries L1, acquires the shared L3 lock, optionally checks L2, then looks up the shared block map. Default dynamic L1 begins at 8192 entries and can grow to 1048576 (`:465-477`); heuristics are 250/50 misses per second (`Config.json.in:334-357`). `LookupCache.h:232-284` checks wall-clock time on these slow hits and periodically resizes/madvises L1.

**Cost:** a miss can incur generated dispatcher work, static-register spill/refill, C++ call/return, code-invalidation shared lock, cache shared lock, hash-map lookup and cache metadata insertion. Existing machine code is reused on L3 hit. Enabling L2 trades memory for generated fast-path lookup; it is not guaranteed faster for this workload.

**Evidence:** saved `live-cpu-profile.txt:9,11,13` reports 2.31% at unknown 0x775e859624, 2.10% in CompileBlock, 1.57% lock_shared. `live-maps.txt:10913` places 0x775e859624 in the 16KiB FEXMem_Misc dispatcher allocation, so that unknown is FEX-generated support code rather than a guest routine. It remains unsymbolized at exact-function/instruction level. These are self on-CPU sample shares from 954 samples, not frame-time or lock wait percentages, and must not be added as a causal frame budget.

**Counterevidence/limits:** no saved effective DisableL2Cache value or L1 miss counters; many control transfers are directly linked; lock_shared can come from other locks; no frequency/scene controlled A/B. No confirmed algorithmic bug.

**Safe option:** an explicit, per-game diagnostic FEX_DISABLEL2CACHE=0 comparison with unchanged correctness settings, plus a dumped effective config. First test offline lookup/invalidation equivalence for L2 on/off, aliases and dynamic-L1 resize boundaries. Validate memory impact and block invalidation; do not set a global performance default on this evidence.

### 2. All-thread invalidation is invoked by ordinary memory operations — plausible bottleneck, high code confidence, sampled GTA relevance

- `Source/Tools/LinuxEmulation/LinuxSyscalls/SyscallsSMCTracking.cpp:787-832` applies GuestMprotect then calls InvalidateCodeRangeIfNecessary for every applied nonempty length; there is no comparison that skips unchanged protections or non-code ranges at this call site.
- `LinuxSyscalls/Syscalls.h:267-274` sends every such request into ThreadManager whenever SMC is not none. mmap/munmap/remap paths also invalidate as required (`SyscallsSMCTracking.cpp:602,677,729`).
- `LinuxSyscalls/ThreadManager.h:250-280` locks ThreadCreationMutex, takes the exclusive code-invalidation mutex, invalidates code-buffer maps, then visits **every guest thread**, calling InvalidateThreadCachedCodeRange. Even a range with no cached code pays that traversal and lock work.
- `FEXCore/Source/Interface/Core/Core.cpp:1041-1076` visits live code-buffer generations and each thread's cache, resets the decoder executable-range cache, and may madvise the call-return stack.
- `Core/LookupCache.h:342-359` takes the shared-map write lock and performs page-range lookups per thread, then deletes matching entries. `:138-151` removes linked code entries in shared maps. Invalidation cost scales with number of threads, resident buffer generations, pages/blocks touched, and linked destinations.

**Evidence:** `live-cpu-profile.txt:12` attributes 1.89% self samples to InvalidateThreadCachedCodeRange. This confirms real invalidation work during the captured interval. It does **not** distinguish SMC writes, Wine virtual protection operations, mapping changes, or actual translated blocks removed.

**Why this matters for dips:** a CPU/game/DXVK allocation-heavy phase can create cross-thread synchronization work even when its changed memory has no translated code. Exclusive invalidation excludes compilation. This is a better source-grounded lead than interpreting all anonymous JIT samples as translator overhead.

**Counterevidence:** invalidation is required for correct remap/protection transitions and decoder executable-range cache coherence. The map queries are bounded to the requested range, not a scan over every cached instruction. No saved call counts/ranges/stacks establish how often requests are no-ops. Disabling SMC is unsafe.

**Possible fix, conditional on measured no-op traffic:** add a coherently maintained summary/index of ranges with translated code to bypass unnecessary per-thread block-cache work, while retaining decoder range-cache reset and pending-resource cleanup semantics. Or make unchanged protection requests cheaper only after preserving mtrack write-protection semantics. This requires concurrency design, not a simple `if (!(prot & PROT_EXEC)) return`.

**Offline tests:** executable→nonexecutable→executable and writable transitions; same-protection mprotect on mtrack-protected RW guest code; file mirrors/shared mappings; one byte overlapping multiblocks; mmap MAP_FIXED replacement; remap/shrink; all-thread L1/L2/L3 invalidation including sleeping threads; non-code mapping changes still reset decoder range metadata. Instrument separate request/no-code/removed-block counters before optimizing.

### 3. JIT buffer rollover drops the active lookup map; GTA has multiple generations — plausible stutter mechanism, not proven dip cause

- `Core/SharedCodeBufferManager.cpp:19-21,109-129` starts at 16MiB and doubles to 128MiB. The cap is intentional for direct branch reach, not an arbitrary tunable to enlarge unboundedly.
- `Core/JIT/JIT.cpp:853-874` attempts allocation and calls ClearCodeCache on exhaustion. `:709-715` acquires a new shared buffer and migrates to its lookup map. `Core/LookupCache.h:167-170` clears the thread-local caches when changing maps; `Core/Core.cpp:495-508` also discards its call-return stack pages.
- `Core/CPUBackend.cpp:311-337` retains buffers referenced by signal frames and migrates other thread backends when they encounter the updated latest buffer. This explains why old buffer mappings may remain; their presence is not itself a memory leak.
- `SharedCodeBufferManager.cpp:92-103` already emits low-frequency generation/size/monotonic-time diagnostic lines on Android. This is once per allocation, not once per guest instruction.

**Saved artifact:** `live-maps.txt:3061,6005,6801,7756` contains anonymous executable regions of 127.996,63.996,31.996,15.996MiB respectively, matching these four JIT generations minus guard pages. The hottest unknown address 0x6b0394e6c0 maps inside the 128MiB region. This strongly supports that GTA reached the maximum generation by capture. It does not prove a repeated 128MiB rollover occurred during the 12 seconds or at any FPS snapshot. No matching GTA generation-timestamp log was found in the inspected saved diagnostic folder.

**Cost:** after migration, hot guest blocks absent from the new map require generation or cache loading again. Default Multiblock=true/MaxInst=5000 allows larger compile units: decode, IR construction, optimization, allocation, emission, relocation and instruction-cache maintenance. `Core/Core.cpp:792-834,851-922` separates those compile operations from lookup. Existing 2.10% CompileBlock self samples are not evidence of time spent in all those children.

**Disk cache qualification:** Config.json.in default is false; neither GTA saved profile nor runtime/init/config.cpp enables it. No effective-config snapshot proves it was off. `Core/DiskCache.cpp:396-402` returns immediately when disabled. Enabled disk-cache hits still load/relocate generated code (`Core.cpp:881-912`), so caching reduces compilation work, not steady-state guest simulation cost. WIP cache generation and regular disk cache must not be conflated.

**Safe options/tests:** first correlate existing generation timestamps, actual JIT count/time, cache hits/misses and invalidation counts with frame times. Offline stress a code working set crossing each generation boundary, signal-frame retention, concurrent block compilation and stale-link invalidation. A larger initial buffer can avoid early startup generations but does not solve repeated maximum-size churn and consumes memory sooner. A tested per-game disk cache can help warm launches; do not promise a steady FPS gain. A smaller multiblock/MaxInst trial trades compilation bursts against dispatch overhead; correctness and sustained CPU cost need comparison.

### 4. CPU-feature/TSO lowering looks intentional; one conditional erratum-detection gap merits verification

**Normal path:** `Source/Common/HostFeatures.cpp:83-110,606-636` reads architectural feature registers, fills MIDRs, and derives LSE/RCPC/SVE flags. `:492-533` uses LSE for atomics, RCPC for loads, and requires actual SVE2 vector length >=256 for 256-bit SVE. AVX support is available through emulation; absence of 256-bit SVE is not evidence of a wrongly disabled feature. `Core/JIT/AtomicOps.cpp:26-49,112-122` selects LSE CAS instructions when supported and exclusive retry loops otherwise.

`runtime/init/kernel.cpp:42-70` attempts hardware TSO and only tells Context it succeeded when prctl succeeds. Unsupported kernels retain software TSO. Scalar ordered loads use LDAPUR when immediate-offset support is permitted, otherwise LDAPR with RCPC or LDAR fallback (`Core/JIT/MemoryOps.cpp:767-828`); scalar stores use STLUR/STLR (`:1791-1837`). Vector half-barriers are conditional on VectorTSO (`:848-850,1841-1843`), not indiscriminately emitted with the checked-in false default. Strict split lock affects unaligned fixup serialization, not every aligned guest load.

**Conditional gap:** `Source/Common/HostFeatures.cpp:22-41` silently leaves per-core MIDR zero if sysfs read fails. `:438-470` disables SupportsTSOImm9 for Cortex X3/X4/X925/etc by iterating only that vector. The directly read current MIDR passed into HandleErrata is used for other errata but is not checked as a fallback for this LDAPUR erratum. If Android denies every per-core sysfs read and the current CPU is affected, SupportsTSOImm9 can remain enabled despite a detectable affected MIDR. This is a source-confirmed detection gap **under the stated condition**, not a verified device condition or GTA cause. Architectural feature support still correctly permits the instruction; the risk is excess ordering/performance, not illegal instruction.

**Counterevidence:** readable sysfs on any affected core correctly disables it. No saved per-core MIDR-read results or effective SupportsTSOImm9 values exist in the examined GTA artifacts. Android availability must not be guessed. The file already contains the upstream Cortex erratum workaround, so proposing wholesale newer-FEX updates as if this workaround were missing would be incorrect.

**Possible safe fix/tests:** include direct MIDR in the erratum predicate as a fallback and report unknown per-core entries without forcing features on. Offline synthetic feature/MIDR tests: readable affected and unaffected clusters, all-zero sysfs with directly read affected MIDR, mixed cluster, explicit feature overrides, and codegen asserting no LDAPUR for disabled immediate-offset path. Keep scalar TSO, strict split-lock semantics and actual host ISA support. Do not disable TSO for a benchmark.

### 5. Diagnostics and SMC defaults do not explain sustained slowdown by themselves — excluded as established causes

- GTA does not receive Brawlhalla's FEX_SMCCHECKS=full through ProtonLaunch. Full SMC would be very expensive: `Core/Core.cpp:644-671` emits code-validation/check branches per guest instruction. The normal mtrack path protects translated writable pages and handles subsequent writes using SIGSEGV (`SyscallsSMCTracking.cpp:53-140,146-205`). These are distinct costs; no evidence of full SMC on GTA was found.
- fex_jitnames.flag opt-in enables block/global naming (`runtime/init/config.cpp:455-462`); names are formatted and buffered (`FEXCore/Source/Common/JitSymbols.cpp:68-165`). Saved anonymous unnamed JIT buffers are consistent with naming enabled (SharedCodeBufferManager.cpp:52-60), but do not prove it: VMA naming might have failed. No saved perf map for PID22410 was found. Naming can add compilation-time formatting/writes, not per-executed-instruction logging.
- FEX normal log is silent unless fex_verbose.flag (`config.cpp:421-428`). Unaligned fixup telemetry writes only every256 handled fixes (`LinuxSyscalls/SignalDelegator.cpp:1291-1325`), but the exception itself can be expensive. No GTA fixup rate exists here, so split locks are a candidate only after counting faults.
- The generated IR does a partial register-cache flush before each x86 instruction (`Core/Core.cpp:624-636`) with an explicit register-allocation heuristic/correctness rationale. Removing it blindly is not a safe optimization. No guest routine or emitted block comparison shows this heuristic is GTA's critical cost.

## Minimum evidence to resolve the remaining uncertainty (future work, not executed)

1. Save effective codegen/cache flags and host feature bits for the **GTA5 process**, together with loaded libvexa identity. Environment strings alone are inadequate for inherited app/global config.
2. Attribute the hottest JIT blocks to guest modules/RIPs using the existing private perf-map mechanism and complete map coverage. Keep generated dispatcher regions separate from translated guest code. Current anonymous79% includes GTA, Wine, DXVK and support work; it is not79% wasted FEX overhead.
3. Record deltas of actual JIT count/time, slow lookup hits, invalidation request/affected-page counts, SMC faults, split fixups and buffer generations on a common monotonic timeline. Keep lock wait separate from self CPU samples.
4. Only then compare one scoped change at a time (L2 enabled; cache warm/cold; multiblock size) in matching foreground scene. No speculative FPS gain follows from this source audit.

## Audit provenance

A lightweight memory lookup supplied historical scope cautions (memory registry lines2255-2267); all substantive source and saved-profile claims above were rechecked in the current checkout. No current hardware behavior was inferred from memory. Only the report file was changed by this audit.

## Additional confirmed diagnostic defect (not an FPS cause)

`FEX/FEXCore/Source/Common/JitSymbols.cpp:138` compares `(LastWrite - Now) < MAXIMUM_THRESHOLD`; `JitSymbols.h:20-23` defines a positive100ms threshold and initializes LastWrite to steady_clock::now(). For monotonically increasing Now this duration is nonpositive, so the condition stays true and returns whenever the buffer is below its byte threshold. Time expiry alone never triggers the intended flush. Forced or nearly-full writes still work. This can leave a small final set of translated blocks unavailable in an ongoing private perf map, reducing symbol coverage. It does not explain79% anonymous samples by itself (the map was not captured), and it does not create sustained per-frame work. A safe separate diagnostic fix is `(Now - LastWrite)` with deterministic tests for99/100/101ms and byte/force boundaries; no fix or test was executed here.
