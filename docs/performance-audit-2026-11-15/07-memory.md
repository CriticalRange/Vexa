# 07 — Unified memory, budgets, allocators and resource lifetimes

2026-11-15. Offline source audit of current dirty `vexa`, adjacent `FEX` and active adjacent `dxvk`. No phone/ADB access, source fix, build, install, launch or cache deletion. Only this report was written. Read the latest `gtav-device-test-2026-11-15.md` through its session-guard correction and reports 01/05/06. FEX/AGENTS.md permits AI contributions; no additional VEXA/DXVK instruction file was found. Paths below are relative to VEXA unless prefixed `../FEX` or `../dxvk`.

## Conclusion and evidence limits

There is a **source-confirmed budget-policy gap** on the recorded Mali configuration: absent `VK_EXT_memory_budget`, DXVK treats Vulkan heap capacity as its budget, reports only its own resource-use accounting to DXGI, and returns before applying `dxvk.maxMemoryBudget`. Unified-memory allocation policy also disables the discrete-GPU budget-enforcement/eviction mechanism. Thus none of these automatically reserves headroom for Android, Wine/FEX CPU heaps, driver allocations and other applications. This is a strong memory-pressure candidate to investigate alongside expanded BC textures; it is **not proof of a foreground leak, a measured contribution to deep dips, or an explanation of a 30-FPS ceiling**.

The latest actual gameplay baseline is GE-Proton10-34 with working ESYNC, low 1280×720, 18.9–30.9 FPS HUD snapshots and deep dips. The 79.04% anonymous/JIT CPU profile is not memory attribution. Subsequent LOW_MEMORY/SwapPss captures overlap the user going Home and cannot establish foreground pressure or FPS causality. The earlier orphaned-session issue is separately fixed: the production worker SIGKILL integration test cleared tagged descendants by the 0.633-second observation. Its old approximately 43 MiB PSS + 4198 MiB SwapPss is neither 4 GiB resident RAM nor proof that allocations grew per frame. No in-game leak trajectory was captured.

## 1. Capacity advertised to the game is not an allocation limit

Historical `build/cef-diagnostics/GTA5_d3d11.log:12-16` records heap 0 = 10.89 GiB DEVICE_LOCAL and heap 1 = 100 MiB DEVICE_LOCAL. This is two reported heaps, not a single heap; no physical separation/dedicated-VRAM claim follows. Both carry DEVICE_LOCAL, so `../dxvk/src/dxvk/dxvk_adapter.cpp:307-314` classifies this topology as unified memory. Its test is literally that **all** heaps are DEVICE_LOCAL.

`../dxvk/src/dxgi/dxgi_adapter.cpp:437-458` takes the largest DEVICE_LOCAL heap as `deviceMemory`; if there is no non-device-local heap it also sets `sharedMemory=deviceMemory`. `:500` publishes the former as DedicatedVideoMemory. On this topology the two descriptor fields can describe the same underlying unified capacity. They must not be added as independent RAM pools. This can mislead desktop auto-configuration; GTA's proprietary selection algorithm is not established. Latest archived settings already use explicit lowest quality, so the earlier Very High auto-selection is not evidence of the current demand.

`dxgi.maxDeviceMemory` and `dxgi.maxSharedMemory` are read as MiB at `dxgi_options.cpp:90-91` and clamp descriptor values at `dxgi_adapter.cpp:479-486`. They **do not set the DXVK allocator budget**, reduce existing resource sizes, cap process RAM, or force the game to release resources. A separate game-specific advertisement A/B may change the game's behavior, but its effect must be observed; an arbitrary 2/4-GiB value is not an established fix.

DXGI QueryVideoMemoryInfo separately sums `memoryBudget` and `memoryAllocated`, with AvailableForReservation = half heap size (`dxgi_adapter.cpp:283-294`). Neither this reservation value nor a successful query is proof Android has that much free RAM. The descriptor clamp does not flow into these heap accounting values.

## 2. Missing extension makes budget and usage optimistic

Archived log `GTA5_d3d11.log:133-134` says `extMemoryBudget : 0`, repeated in later launch blocks. This is historical **DXVK-visible/enabled** evidence, not a fresh raw enumeration of every driver extension. Active `dxvk_device_info.cpp:692-698` wires supported to enabled state and `:832` requests the extension optionally; the source does not deliberately disable a supported budget extension here. Without a same-run raw native extension listing, do not assert that an Android driver or thunk could never expose it.

