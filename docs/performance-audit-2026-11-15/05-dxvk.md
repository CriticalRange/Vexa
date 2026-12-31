# 05 — Customized DXVK / Mali offline audit

Date: 2026-11-15. Scope: GTA V Legacy DX11, GE-Proton10-34 + effective ESYNC, low 1280×720, observed HUD snapshots 18.9–30 FPS with deep dips. No device connection, ADB, launch, deployment, production source change, benchmark, or GPU-time measurement was performed. This document is the only output changed by this audit.

## Executive finding

The strongest DXVK-specific candidates are (1) persistent uncompressed BC texture residency and extra upload/decode work, and (2) synchronous first-use graphics pipeline creation without graphics pipeline libraries. The active customized renderer has a real GPU BC decoder; its generic “CPU” message is inaccurate as a per-texture execution claim. The GPU path itself is relatively expensive: per upload/subresource it allocates compressed-block scratch plus a decoded scratch image, copies, dispatches on the graphics execution command buffer, then copies the decoded image into the persistent texture. None of the available evidence establishes which path or cost dominates GTA's current dips. There is no basis to promise an FPS gain or attribute the 30 FPS observations to a particular shader feature.

## 1. Active-source and binary identity, checked offline

- Active tree: `C:/Users/zeytu/Documents/dxvk`; HEAD `c3dd74be6baec53786d4e064a572185b70347a17`, with custom tracked modifications and untracked decode sources. It is not an unmodified commit checkout.
- Recomputed SHA-256 for all 22 entries in `vexa/build/gtav-dxvk64-source.json`: **22/22 match the active tree**. The same 22 paths in `vexa/third_party/dxvk-mali` match **0/22**. Conclusions below use the active tree, never the third-party copy.
- Recomputed local `dxvk/build-llvm64/src/d3d11/d3d11.dll` = `a9de41079e8061f3c9cb377668559af6b2c74ffc0e7d2a09b60ed00ca98fc75f`; local `src/dxgi/dxgi.dll` = `c8c0d8d1b7801e7721f16abf63b6abdd6e8b1c6794593b9f030e5b6aa3452faa`. Both equal `vexa/build/gtav-dxvk64-installed.json` and the recorded loaded-pair hashes in the latest device-test narrative.
- `build/cef-diagnostics/ge1034-test/loaded-sync-and-dxvk.txt` identifies the loaded **game-folder d3d11.dll** and **prefix system32 dxgi.dll**, alongside GE10-34 ntdll. This prevents incorrectly assuming a staged app/runtime pair necessarily won DLL resolution. The archived maps are historical evidence; no current device state is asserted.
- Stronger corroboration than source alone: the exact-hash local d3d11 PE contains `copyBufferToImageBc` (byte offset 5104677), `getBcDecodePipeline` (5250990), `bcGpuInfo` (5576840), `dxvk_bc_decode_2d` (5232086), and the distinct shader-module / BC-decode-pipeline error strings (3454584 / 3454622). Build Ninja has explicit BC 2D/3D shader generation at lines 441–451 and a `dxvk_bc.cpp` compilation edge around line 671. Thus the matching shipped candidate includes the GPU-decoder implementation; this still does **not** prove any specific GTA texture used it.
- Provenance limitation: `dxvk_bc.cpp`, `dxvk_bc.h`, `bcdec.h`, `dxvk_bc_decode.glsl`, `dxvk_bc_decode_2d.comp`, and `dxvk_bc_decode_3d.comp` are untracked and absent from the 22-source-hash manifest. Existing binary identity and symbols corroborate inclusion, but the manifest does not attest the exact current contents of every new source. A later reproducible build record should hash these and generated SPIR-V too.
- No AGENTS.md was found at the vexa root, active dxvk tree, or immediate Documents parent during this audit. Latest `docs/gtav-device-test-2026-11-15.md` was read, including later GE10-34, CPU-profile and session-guard corrections. Its earlier Proton11/2.8-FPS narrative is superseded for the performance baseline.

