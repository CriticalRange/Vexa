# 03 - Vulkan guest/host bridge: offline audit, 2026-11-15

## Scope and confidence

Read-only inspection of current FEX and VEXA source plus `docs/gtav-device-test-2026-11-15.md`. No ADB, phone interaction, launch, build, source edits or benchmark. Only this report was written. FEX HEAD at inspection: `a680ea977ddf6021df78c173175fda244a016bf1`; its existing dirty FS/Passthrough/VexaShmPath files were preserved. FEX AGENTS.md permits AI contributions and adds no audit constraints. No VEXA AGENTS.md was found by rg.

Target is **64-bit GTA V / GE-Proton10-34 / effective ESYNC / custom DXVK / Mali**, 1280x720 low. Saved evidence establishes HUD snapshots around 18.9-30 FPS with deep dips, not a benchmark distribution. The saved 79.04% anonymous/JIT CPU samples do not attribute GPU time or Vulkan bridge time. Source observations below establish operations and conditions, not measured milliseconds or an FPS cause.

Paths beginning `FEX/` mean `C:/Users/zeytu/Documents/FEX/`; `vexa/` and `dxvk/` likewise refer to sibling repositories. Line numbers refer to current inspected source. Generated build-tree files are useful inspection evidence but do not prove installed binary parity.

## Main result

**No unconditional per-draw heap allocation, recursive pNext copying, global descriptor mutex, or fence wait was found in the normal 64-bit Vulkan thunk path.** Those expensive-looking i386 adapters must not be blamed for GTA64. The most relevant remaining bridge candidates are shader-creation work during new pipeline/shader churn, profiler activation if an opt-in flag was left enabled, and command-by-command guest/native crossings themselves. None has a measured contribution in the saved GTA evidence.

### Actual call chain and important exclusions

1. `FEX/ThunkLibs/libvulkan/Guest.cpp:33-40,56-89,92-107` maps API names to signature-specific invokers once at proc lookup; 64-bit `MakeGuestCallable` links the returned native/custom address and returns it. The unordered-map lookup and `Linking address` fprintf occur at resolver time, **not every draw**.
2. `FEX/ThunkLibs/include/common/Guest.h:131-197` packs arguments on the stack and invokes the signature thunk, including the target address supplied through guest r11. `FEX/ThunkLibs/include/common/Host.h:658-667,737-752` projects arguments and calls the host callback. This retains one crossing per API call; no command batching is implemented here. Its CPU cost needs a host-call count and profile, not an assumed nanosecond estimate.
3. For ordinary exported entrypoints, current generated `FEX/build-android-arm64-ninja/ThunkLibs/HostLibs/gen_64/thunkgen_host_libvulkan.inl:20090-20128` shows Draw/DrawIndexed unpacking scalar arguments and calling the import. `:19632-19649` passes descriptor write/copy pointers through; no descriptor-array deep copy is emitted. Interface definitions corroborate this at `FEX/ThunkLibs/libvulkan/libvulkan_interface.cpp:2957-2975,3043-3050`. Resolver-linked normal Vulkan calls can invoke native pointers directly through the signature invoker rather than this generated exported-entrypoint body.
4. The 64-bit submit wrapper in `FEX/ThunkLibs/libvulkan/vulkan_gpu_profile.inc:135-148` immediately forwards when profiling is disabled. On real X11 its import is intentionally replaced by a VEXA queue gate at `Host.cpp:1179-1191`; Submit2 dispatch-table lookup also explicitly returns the bridge at `:1948-1953`. Queue gate lock scope and WSI ownership are delegated to the WSI audit, not assessed as redundant locks here.
5. Recursive `aligned_alloc` pNext conversion (`Host.cpp:2108-2128,2546-2579`), `RepackStructArray` (`:1570-1586`), descriptor template mutex/vector repacking (`:1651-1731`), handle-map mutexes (`:48-91`) and low-4-GiB DMA alias mapping (`:1509-1567`) are in the 32-bit adapter region. They are **not GTA64 costs**. In particular, finding `new[]` at `:1577` is not evidence of every GTA submit allocating.

## Ranked findings and hypotheses

### 1. Default-on shader compatibility scan adds allocations and whole-module passes at shader creation

**Status:** confirmed work; plausible contributor to compilation/streaming dips; contribution unmeasured. Priority: medium investigation value, not a demonstrated steady-state ceiling.

