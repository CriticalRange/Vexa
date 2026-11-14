# Tomb Raider graphics code audit — 2026-11-14

Scope: local VEXA native WSI, i386 FEX Vulkan repacking and the dirty custom DXVK checkout. No game shader source is present. SSAO, shadow filtering and FXAA are game-supplied shader programs translated by DXVK; auditing our implementation cannot by itself prove every game shader's arithmetic or identify its GPU cost.

## Confirmed bridge defects fixed

1. `FEX/ThunkLibs/libvulkan/Host.cpp`: normal vkUpdateDescriptorSets repacked each VkWriteDescriptorSet root but left pImageInfo pointing to i386 payloads. VkDescriptorImageInfo stride is 20 bytes for i386 and 24 bytes for native AArch64. Count>1 sampler/image arrays therefore expose the wrong second/later entries to the driver. Now repacks the full descriptorCount array for image-based descriptor types, releases its temporary storage and pNext chain, and uses const cleanup for input write/copy roots. Buffer/texel pointer payloads retain their existing compatible layouts. The descriptor-template path already had its own payload conversion; that path was not the same defect.
2. Graphics pipeline roots previously constructed the nine optional state children using host_layout directly, skipping each child's custom pNext conversion. That drops extensions on rasterization, multisample, vertex input, color blend and other state children. Now uses the existing typed-array repacker for each present child and matching destruction, including the graphics root pNext chain. Native feature use remains gated; no capability spoof. Tomb Raider's captured device lacks depthClipEnable, so lost depth-clip extension data must not be asserted as this game's measured FPS cause.

## Areas inspected

| Area | Evidence from code | Remaining limit |
|---|---|---|
| 3D geometry/clipping | Local DXBC compiler replaces clip/cull built-ins with user varyings and fragment demote. The helper explicitly acknowledges per-fragment cull differs from per-primitive cull; missing pixel-shader declarations also leave planes unclipped. | Confirmed general compatibility limitation; no evidence yet that the measured TR shaders exercise it. It can affect correctness/overdraw. Not fixed by deleting clip tests or claiming equivalence. |
| SSAO / full-screen shader work | Sampling/gather/coordinate and ALU translation inspected. No new VEXA-specific SSAO kernel or CPU SSAO loop exists here. Shared descriptor repacking defect could affect any shader using descriptor arrays. | Need per-effect benchmark and actual pass mapping; unchanged upstream translation is not a conformance proof. |
| Shadows / depth | DXVK emits Vulkan depth-comparison sampling and native depth/stencil state, with a format-support-based D24S8→D32S8 alternative. Optional rasterization/depth state extensions were vulnerable to the repacking defect above. | A shadow filter's tap count and bias correctness need its actual shader/pipeline capture; no claim every shadow is correct. |
| AA | Graphics sample count follows target/rasterizer state; full sample-rate shading is enabled only for shaders flagged as requiring it. d3d11.forceSampleRateShading defaults false. | This does not prove TR is using MSAA: FXAA is a pixel-shader pass. Actual mode to be confirmed from the game's UI. |
| Particle/transparency load | Draw/descriptor and blend-state paths inspected. No local per-particle CPU renderer found. Repeated blended fragments still incur texture and framebuffer traffic. | High overdraw is a candidate, not measured particle-specific GPU attribution. |
| BC textures / transitions | Devices without textureCompressionBC remap BC formats to uncompressed images. Uploads first try GPU decode; CPU decode is an alternative. GPU path allocates a block buffer and temporary integer storage image, copies input, dispatches decode, copies decoded pixels, spills the current rendering pass and forces follow-up write synchronization. | Real cost candidate during streaming. Decoding is at upload time, not every sample. Large textures increase persistent traffic: BC1→RGBA8 about 8x bytes, BC2/3/7→RGBA8 about 4x, BC4/5→R/RG about 2x, BC6H→RGBA16 about 8x, ignoring block padding. |
| Null-descriptor emulation | Dummy images are universally RGBA8 UNORM and do not match every integer/depth/storage shader type. createImageView does not explicitly clear texels, unlike the zeroed dummy buffer. | General correctness risk for shaders that actually read those unbound resources; not a measured TR FPS cause. Needs typed, initialized resources and write-isolation semantics or shader guards. |
| WSI transport | Native GPU-only AHB transport; BGRA local image → RGBA AHB blit, plus sRGB bit-preserving staging when required. No CPU present was enabled. | Opt-in GPU timestamps now isolate the release/barrier/blit interval; CPU/X11/acquire and game rendering are outside that interval. |

## Diagnostic change and validation

`VEXA_GPU_PROFILE=1` enables a two-query timestamp pair per WSI image. Query reads occur only after the existing completion fence, before image reuse. They do not request QUERY_RESULT_WAIT, extra queue submits, or device idle. Unsupported query allocation leaves rendering active and disables timing for that image. Every 120 valid samples logs mean/max GPU microseconds; timestampPeriod and queue-family valid bits are queried truthfully and wraparound is masked. Default launches allocate no profile query pools.