## 2. Ranked findings

### Rank 1 — BC fallback permanently expands resident textures; GPU decode does not remove that cost

**Status/confidence:** definite active implementation and hardware limitation; high confidence in memory math; medium confidence as a material GTA bottleneck, unknown contribution to frame time.

**Evidence:** historical multi-launch `build/cef-diagnostics/GTA5_d3d11.log` reports native Mali-G720 driver 44.1.0, `textureCompressionBC=0`, one unified 10.89 GiB device-local heap, and `(0,0)` for both Graphics and Transfer queues (first block lines 5–15; repeats later). Active `src/dxgi/dxgi_format.cpp:874–924` replaces BC DXGI mappings and format families with decoded Vulkan formats. `src/d3d11/d3d11_texture.cpp:22–44` creates the actual image with the mapped decoded format while keeping the packed source format separately. `src/dxvk/dxvk_bc.cpp:17–47` maps BC1/2/3/7 to RGBA8, BC4 to R8, BC5 to RG8, BC6H to RGBA16F.

For full 4×4 blocks, excluding mip-tail/block-edge rounding and driver image tiling/compression:

| Original | BC bytes per 4×4 block | Original bytes/texel | Decoded bytes/texel | Base pixel payload ratio |
|---|---:|---:|---:|---:|
| BC1 | 8 | 0.5 | RGBA8 = 4 | 8× |
| BC2/BC3/BC7 | 16 | 1 | RGBA8 = 4 | 4× |
| BC4 | 8 | 0.5 | R8 = 1 | 2× |
| BC5 | 16 | 1 | RG8 = 2 | 2× |
| BC6H | 16 | 1 | RGBA16F = 8 | 8× |

Example: one 1024² BC1 mip is 0.5 MiB packed versus 4 MiB RGBA8; BC3 is 1 MiB versus 4 MiB. Full mip chains roughly add one third when dimensions divide evenly, preserving the dominant ratio. These are format payload calculations, **not** measured driver resident bytes. Hardware-specific lossless compression may change bandwidth or physical allocation behavior; none was measured.

**Activation:** any successfully created BC texture on the recorded `textureCompressionBC=0` hardware uses the remap. The persistent texture remains uncompressed after either CPU or GPU decode. Decode is upload/update work, not automatically repeated on every draw. Repeated streaming, recreation, mip updates, or eviction could reintroduce decode; no texture-lifetime telemetry proves its frequency here.

**Counterevidence/limits:** no inventory of GTA's actual formats, extents, mip residency, resource live set or pressure timeline. Low texture settings reduce demand but do not restore native BC sampling. The process's later large SwapPss and LOW_MEMORY after Home do not by themselves prove an in-game leak or texture decoding caused those events. Heap/budget policy is covered separately by the memory audit.

**Offline checks completed:** source/binary provenance, mapping→texture creation chain, exact payload calculations, archived native feature/queue log. **Next safe investigation:** aggregate live texture bytes by original/mapped format, creation/update count and residency; relate those to frame times and foreground memory pressure. No per-draw logging. **Safe fix direction:** reduce avoidable temporary/copy overhead first; evaluate bounded decoded-resource reuse against memory pressure. Native BC support cannot be invented with a feature bit. An offline transcode/cache requires correctness, content/storage/versioning work and is not a trivial toggle.

### Rank 2 — GPU BC decoder is present, but uploads serialize decode/copies and spill render passes

**Status/confidence:** definite code path, medium candidate for streaming dips; per-texture activation and GPU duration unmeasured.

**Dispatch decision:** `src/dxvk/dxvk_context.cpp:530–584` detects the packed BC→decoded destination, tries `copyBufferToImageBc` first, and calls CPU `decodeBcImage` only if that returns false. A BC message emitted by `dxgi_format.cpp:875` happens when format mappings initialize and reports neither this branch nor a texture count.

