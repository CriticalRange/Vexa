# 10 — Native build, artifact provenance and observability audit

Offline audit on 2026-11-15. No phone/ADB, production source changes, APK rebuild, deployment or runtime setting changes. Two isolated translation-unit compilations wrote into `build/performance-audit-2026-11-15/`. An inspection command also unintentionally rewrote one linked build output; the parent agent restored it from the unchanged merged-library copy matching the APK. Existing source work was preserved; details below. Read current GTA device report through the final session-guard integration section; the deliberate stop means earlier live gameplay is historical evidence, not a currently running test.

## Ranked result

1. **Confirmed build configuration gap, high confidence:** VEXA-owned native runtime/presentation translation units in the latest tested APK are compiled without optimization. FEX static code and Vulkan host thunks are separately optimized. Strong actionable candidate for avoiding avoidable bridge CPU cost; exact GTA FPS contribution remains unmeasured.
2. **Confirmed profiling correctness gap, high confidence:** external-X11 present returns before the host thunk's present timing and ADPF entry. Existing native-present profiler output does not cover the full GTA path. ADPF impact unmeasured.
3. **Confirmed optional symbol-export defect, high confidence:** JIT symbol flush time comparison is reversed; small trailing symbol batches can remain unwritten indefinitely without explicit force/size trigger. This compromises guest attribution when enabled, not proof of default gameplay overhead.
4. **Conditional logging overhead, low causal confidence:** synchronous file/logd sinks and flush-mode tracing can perturb measurements, but no evidence shows a default per-frame logging storm.

## Artifact identity and optimizer boundary

`build/session-guard-result.json:10` records tested/installed APK SHA256 `ce2e27ae4b93ff8624918f0e07a7cad6f70fe189df2ec22f992c3aebb43f5b3e`. Independently hashing `app/build/outputs/apk/debug/app-debug.apk` matches exactly. This links the local APK to saved test evidence; it does not inspect the phone today.

ZIP member `lib/arm64-v8a/libvexa.so`: 53,075,400 bytes; SHA256 `3a8cbd3f8947620dcdb5e0095b23962041e1e9110670274890af23c7f06e3bbe`. Extracted for offline inspection only as `build/performance-audit-2026-11-15/apk-libvexa.so`.

**Inspection correction:** the initial `llvm-objcopy --dump-section ... INPUT` commands omitted a distinct output filename and rewrote both the linked build library and audit extraction. Their resulting 53,019,640-byte / `d932a84d...` identity is **post-inspection**, not evidence of an original packaging difference. The original linked full-file hash was not recorded. The APK and sources were never modified.

The parent independently parsed ELF section offsets directly from the unchanged ZIP bytes and rewritten linked file: `.text` was byte-identical, 2,466,300 bytes, SHA256 `d3288862ce32b76338e7fce36b0eacb94f02dc55d5d2a0f0310331408f228921`. See `raw-elf-text-parity.json`, which supersedes the original `binary-text-parity.json` interpretation. This supports executable code parity without pretending the inspection was mutation-free.

The untouched `merged_native_libs/debug/mergeDebugNativeLibs/out/lib/arm64-v8a/libvexa.so` and `stripped_native_libs` copies both exactly match the unchanged APK member. The linked build output and audit extraction were restored to those exact bytes (53,075,400 bytes / `3a8cbd3f...`). Original rewritten bytes are retained only in the audit directory. `inspection-restoration.json` records the correction and hashes. No production source changes, relink, APK rebuild, install or device call occurred.

`app/.cxx/Debug/5k4l3x2g/arm64-v8a/build.ninja:148-153,204-217` compiles `runtime/init/syscalls.cpp`, `x11/x11_present.cpp`, `x11/vulkan_wsi.cpp` with `-g`, Android safety flags, `-fPIC`, C++20 and **no -O option**. Clang consequently uses default O0. Same pattern applies to all VEXA-owned C++ objects listed at :244. `CMakeFiles/rules.ninja:20` supplies no hidden optimization flag. Link flags :245-246 do not add O2. `compile_commands.json` independently confirms actual command expansion. `-DASSERTIONS_ENABLED=0` is present: this is not an assertion-enabled FEX diagnosis.