`dxvk_adapter.cpp:53-82` has two materially different accounting branches:

| Case | Reported budget | Reported usage |
|---|---|---|
| EXT available | driver `heapBudget` | `max(driver heapUsage, DXVK allocated)-DXVK allocated+DXVK used` |
| EXT absent | complete Vulkan heap size | only `m_memoryStats[i].used` |

The extension path intentionally subtracts reusable DXVK allocation slack so resource deletion is visible to applications. The no-extension path has no driver/system-pressure input at all. It cannot see Wine heap/guest anonymous memory, FEX JIT, Android services, external processes, or driver-internal allocations. Even its own allocator-held free chunks differ from `used`. Therefore a small DXGI CurrentUsage cannot establish a small total session working set.

Allocator construction initializes every heap budget to its full Vulkan size (`dxvk_memory.cpp:612-619`). `updateMemoryHeapBudgets:2257-2259` immediately returns if EXT is absent. Driver-internal subtraction, one-percent-with-clamp reserve and explicit max-budget clamp all occur **after** that return (`:2270-2287`). The normal extension-based reserve itself only protects part of Vulkan allocation capacity; it is not a complete Android session-memory budget.

### Concrete conditional defect: debug max budget is ignored without EXT

`dxvk_options.cpp:24-25` parses positive `dxvk.maxMemoryBudget` as MiB; its only allocator read/clamp is `dxvk_memory.cpp:2261,2286-2287`, behind the extension early return. With `extMemoryBudget=0`, setting it cannot alter the initial full-heap budget. Source order was verified with a read-only Python assertion, followed by an illustrative policy model: no EXT + 2-GiB configured cap still gives the model's 10.89-GiB initial budget; EXT + cap gives 2 GiB. **The numbers are policy examples, not phone measurements or a Vulkan allocator test.**

This is conditional on a positive override. Default is zero and the inspected evidence does not show the GTA run requesting a positive cap; it is not a demonstrated regression caused by an ignored user setting. `../dxvk/dxvk.conf:906-916` explicitly calls this a debugging option and warns of severe performance degradation. Do not enable it blindly as a production performance recommendation.

Safe fix direction for later authorized work: separate a no-extension fallback policy from driver-budget refresh, and apply/observe an explicit debug cap consistently. Add pure budget-policy tests for absent/present EXT, zero driver budget, internal usage above budget and cap boundaries. This alone is **not a hard process-memory cap**, and on UMA it does not automatically make live game resources evictable.

## 3. UMA avoids discrete eviction; cleanup still exists

`dxvk_memory.cpp:618-619` sets `enforceBudget` only for a non-UMA DISCRETE_GPU. `:1214-1220` frees empty allocations first, then only in that discrete enforcement path refuses a new allocation for exceeding budget and enables eviction. `:2466-2468` explicitly declines eviction when disabled because moving resources to separate system memory would be harmful on integrated graphics. Both recorded Mali heaps are already DEVICE_LOCAL unified capacity; inventing a second physical system-memory pool would not solve pressure.

This does **not** imply unlimited allocations or no cleanup. Driver allocation failures still exist; empty-chunk freeing, shared-cache draining, reference release and optional defragmentation remain. It means the existing discrete over-budget→fallback/eviction route is not a mobile working-set governor. A hypothetical fallback-cap fix would initially influence trimming/defrag heuristics, not suddenly enforce a strict Mali allocation ceiling. Android headroom/backpressure needs its own design and aggregate telemetry rather than simply flipping `enforceBudget`.

Allocator retained slack is deliberate and partly bounded:

- `dxvk_memory.cpp:1608-1668` skips occupied chunks; retains up to one `maxChunkSize` of unused device-pool chunks or four times that for a mapped pool, frees obsolete smaller chunks, frees under pending-allocation budget pressure, and ages empty chunks after 20 seconds. Aging frees progressively, not every retained chunk immediately.
- `:1843-1860` starts max chunk size at the pool maximum, divides mapped chunks by four on 64-bit or sixteen on 32-bit, then reduces for small heaps. This varies by memory type/pool; do not multiply one guessed chunk size by resource count to infer RSS.
- `:2556-2590` runs timed maintenance at a 500-ms eligible-call cadence, rechecks budgets, frees empty chunks, and drains allocation caches. It is not proof a standalone timer wakes while the game is idle. `:509-531` drains a shared-cache pool list after its one-second interval; it does not retain every freed allocation forever.
- `:2355-2380` gates defrag on fragmentation/pressure; `:2593-2603` performs defrag/eviction only when enabled. Mapped allocations cannot be relocated because pointers must remain stable (`:2594-2596`). Fragmentation can retain partially occupied chunks even when many resources have been freed; a plateau/high-water mark alone is not a leak.