`copyBufferToImageBc` gates at `dxvk_context.cpp:3709–3814`:

1. Supported 2D or 3D shape/layers; 1D explicitly falls back.
2. BC 4×4×1 block dimensions and `bcGpuInfo` format support (BC1–7 including signed/sRGB variants in `dxvk_bc.cpp:106–160`). BC6/7 are **not** automatically CPU-only.
3. Valid pitches, four-byte alignment, 32-bit shader pitch limits and valid source-buffer range.
4. Enabled `shaderStorageImageExtendedFormats`, `shaderStorageImageWriteWithoutFormat`, and `shaderInt64`.
5. Actual **storage UINT output format** must support STORAGE_IMAGE plus TRANSFER_SRC and image limits/workgroup counts must fit.
6. Decoder pipeline must be created successfully.

Archived logs do show all three enabled shader requirements =1, e.g. last launch block lines 1652–1654; they do not enumerate storage-format limits, each input shape/pitch, or branch counters. Therefore GPU is plausible and compiled in, not proven universally used. CPU fallback requires a host-visible source or logs an error (`542–578`). Allocation failures or pipeline failures may also select it. GPU format selection uses UINT scratch views; successful RGBA8 sampled-texture creation alone does not establish UINT storage support.

**Cost chain (exact source):**

- `d3d11_initializer.cpp:155–223` repacks packed initial data into staging and emits upload. `dxvk_context.cpp:2795–2820` loops mips/layers and routes each subresource through BC conversion.
- `dxvk_context.cpp:3816–3854` allocates a compressed device-local scratch buffer **and an uncompressed scratch image per successful call**.
- `3861–3862`: `spillRenderPass(true)` + `invalidateState()` before recording this work. A tile renderer can pay additional pass boundary/store-load/state-rebind costs if a pass was active. The actual spill/store count and duration are unmeasured; no claim every upload necessarily breaks an already-active pass.
- `3868–3885`: source access synchronization and compressed staging→scratch buffer copy.
- `3893–3915`: storage descriptors plus decoded-image layout transition.
- `3936–3948`: compute bind and `cmdDispatch` on **ExecBuffer**, with tracked compute read/write access.
- `3950–3964`: prepare destination then hardware image copy from decoded scratch into the persistent decoded image.
- `3970`: force write-after-write synchronization flag.

All this recorded work uses the graphics execution command buffer; archived queue selection aliases Transfer and Graphics to the same queue anyway. Calling this “asynchronous GPU compute” would overstate actual overlap. It offloads CPU decoding, but can compete with rendering and bandwidth. Independent queue submission alone would not establish physical concurrent execution or remove dependencies.

**Pipeline lifetime:** unlike scratch resources, the decoder pipeline is **cached**. `dxvk_meta_copy.cpp:222–242` has mutex-protected 2D and 3D slots, returns the existing pipeline, and remembers a failure. It is not recompiled for every texture. Failure is sticky for that dimensional path during object lifetime. `246–310` uses a normal shader module when maintenance5 is absent; absence of maintenance5 does not force CPU decoding. Shader `dxvk_bc_decode_2d.comp:6` uses 8×8 workgroups. Shared GLSL uses int64 bit extraction and includes substantial BC6/7 decoding (`dxvk_bc_decode.glsl:471–937`, `939–1150`), but Mali ISA/register occupancy/cost was not measured.

**Counterevidence:** no aggregate decode counts/bytes/timing or render-pass-active counters; the steady 30 FPS views could reuse already-decoded textures. GPU decode itself is not established as the sustained ceiling.

**Safe fix ideas:** first instrument aggregate GPU-success/CPU-fallback reasons by format, bytes and time; then benchmark a bounded scratch pool/batching of mip uploads, scratch-free source access where alignment/usage allows, and direct decode into eligible destination subresources. Direct writes require correct storage usage, compatible views (especially sRGB), layout/alias lifetime, format bit behavior and partial-update handling. Pooling must use fence-safe reuse and a cap to avoid worsening memory pressure. Do not remove barriers or enable unsupported feature bits. CPU and GPU conformance should compare signed BC4/5, BC6/7, sRGB bit-preserving copies, odd dimensions and mip tails before deployment.