The source build configuration explains the split: `app/build.gradle.kts:394` explicitly configures FEX RelWithDebInfo; :119-123 defaults assertions OFF and LTO ON. Its app externalNativeBuild configuration (:514-519) does not similarly override Debug native optimization. `app/src/main/cpp/CMakeLists.txt:32-56` defines the own bridge library and :88-109 imports prebuilt FEX archives. Importing optimized archives does not optimize unrelated O0 caller translation units.

Counterevidence against claiming all emulation is O0: `FEX/build-android-arm64-ninja/CMakeCache.txt:82,103,381,426` has RelWithDebInfo, O2/NDEBUG, assertions OFF, LTO ON. Its build.ninja :575 onward shows O2 and thinLTO. Vulkan host64 `Host.cpp.o` at :5898-5902 is O2, NDEBUG, frame pointers and thinLTO; :5914-5917 links it similarly. Host32 at :6248 onward follows the same optimization pattern. Latest runtime's host-thunk file selection is covered by other audit reports; these local build commands alone do not prove a newly staged device thunk today.

DXVK is also not an O0 build: `dxvk/build-llvm64/meson-logs/meson-log.txt:742` says release, `build-llvm64/build.ninja:696-700` and `compile_commands.json:340` compile dxvk_context with O3. Commands show libc++ FAST hardening and no explicit NDEBUG in that command; do not assume every library assertion policy from the release label. The GTA report records loaded DLL pair hashes and `build/gtav-dxvk64-source.json` records customized-source provenance. Do not infer stock DXVK behavior or global bridge optimization from its release status.

## Isolated compiler experiment

Used the recorded compile_commands entries, preserving all arguments except redirecting output into the audit artifact folder and adding `-O2`. No CMake/Ninja/Gradle invocation, linking or APK change. The two O2 compiler outputs were isolated; the separate inspection/restoration incident above affected the linked library artifact, not these production object files. Both compilations succeeded without warnings. Commands and source hashes captured in `build-provenance-and-isolated-o2.json` and `binary-text-parity.json`.

| Translation unit | Existing O0 executable .text* bytes | Isolated O2 executable .text* bytes |
| --- | ---: | ---: |
| x11_present.cpp | 113264 | 40492 |
| vulkan_wsi.cpp | 265372 | 68776 |

These are sums of `.text` and `.text.*` from `llvm-size -A`, excluding unwind metadata, rodata and debug. Raw Berkeley llvm-size text aggregates were 154090→49904 and 374757→83503 respectively; those include non-executable read-only sections and must not be mislabeled instructions. Detailed section outputs and `text-section-totals.json` are retained.

Source SHA256: x11_present `e72773e312234a52ceb7dfe02dd3ff4c19db24333c09ebff0fdf15e7f826c8a5`; vulkan_wsi `39d41191d299f0c5b6a0d04d20695daf02df0cd52180577319bda649d1b3891d`.

The experiment proves the code-generation difference is material in these executed presentation components. It is not a runtime benchmark: instruction footprint, inlining and constant-folding can improve while wall time remains dominated by translated guest CPU/GPU/waits. GTA's saved libvexa sample share contains optimized FEX plus own bridge and cannot be assigned wholesale to O0. No percent-FPS promise is warranted. A future safe change is an optimized native-debug bridge configuration retaining symbols and frame pointers, followed by own native protocol/regression checks and a matched scene/profile A/B. Avoid silently switching entire APK/release policies, FEX correctness flags or game runtime simultaneously.

## Present timing and ADPF blind spot

`FEX/ThunkLibs/libvulkan/Host.cpp:371-372` immediately forwards an external-X11 present. `VexaAdpfOnPresent` and timing begin only :412 onward; the early return skips them. The 32-bit implementation :911-913 also forwards directly. `VEXA_REAL_X11` controls external bridge resolution (:176 and helper path). An empty native-present profile is therefore not evidence of cheap present in this path. Queue submit/wait wrappers have independent scopes and may still collect data; do not say all Vulkan profiling is bypassed.