`FEX/ThunkLibs/libvulkan/Host.cpp:956-991` refreshes the device shader-module entrypoint, calls the normally disabled loop optimizer, then runs the specialization-composite checker on every structurally plausible shader module unless `VEXA_VK_NO_SPEC_COMPOSITE_FIX=1`. The checker `vulkan_spirv_fixes.inc:23-88,93-98` allocates `vector<bool> spec(bound)` and `vector<char> converted(wordCount)` even if no fix is needed. It scans instructions to collect IDs, then scans again to reach a composite fixpoint. A positive detection makes `Host.cpp:978-979` copy the SPIR-V and run the scanner a second time, allocating those scratch arrays again. The loop continues until no new composite becomes specialized.

The path also applies when inline shader modules are materialized for pipeline creation: `vulkan_pass_profile.inc:223-239,257-285` calls the custom module creation and immediately destroys the temporary modules after driver pipeline creation. No bridge-side shader-content cache is present in this path. DXVK may already deduplicate/cache above it; this audit does not claim repeated unique or duplicate module rates from GTA.

**Why relevant:** new-view/shader churn could add guest/host CPU work around dips. It does not add this scan to draws that reuse an existing pipeline. Do not disable a correctness fix globally based on this suspicion.

**Recommended offline follow-up:** exercise the pure scan function over real saved GTA/DXVK shader dumps; record negative/positive counts, size/bound, passes, allocations and repeated hashes. Add a meaningful fixture for ordinary shaders, true nested specialization composites and malformed input. Potential bounded implementation: cache by content/hash with collision-safe validation, or scan for relevant opcodes before allocating per-ID/fixpoint storage, preserving malformed handling and required fixes. Prefer reuse of scratch storage only with explicit reentrancy/thread ownership.

### 2. Opt-in profiler radically changes command/submit behavior; verify it was actually off

**Status:** conditional instrumentation overhead, not evidence that it was active in the GTA run. Priority: high exclusion value.

`Host.cpp:234-241` caches `VEXA_VK_PROFILE == 1`. VEXA runtime sets that env from `fex_vkprofile.flag` in `vexa/app/src/main/cpp/runtime/init/config.cpp:465`; preservation through child launches is listed at `runtime/launch.cpp:94`. Changing an env/flag after the host library initializes does not change its cached bool.

When enabled, pass profiling takes global `VexaPassMutex` for pipeline binds, begin/end renderpasses, dispatches, secondary command handling (`vulkan_pass_profile.inc:161-211`), injects timestamp work and tracks per-command-buffer state. GPU submit profiling adds a map/mutex, clocks and sampled extra submissions (`vulkan_gpu_profile.inc:66-108,135-148`). When disabled, binds/dispatch/submit forward with a cheap cached condition; the mutex and timestamp paths are skipped. `Host.cpp:438-444` similarly adds fence clocks only under the flag.

**Recommended offline check:** inspect the already-saved actual GTA `game-process.json` / launch env and stderr for `VEXA_VK_PROFILE=1`, `[VEXA][VK-PERF] profile enabled`, `[VEXA][VK-PIPELINE]` or GPU profiler output. Offline check performed: rg found no profiler env/output markers in the saved ge1034-test TXT/JSON set. Its game-process.json stores only pid, ESYNC, rootfs and Proton path, so this does not establish the profiler state. Missing log text alone is weaker than full env/flag provenance. Keep any future instrumented run separate from baseline FPS. No live device check performed here.

### 3. Dedicated-allocation diagnostic atomics execute with diagnostics disabled

**Status:** definite unnecessary CPU work; likely small per call, impact unmeasured. Priority: low, safe narrow cleanup candidate.

`Host.cpp:1322-1345` computes a cached `count` flag but performs `vexaDedCalls.fetch_add`, chained/preferences/requires/cleared atomic increments unconditionally. Only printing is gated. Multiple resource creation threads share these counters and can incur cache-line contention. Caller chain: custom GetImage/BufferMemoryRequirements2 and aliases query native properties then invoke `VexaClearDedicatedPreference` (`:1348-1421`); custom lookup routes the aliases there (`:1909-1918,1962-1967`). These are resource requirement queries, not draw calls.

**Suggested fix:** preserve preference clearing while guarding diagnostic increments behind `count`; use relaxed atomics if only aggregate diagnostics are required. Do not remove the preference policy: it intentionally clears only `prefersDedicatedAllocation` while retaining mandatory dedication (`:1303-1307,1336-1338`). There is no evidence this overhead explains 18-30 FPS.