### Rank 3 — No graphics pipeline libraries: first-use graphics pipeline creation can stall command processing

**Status/confidence:** high confidence in fallback; medium candidate for intermittent dips, low for an established steady ceiling.

`GTA5_d3d11.log` repeatedly reports `graphicsPipelineLibrary=0` and “Graphics pipeline libraries not supported” (e.g. lines 1724–1725 and 1794). This is native-driver feature evidence, not proof FEX masked an available feature. `dxvk_device.cpp:107–113` additionally requires independent interpolation decoration for GPL use. Do not force GPL on by configuration.

`dxvk_graphics.cpp:1063–1092` finds a state instance, acquires a mutex on miss and calls `createInstance`. Without usable shader libraries, `canCreateBasePipeline:1209–1212` returns false. `createInstance:1176–1187` immediately calls `getOptimizedPipeline`; Vulkan pipeline creation appears at `1359`. Thus a cache/state miss can synchronously compile on the caller's path. Workers/state-cache precompilation can help previously known states (`1096–1129`); GPL absence does **not** mean every draw recompiles. The log's “Using 8 compiler threads” is not evidence compilation is absent or that more compiler threads would improve it.

**Counterevidence:** no frame-correlated cache misses, compile counts/durations, warm-vs-cold test or shader dump for this GTA run. An active pipeline can run cheaply or expensively independent of how it compiled. Panoramic views can introduce new states, but that is a hypothesis.

**Safe next steps:** measure aggregate synchronous creation count/time and cache hits, preserve the correct per-game cache, compare cold and warmed identical camera paths. Do not add generic asynchronous compilation that skips draws or changes ordering/correctness. Avoid tuning worker count without checking contention with game/FEX CPU work.

### Rank 4 — Null descriptor replacement has a correctness gap; it is not a demonstrated giant per-draw allocator

**Status/confidence:** high confidence in fallback and semantic risk; low confidence as a dominant performance cost.

Historical feature logs show `nullDescriptor=0`, robustness2 buffer/image=0, core `robustBufferAccess=1` and Vulkan1.3 `robustImageAccess=1`. Feature enabling retains core robustBufferAccess as required (`dxvk_device_info.cpp:725`); robustness2 is optional (`844–847`). `dxvk_context.cpp:6640–6786` updates only dirty descriptor sets and substitutes dummy resources only for unbound slots. Dummy buffer/image/texel views are lazily created and cached with atomic readiness flags and a mutex on the cold path (`dxvk_unbound.cpp:16–26`, `86–132`), so the source does not support “new dummy texture every draw”.

However, `dxvk_context.cpp:6651–6653` explicitly notes limitations: images are one texel and undefined, and image/texel formats do not match every unbound shader slot. `dxvk_unbound.cpp:136–193` creates RGBA8 one-texel images without an explicit zero clear; texel fallback uses R32_UINT (`118–124`). Core robustness bounds checking does not reproduce all D3D null-resource zero/discard semantics, and dummy storage resources can be written. This is a real compatibility limitation conditional on the game's shaders accessing unbound resources of incompatible type/format or requiring zero results. No captured GTA corruption or corresponding access rate establishes activation here.

**Safe fix direction:** type/format-correct zero-initialized dummies and explicit shader-side guards where required, with tests for unbound read/write semantics. Do not claim this optimization alone resolves performance; correct guards could add shader cost. Retain supported robustness rather than bypassing it to gain speed.

### Rank 5 — Low graphics already removes AA/SSAO; shadows and generic shader cost remain unattributed

**Status/confidence:** high confidence in archived settings, no GPU pass attribution.