ADPF thread selection :270-316 waits for Unity-specific comm names (`UnityGfxDeviceW`, `Vulkan Submissi`, `Job.worker`, busiest `Thread-6`). GTA matching is not established. Fixing placement alone is not enough to claim useful GTA hints; selecting the actual guest/render threads and API return values must be validated. No evidence establishes that absent hints explain the observed ceiling.

The WSI has its own opt-in GPU timing: `vulkan_wsi.cpp:107-113` requires `VEXA_GPU_PROFILE=1`; :1169-1175 places two timestamps around release work and :919-937 reads only after existing completion without WAIT or extra idle. It measures ownership/transport release, **not the whole DXVK frame**, GPU render workload, presentation deadline or Android compositor latency. It aggregates 120 samples mean/max; no frame-time percentile or CPU/GPU critical-path attribution follows. Profile overhead exists only when enabled and timestamp operations themselves can perturb a measured command buffer.

The saved 954-sample simpleperf report is an on-CPU sample distribution. Unsymbolized JIT and optimized FEX/own bridge mixture prevent extracting per-frame bridge costs. Mali driver CPU share is not GPU execution time. Post-Home scheduler/clock data is excluded by the current device report.

## JIT symbol buffering correctness

`FEX/FEXCore/Source/Common/JitSymbols.cpp:135-144` tests `(LastWrite - Now) < MAXIMUM_THRESHOLD`. For a monotonic clock this difference is zero/negative, hence always less than positive 100ms (`JitSymbols.h:20`); under-threshold batches never flush due to age. Size threshold or explicit forced writes (:76,101,125) can still emit data. This is a real arithmetic defect, not generic profiler advice, and agrees with audit01.

Impact: partial/stale perf map attribution for recent small code batches; relevant when JIT names are enabled. App `runtime/init/config.cpp:455-462` enables names via `fex_jitnames.flag`, so do not infer always-on symbol logging. `JitSymbols.h:25-27` documents clock overhead under stress; no current GTA clock-overhead measurement. A future fix needs a deterministic monotonic-clock fixture covering short/long intervals, threshold, forced flush, and empty buffers before collecting fresh names+maps+samples as one bounded capture.

## Logging cost and counterevidence

`runtime/init/logging.cpp:36-40,68-70` serializes FEX log messages through a mutex+dprintf file sink and logd. `logging/native_log.cpp:145-147` uses raw logd on FEX-managed threads, explicitly avoiding ART attachment. Silent logging is honored (:43 and `runtime/init/config.cpp:427`), so absence of JNI overhead matters. Handler initialization clears silent temporarily, but configuration sets actual silent state; no source proof that high-volume DEBUG logs execute every gameplay frame.

`vulkan_wsi.cpp:34-40` flushes stderr per WsiLog. Sync tracing is explicitly opt-in (:129 onward, :205-216); 1/flush mode emits events, ring mode bounds storage and dumps on requested/error conditions. Treat diagnostic trace runs separately from default performance. One unconditional acquire-wait diagnostic block :1793-1798 still does an atomic counter on each blocked acquisition; expensive string building/flush is capped to the first 40 waits process-wide. Startup image/format logs are per image, not an unlimited per-present storm. This is worth moving behind a diagnostic gate eventually, but neither these bounded logs nor the atomic alone explains sustained FPS without evidence.

## Validation and limitations

Read current docs and exact build/source lines; hashed tested APK; compared packaged/current executable text; compiled only two isolated O2 objects; captured commands/source hashes and section measurements. No gameplay, timing, thermal, GPU or phone measurement was attempted. No performance repair implemented; accidental inspection rewrite restored as documented above. Memory consulted only to maintain the distinction between historical probes/build checks and live performance evidence (`MEMORY.md:2271`); all technical findings above were independently rechecked in current files.
