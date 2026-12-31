# Performance implementation and integrated build — 2026-11-15

Authorized changes were split across GPT 6.1 Sol medium agents. No ADB or phone interaction, install, launch, commit or push occurred.

## Delivered

- VEXA five native targets: O2, symbols and frame pointers. All 27 actual compile commands checked. FEX stays O2/ThinLTO, DXVK stays O3.
- FEX: JIT symbol elapsed-time bug fixed, empty flush skipped; current-core MIDR erratum fallback; bounded rootfs directory-cache eviction removes saturation duplicate walk.
- Shader cache: driver identity files, cross-process lock plus actual Vulkan union merge, unique temporary publication, rejected-cache recovery. Worker-only file IO and coalesced requests; snapshot synchronization still briefly blocks competing pipeline/cache access. Worker joined before device destruction. Capture shards use exclusive unique names. Preparation reads archives after locking and retains potentially active source archives.
- Vulkan thunk: diagnostic atomics gated; irrelevant SPIR-V takes allocation-free scan, candidate-only fixpoint and one positive patch analysis; shared 32/64 inline-stage helper skips conventional modules and preserves caller chains.
- DXVK: direct staging storage read eliminates compatible packed scratch/copy; bounded 16 MiB decoded scratch reuse inside submission with read/write synchronization and completion tracking. Positive maxMemoryBudget applies with missing/zero extension budget; no arbitrary production cap configured.
- WSI: reuse ownership command buffers with independent first-use layout keys, registry lock released before driver work, reusable Present scratch, stack PresentPixmap packet, gated diagnostic calls, real display refresh propagation and opt-in X11 timings. Existing color conversions, IdleNotify lifetime and queue synchronization retained.
- IO: once-only libc symbol resolution with recursion/errno behavior preserved; repeated network enumeration success log removed. Both ABI helpers rebuilt and packaged.

## Validation

Integrated FEXCore/Common/Vulkan host64/host32 and LinuxEmulation builds passed. Native Fossilize layer/replay/merge builds passed. DXVK d3d11/dxgi linked for amd64 and i686. New 32/64 native thunk assets and shader libraries were staged. Both DXVK pairs are packaged; PE64 pair is an explicit candidate, with no automatic replacement of the user's GTA/Proton DLLs.

Gradle assembleDebug + testDebugUnitTest passed: 63 tests, zero failures/errors/skips. After the last WSI logging gate, final assembleDebug passed again. Twenty portable compatibility fixtures passed. Parent independently reran shader-cache, Vulkan and IO host harnesses. Android/POSIX WSI fake-driver/protocol harnesses compile, but were not executed on Windows or a device. Shader patch reconstructs pinned source and reverses; FEX managed compatibility checks pass. Unified diff patch context produces whitespace warnings in git diff --check; actual source scopes are clean.

APK: `app/build/outputs/apk/debug/app-debug.apk`
SHA256: b46bd999909da6eae77735cfd590d6aa91820dd80161ca33f669004d0a287026

Packaged libraries and DLLs were byte-compared to their staged source outputs. Evidence: `build/performance-fixes-result.json`, `performance-integrated-gradle.log`, `performance-final-apk.log`, `performance-fex-integrated.log`, `performance-fex-linuxemu.log`, `performance-portable-tests.log` and targeted agent artifacts.

## Remaining requirements, explicitly incomplete

Permanent BC compressed residency is NOT fixed. ASTC/ETC replacement needs feature queries/enabling, per-resource format/view mapping, valid copy/update/readback contracts and a real encoder. ASTC is lossy and does not represent every BC format transparently. Upload/scratch optimization reduces transient cost but persistent decoded textures still expand. See `11-bc-compressed-residency-feasibility.md` and `10-dxvk-bc-budget-fixes.md`.

No unchanged-archive replay skip is enabled: cache-header UUID is not proof of the current driver's identity. No global SMC/TSO or invalidation safety checks were disabled. FEX L2 default/global all-thread invalidation redesign remains unimplemented without workload and concurrency evidence. No per-device Android memory-headroom governor, new ADPF controller, or rebuilt Termux compositor is delivered. Required BGRA/RGBA conversions and compositor fences remain. These costs cannot all be safely deleted as a single optimization patch.

No new FPS, pixel/GPU conformance, foreground RAM growth or device stability claim is made. New APK is built, not installed. PE64 DXVK must be deliberately activated and its loaded hash verified during the next authorized device test; packaging alone does not update existing game-folder/prefix/Proton DLL copies.