`ge1034-test/settings-after.xml` contains MSAA/ReflectionMSAA/SSAO=0, FXAA/TXAA=false, Tessellation=0, low Shader/Shadow/PostFX, 1280×720 windowed, VSync=0. ShadowQuality=0 is the game's minimum value; it is not proof every shadow pass is absent. `Shader_SSA=true` must not be casually relabeled “SSAO on” when the dedicated SSAO field is zero. The source is a D3D translation layer, not GTA's graphics source; there is no evidence identifying a particular translated shader as SSAO/shadow/AA.

`d3d11_options.cpp:16–27` defaults forced volatile TGSM, extra compute UAV barriers, sample-rate shading and MSAA disabling to false; `dxbc_options.cpp:38–44` passes those through. No GTA-specific forced-cost override appears in the built-in profile: `util/config/config.cpp:365–367` sets only cachedDynamicResources="vi". Its parser (`d3d11_options.cpp:49–55`) selects vertex/index buffers, not “all textures cached”. Actual effective external config should still be recorded before asserting defaults were used.

There is no shader dump, SPIR-V/Mali ISA cost report or GPU timestamp breakdown for the foreground scene. Therefore ranking SSAO or MSAA as the present bottleneck would contradict the recorded settings. Lower resolution can only test pixel sensitivity when the scene and runtime are controlled; it would not isolate shadow, texture bandwidth, CPU translation, or compilation by itself.

### Rank 6 — Required synchronization and draw/descriptor work can be costly, but broad barrier removal is unjustified

**Status/confidence:** definite required mechanisms, low evidence for dominant frequency.

`d3d11_context_imm.cpp:915–954` synchronizes CS processing and can flush/wait for a resource during CPU Map when its access conflicts; DO_NOT_WAIT considers a flush instead. Uploads and readbacks can therefore couple game/CS/GPU progress. No call-frequency or wait-time trace proves GTA is doing expensive readbacks each frame. The BC→packed readback reverse conversion is explicitly unimplemented at `dxvk_context.cpp:719–721`; no log evidence shows GTA triggering it.

`d3d11_device.h:482–489` shows relaxed-barrier flags permit compute write-only / graphics read-write overlap. They are correctness assumptions, not a universal “Mali optimization”. Defaults are false; forcing them can change dependencies. Every successful BC decode also imposes a WAW synchronization flag as noted above. Count barrier/spill reasons and wait durations before proposing a targeted change. Do not translate a high anonymous-JIT CPU share into “barriers dominate”; the archived profile is CPU-only and unsymbolized.

## 3. Other unsupported-feature observations

- `dualSrcBlend` was made optional in `dxvk_device_info.cpp:713`; this allowed device creation but does not implement dual-source blending emulation. D3D11 blend translation still maps SRC1 factors literally (`d3d11_blend.cpp:211–214`) and graphics paths inspect dual-source state (`dxvk_graphics.cpp:1272–1274`). Conditional compatibility risk if GTA actually requests that state; no captured blend-state usage proves it. Avoid describing every absent optional feature as an expensive working software fallback.
- GTA uses d3d11/dxgi. D3D9 fixed-function and D3D9 texture adaptations explain launcher/probe compatibility, not the GTA DX11 gameplay performance. D3D9 probe success is not a GTA benchmark.
- The warning about unavailable resource-sharing formats is not proof of a rendering fallback for all game textures.
- Missing native GPL/BC/robustness2 features have specific effects above. This audit found no evidence that FEX hides an otherwise supported native GPL capability.

## 4. Measurement order and bounded implementation proposals