## 4. BC expansion and CPU backing: separate live, temporary and retained bytes

Report 05 owns detailed format/decode analysis. Confirmed persistent mapping ratios are BC1/BC6H 8×; BC2/3/7 4×; BC4/5 2× base payload, ignoring tiling/compression/block-edge details. GPU decode reduces CPU work; it does not restore compressed texture residency. Its scratch buffer plus decoded scratch image and final image can coexist until GPU use completes (`dxvk_context.cpp:3816-3964`). On unified memory these compete for RAM/bandwidth rather than living in separate desktop VRAM.

Avoid the unsupported claim that DXVK keeps a complete persistent packed CPU copy of **every** decoded texture:

- `d3d11_texture.cpp:551-553` returns map NONE when no CPUAccessFlags were requested.
- With CPU access and DEFAULT usage, `:555-558` deliberately uses persistent buffer mapping. Constructor `:203-210` creates per-subresource mapped buffers for BUFFER/STAGING modes. STAGING mode skips a renderable image (`:214-215` onward), so do not count both blindly.
- Packed-versus-decoded format mismatch selects DYNAMIC mapping (`:566-570`) for the remaining eligible modes; buffers are lazy because constructor `:208` excludes DYNAMIC. `d3d11_texture.h:222,235-238` creates on map and frees dynamic backing on unmap. This is conditional map backing, not universal permanently duplicated decoded storage.
- The game/Wine can independently retain original assets or mapped archive pages; no saved resource inventory establishes how much GTA does so.

`dxvk_staging.cpp:19-52` aligns uploads to 256 bytes, uses a standalone buffer when an allocation exceeds half the staging-buffer size, otherwise slices/replaces a linear buffer. `:57-61` reset drops the current reference. The initializer uses a 1-MiB buffer (`d3d11_initializer.h:24`), and resets after its flush path (`d3d11_initializer.cpp:403`). Context has a separate staging object and reset wrapper (`d3d11_context.cpp:4938-4940`). This is reuse via allocator plus reference-managed buffers, not an unbounded vector of every previous upload.

In-flight work intentionally prolongs resource lifetime: `dxvk_queue.cpp:247-262` waits for submission timeline values, then `:282-296` notifies objects, resets the completed command list and recycles it. Reset clears tracked resource references and releases descriptor pools/pipelines (`dxvk_cmdlist.cpp:450-472`). `dxvk_device.h:693` bounds command-list recycler storage to 16; `dxvk_recycler.h:45-59` drops overflow references. This bounds the recycler, **not** all possible in-flight submissions or all GPU memory. Slow GPU completion can grow transient residency/backlog without an ownership leak. Releasing buffers before their completion would corrupt rendering.

## 5. FEX allocation and JIT memory are different domains

The app's two saved CMake caches point at the adjacent `FEX/build-android-arm64-ninja` imported build. That cache records ENABLE_FEX_ALLOCATOR=OFF, ENABLE_JEMALLOC=OFF and ENABLE_JEMALLOC_GLIBC_ALLOC=OFF (`CMakeCache.txt:405,417,420`). Active no-custom-allocator branch forwards malloc/calloc/realloc/free to host libc (`FEXCore/Source/Utils/AllocatorHooks.cpp:275-319`). This supports Bionic/Scudo for native host allocations in that build, not jemalloc tuning. Configuration/cache identity alone is not a fresh attestation of every installed binary. Guest glibc/Wine heaps and Vulkan driver heaps remain separate allocator domains.

The optional rpmalloc Android initialization branch in AllocatorHooks.cpp exists but is guarded by ENABLE_FEX_ALLOCATOR; do not treat its pool/decommit knobs as active. No application Scudo configuration/SCUDO_OPTIONS/mallopt tuning was found in the searched production sources. No allocator profile establishes Scudo quarantine/fragmentation as the bottleneck. Switching allocators is a high-risk experiment with thunk/thread/fork alignment implications, not a justified immediate patch.