### 4. Inline-stage materialization has a mixed-stage correctness hole

**Status:** statically supported defect candidate; not established as triggered by GTA or as a low-FPS cause. Priority: medium correctness.

At `vulkan_pass_profile.inc:262-270`, detecting any inline shader stage copies all stages, then calls `VexaMaterializeStage` on **every** stage. The helper (`:223-228`) scans pNext for a shader-module create-info without checking whether the stage already has a module or whether a matching node exists; it then passes that possibly-null node to custom `vkCreateShaderModule`. For a pipeline mixing a normal module stage and an inline stage this can pass null create-info to the ICD. Purely inline or purely conventional pipelines avoid that mixed trigger. The helper's mutation of a preceding pNext node (`:232`) also deserves a caller-ownership test because only the stage array was copied, not its complete chain.

**Recommended offline fixture/fix:** fake-ICD pipeline fixture with vertex conventional / fragment inline, reversed ordering, two inline stages and non-module pNext nodes. Materialize only `VexaStageIsInline(stage)` stages and preserve caller-owned chain contents. This is a compatibility robustness fix, not an FPS optimization to advertise.

## Features, properties and zero-copy review

- No bridge-side GPL, descriptor indexing, dual-source blend or maintenance5 masking/re-advertising was found in reviewed physical-device query paths. Interface configs use normal generated calls (`libvulkan_interface.cpp:2633-2644,2663-2664,3109-3111,3470-3472`). `Host.cpp` custom lookup does not replace these with masks. VEXA bridge lookup `vexa/app/src/main/cpp/x11/vulkan_wsi.cpp:2113-2143` handles WSI/renderpass/barrier/queue/semaphore functions, not general physical-device Features/Properties.
- Device creation (`Host.cpp:1080-1143`) preserves the supplied feature chain for real X11 and appends required external-memory/foreign-queue extensions. The separate timeline feature injection is restricted to non-real-X11 and an opt-in rotation flag (`:1099-1128`). Do not confuse that rotation optimization with GTA's path.
- DXVK additionally requires `graphicsPipelineLibraryIndependentInterpolationDecoration` to use GPL (`dxvk/src/dxvk/dxvk_device.cpp:106-112`). Its pipeline cache control also requires shaderModuleIdentifier (`:116-122`), and feature selection lists GPL/maintenance5 as optional (`dxvk_device_info.cpp:822,877-879`). Thus extension presence alone does not establish effective GPL use. Compare actual saved native caps, DXVK logged feature decisions and the matching loaded runtime; do not falsify feature support to force a fast path.
- 64-bit upload/mapped pointers are directly usable in the shared address space; the reviewed normal descriptor/update paths do not stage payload buffers. i386 alias reservation, fd export/import and mmap work are compile-time width adaptation, not a disabled GTA zero-copy switch. WSI transport copies and BGRA/sRGB handling belong to the WSI report.
- Custom allocation/requirements/shader creation wrappers repeatedly call vkGetDeviceProcAddr (`Host.cpp:958,1224,1350,1359`), which adds resource-creation dispatch work. This is not per-draw resolution. Per-device dispatch caching would require fixing the existing acknowledged multi-device limitations (`:1165-1170`) rather than replacing global pointers blindly.
- ADPF is bypassed by real-X11 present's early return (`Host.cpp:371-372` versus `:412`), and its thread selection is Unity-specific (`:307-311`). This source gap was already recorded in the GTA document and belongs to platform/pacing audit. It is not evidence of a Vulkan marshalling bottleneck.

## Suggested next offline work, in order

1. Establish actual loaded host/guest Vulkan thunk hashes against the inspected source/build outputs; source findings alone do not prove deployed parity.
2. Resolve profiler-state provenance from existing GTA captures. Do not use instrumented GPU timestamps as an untouched baseline.
3. Use saved shader dumps and pipeline logs to quantify shader creation/materialization and duplicate content; benchmark the pure scanner offline. This offers a specific path to investigate dips without claiming GPU or JIT attribution.
4. Add the mixed-inline-stage fake-ICD regression fixture and the narrow conditional-counter cleanup in an authorized implementation task; do not change unsupported features or WSI synchronization.
5. Only after evidence shows many command crossings/descriptor operations dominate, consider batching. A second command-stream layer could duplicate DXVK's own batching and cannot be justified by reading the bridge alone.

No live performance measurement, improvement, stable 30 FPS, or GPU/CPU bottleneck determination is claimed by this report.