1. Preserve exact loaded DLL identities and hash **all** custom/new source inputs plus generated shaders. No rebuild or install was done here.
2. Record a low-overhead aggregate per-second stream: BC format/count/packed bytes/decoded bytes; GPU successes; fallback reasons; scratch allocated/live peak; pipeline compile count/time; Map wait/flush count/time; render-pass spill reasons. One counter set, not per-resource verbose logs. Include frame timestamps so streaming/compile spikes can be separated from stable low FPS.
3. On an explicitly authorized later device session, acquire GPU timestamps for upload/decode and rendering and an identical camera route with warm and cold caches. Query overhead should be bounded; CPU driver samples cannot substitute for GPU execution time.
4. If decode overhead is substantial, prototype bounded scratch reuse and subresource batching, then investigate direct destination decode only with format/usage correctness. Compare CPU fallback against GPU paths by actual format and size; tiny mip GPU dispatch overhead may matter, but there is no measured crossover threshold yet.
5. If compilation correlates with dips, fix cache lifecycle/state warmup before changing compile scheduling. If BC residency correlates with pressure, coordinate with the separate memory-budget audit; increasing the nominal VRAM report is not a remedy for 4–8× pixel expansion.
6. Validate image fidelity and memory lifetime as well as frame-time distribution. Require sustained repeatable foreground results, not isolated HUD snapshots. No FPS gain estimate is supported by the offline evidence.

## 5. Evidence boundaries and checks performed

Read latest GTA device narrative and archived loaded-map/settings/log artifacts; recomputed 22 source hashes for two source copies; checked active HEAD/dirty status; recomputed both local DLL hashes; checked matching binary decoder identifiers/error strings and build edges; traced D3D11 texture initialization→per-subresource upload→GPU/CPU decoding, descriptor fallback lifetime, feature activation and pipeline miss handling. No tests/build were necessary for this read-only audit. Memory registry lookup surfaced older ETS2/OpenGL material; no older performance result was used as current GTA evidence.

## 6. Frame cap and GTA dynamic-resource policy follow-up

No 30 FPS limiter was found in the inspected evidence. Active built-in GTA5 profile (`util/config/config.cpp:365–367`) sets only `d3d11.cachedDynamicResources="vi"`; it has no frame-rate/sync override. `dxgi_options.cpp:93–95` defaults `dxgi.maxFrameRate=0` (no configured cap), `syncInterval=-1` (application selection) and forceRefreshRate=0. `DXVK_FRAME_RATE` is a separate environment override read by `util/util_fps_limiter.cpp:129`, so checking only dxvk.conf would be insufficient. The inspected archived GTA configs (`build/gtav-custom-programs-runtime.json`, `build/cef-diagnostics/gtav-before-esync-config.ini`, `build/legendary-audit-config/config.ini`) contain no DXVK_FRAME_RATE, dxgi.maxFrameRate, maxFrameLatency or syncInterval override; some are older than GE10-34 and must not be called a complete effective configuration capture. Latest GE10-34 settings readback has VSync=0; archived GTA5_d3d11.log contains no effective limiter setting or effective configuration stanza. `game-process.json` does not supply a complete process environment. Therefore this is **no evidence of a cap**, not proof every environment/config layer was absent. 30.9 FPS snapshot also argues against a precise hard 30-FPS cap but HUD sampling alone cannot exclude pacing/intervention elsewhere. Frame latency limits in-flight work and should not be equated to a fixed 30-FPS cap without a wait/timeline trace.

The GTA cachedDynamicResources="vi" policy is already present; proposing to add it as a new optimization would duplicate existing behavior. Parser selects vertex/index resource bind flags (`d3d11_options.cpp:49–55`). In `d3d11_buffer.cpp:359–365`, when such a resource is host-visible, the policy removes the device-local preference and requests HOST_CACHED/HOST_COHERENT. `d3d11_context.cpp:23–45` also derives dynamic allocation-cache usage from these flags. On unified Mali memory, a change in flags is not automatically a physical discrete-VRAM→system-RAM transfer; actual selected memory type and cache behavior need inspection. This may improve CPU writes/read-modify-write at a GPU access tradeoff, but no captured A/B establishes whether the stock GTA workaround is optimal for this driver. It does not mean every texture is in a decoded CPU cache, and changing it should be a separate reversible controlled experiment after effective-config and selected-memory-type capture.