`app/src/main/cpp/runtime/init/allocator.cpp:41-44` selects the 64-bit setup; the large 32-bit comments/probes concern helper compatibility and should not be applied indiscriminately to GTA64. Android `../FEX/FEXCore/Source/Utils/Allocator/64BitAllocator.cpp:547-555` narrows host allocator VA reservations to [8 GiB,40 GiB), preserving space for raw Bionic/driver mappings. `Utils/Allocator.cpp:263` reserves holes using PROT_NONE + MAP_NORESERVE; address-space size is not physical residency. Freed custom-region ranges discard physical backing and restore PROT_NONE (`64BitAllocator.cpp:471-475`). Shutdown reclaims reservations in `runtime/init/allocator.cpp:124-128`. Do not report the 32-GiB address window as a 32-GiB RAM allocation, or assume every native/guest allocation is forced into it when allocator hooks are off.

JIT code is real potentially resident executable memory, distinct from VA reservations. `Interface/Core/SharedCodeBufferManager.cpp:19-21,109-129` starts at 16 MiB and grows to a 128-MiB **per-buffer size** cap. That is not a global 128-MiB process/session cap. Each buffer has a lookup map (`:40`), and multiple FEX processes have their own managers. `CodeBuffer::~CodeBuffer:46-48` frees its backing when references end. `CPUBackend.cpp:311-337` retains old buffers while signal frames reference code and migrates thread references on buffer-update checks. Slow/sleeping threads and active signal frames can prolong old generations; presence of old JIT maps is not by itself a leak. Report 01 covers rollover/retranslation costs. Need buffer-generation/live-reference and resident-byte time series to distinguish expected retention from accumulating unreachable buffers.

SMC=mtrack write protection and VMA/code metadata are not texture caches: `LinuxSyscalls/SyscallsSMCTracking.cpp:146-205` protects translated writable ranges and handles mirrored mappings, while mmap/munmap/remap invalidate corresponding translations. Permission changes and fault frequency can create CPU overhead without physical growth; never turn mtrack off as a memory fix without correctness evidence. Page size/alignment can enlarge allocation granularity, but archived host page size and live per-category residency must be captured before estimating its material cost.

## 6. Broad growth checklist and safe next measurements

No monotonically growing unowned resource collection was established in the inspected staging/command-reference/JIT paths. Source inspection cannot prove all gameplay allocations are leak-free. Fossilize/Vulkan pipeline caches and first-use pipeline collections also grow as new states appear; report 06 documents full-blob snapshot allocation during synchronous saves. A file's size or valid cache header does not measure resident driver-pipeline memory. Aggregate pipeline/cache bytes alongside texture/JIT/session metrics rather than merging unrelated domains under “leak.”

Read-only offline work completed: source line tracing, latest evidence/correction review, extension/UMA policy cross-check, saved build-option/import-path check and the source-guard-order/model assertion. No simulation was represented as a Vulkan/device benchmark. No safe offline allocation test can establish Android reclaim/zRAM behavior or GTA's actual live resource set.

When foreground device profiling is separately authorized, collect a bounded fixed-camera time series with monotonic timestamps and all PIDs sharing the session token: PSS, SwapPss, private anonymous/file pages, major/minor faults, memory PSI, available RAM/zRAM and foreground/lifecycle state; DXVK allocated/used/free-chunk bytes by heap/type; original/decoded texture payload, persistent map backing, staging/scratch/in-flight bytes; JIT live generations/used bytes; pipeline counts/cache snapshots; frame-time percentiles. Low-frequency aggregated counters avoid per-allocation logging stalls. Stop causal comparison at Home/activity death. Driver GPU-memory accounting can overlap mapped process pages; report it as a separate accounting view and never add it blindly to PSS. PSS already apportions shared mappings; summing per-process RSS double-counts shared pages. SwapPss is swapped attribution, not resident RAM.

Discriminating outcomes: continued growth during repeated identical traversal after warmup plus missing destruction/reference release supports a leak; a bounded plateau with free/live separation supports cache/high-water behavior; frame dips coinciding with foreground pressure/faults support reclaim/streaming stalls; growth only with newly visited assets supports demand expansion. A clean session stop tests lifecycle cleanup, not within-game resource ownership. Any later change should separately test accounting correctness, no-EXT policy, fence-safe bounded scratch reuse, and same-scene frame/memory behavior. No FPS improvement is claimed by this audit.