APK build and host32/host64 build passed. Twelve native WSI state tests passed, including valid-bit wraparound and unavailable/nonblocking query handling. Actual i386 device probe passed the new two-entry normal sampler write (VULKAN_DESCRIPTOR_IMAGE_ARRAY_OK), existing descriptor templates, multiple barriers, secondary command execution and GPU deadbeef readback. Installed host32 SHA256 matched packaged payload 5164af19a4bfa7b23e16e641c2b7cf86554438ad9fa25bdebcb0250617293791. FEX compatibility checks passed. This is targeted validation, not Vulkan CTS.

Live TR visibly reached its menu through GameActivity after the changes. Early mixed menu/loading/benchmark-start GPU timing: 10,680 release samples, mean 284.84 us, observed maximum 3260.62 us. This is not the entire presentation or frame cost and cannot be subtracted from a complete benchmark as if it covered every pipeline. Full per-effect test results and restoration follow below.

Evidence: build/render-audit-i386-validation.log; build/render-audit-wsi-validation.log; build/render-audit-apk-build.log; build/tr-wsi-release-gpu-summary.json; build/tr-render-audit-profile.log. FEX, DXVK and VEXA all had pre-existing uncommitted changes; no reset, commit or push was performed.

## Individual-effect device benchmarks

All runs used the same installed APK, visible GameActivity, 1280x720, 60 Hz, Double Buffer VSync, Normal-derived settings, full DXVK HUD and the opt-in WSI timestamp profiler. Registry snapshots and settings screenshots verify only the named effect changed; the final reference has no graphics value differences from the original backup. AA mode 1 is **FXAA**, confirmed in Advanced Graphics. It is not an MSAA setting.

| Condition, in execution order | Minimum FPS | Maximum FPS | Average FPS |
|---|---:|---:|---:|
| Original Normal, start | 34.7 | 48.0 | 42.4 |
| Only SSAO off | 35.8 | 51.8 | 45.0 |
| Only shadows off | 36.5 | 50.8 | 44.7 |
| Only FXAA off | 35.4 | 51.0 | 44.1 |
| Original Normal, end | 34.0 | 46.6 | 42.0 |

The bracketing baseline drift is 0.4 FPS (about 1%). Relative to the starting reference, the single-pass changes are +6.1% SSAO off, +5.4% shadows off, +4.0% FXAA off. These are modest directional changes, not exact GPU pass costs, repeated statistical estimates, or proof that shader arithmetic is correct. They do not identify any one effect as the dominant cause of the remaining frame cost. Settings, timestamps, VSync and instrumentation are common to this series; absolute values must not be compared to the previous session's 50.7 FPS as a proven regression or improvement. No instrumented-versus-uninstrumented benchmark comparison was done.

Current HAL temperatures around the effect tests: CPU/GPU 61.272, 62.768 and 63.777 C; skin 44.5-44.6 C; status 0. End-reference start: CPU/GPU 62.715 C, skin 44.6 C, status 0. Historical cached 93 C values in dumpsys are not these current readings. This does not exclude frequency/power variation.

Evidence: build/tr-render-effect-results.json, build/tr-render-{ssao,shadows,aa}-settings-diff.json, matching settings/benchmark-result PNGs, per-condition user.reg and thermal snapshots, build/tr-render-audit-final-profile.log. A temporary native XTEST helper sent inputs to the existing game's X11 display; it did not launch a background game or change the rendering backend. Some menu clicks hit unrelated submenus and were corrected before runs; these were not counted as benchmark samples.

## Conclusions and next measured work

- The two i386 ABI defects above are real correctness fixes, installed and exercised. No controlled pre-fix comparison establishes their FPS effect.
- BGRA/RGBA release transport is a small measured GPU interval; CPU presentation/X11/acquire still have separate unmeasured costs.
- SSAO, shadows and FXAA have modest single-effect benchmark impacts. Game-supplied shaders still need capture/reference testing to validate their arithmetic. The existing FEX pass profiler is gated out of 32-bit thunks and cannot supply TR pass attribution.
- The strongest concrete code-level optimization candidate for transition hitches is BC upload/decode: measure GPU versus CPU decode counts, bytes, temporary allocations and pass spills, then reuse temporary resources and batch work only with correct fence lifetimes. Persistent uncompressed textures can also increase bandwidth; changing format strategy requires separate correctness and performance validation.
- Measure rendering-pass breaks, barriers, fragment/texture traffic and particle overdraw with the 32-bit path before changing synchronization or shader behavior. Do not blindly remove barriers, clip tests or shadow comparisons for FPS.
- Clip/cull emulation and typed/initialized null resources remain unresolved general compatibility issues. Their use in the measured Tomb Raider shaders is unproven. The earlier resolution-change color-band defect also remains unresolved; resolution was held fixed here.

After the tests, the app was stopped, only the Graphics registry section was restored from build/render-audit-original-user.reg, and exact readback was verified. GameActivity was relaunched without VEXA_GPU_PROFILE/PROTON_LOG overrides; final visible startup verification follows in the device evidence. The user's original graphics settings were preserved.

Final verification: build/tr-render-normal-restored.png shows the live Tomb Raider main menu after the normal GameActivity relaunch. The running game process environment has VEXA_GPU_PROFILE and PROTON_LOG unset (build/tr-render-normal-env-check.txt).
