# VEXA work items

This is the central backlog for the Android application and its FEX integration. An unchecked item identifies work or validation that remains; it does not assert that a failure occurs in every build or device. Verify the source revision and packaged binaries before device testing. See the [documentation index](docs/README.md) for component guidance and dated investigations.

## FEX integration and compatibility

- [ ] Complete the FEX 2610 integration review, including Android changes, thunk ABI, signals, syscalls, execution, allocator and graphics paths. Reconcile the compatibility patch checks against the merged source before adoption.
- [ ] Build and stage matching host and guest thunks; record revisions, options and hashes. Test clean install and upgrade, ELF and Proton/DXVK, GL and Vulkan, input, surface recreation, signals, exec and 32/64-bit guests.
- [ ] Validate the rpmalloc candidate in the app process with graphics, Proton, lifecycle and 32/64-bit guests; test a 16 KiB-page device when available. Establish the allocator policy from those results.
- [ ] Validate FD-backed ELF re-execution on device with `guest-tests/compat/execveat_fd_test.c` (32/64-bit, CLOEXEC and original descriptor ownership). The loader handoff is implemented; FD-backed PE remains explicitly unsupported. Expand shebang, seccomp and real Wine/PE coverage.
- [ ] Preserve the existing runtime and rollback path until the candidate and its packaged artifacts pass the compatibility checks.

## Performance investigation

- [ ] Establish repeatable same-scene gameplay measurements with frame-time p50/p95/p99, presentation, CPU and GPU evidence, frequency and thermal conditions. Measure profiling overhead and image correctness.
- [ ] Identify the render-thread critical path: separate CPU execution, runnable delay and blocking, and trace dependencies to the work that delays each frame. Complete a controlled Graphics Jobs on/off × 2/7 worker comparison where the game supports it.
- [ ] Resolve hot JIT samples to guest code or FEX/runtime work where possible. Investigate demonstrated translation, compilation, lock and scheduling costs without treating all translated guest execution as emulator overhead.
- [ ] Correlate compilation and cache events with stutters; evaluate upstream JIT/SMC changes and Vulkan pipeline caching only where measurements justify them.
- [ ] Profile Vulkan GPU work and real-game X11/DXVK WSI. Evaluate Android performance hints, pacing, rotation, thunk allocation and build options only when they address a measured constraint. Preserve synchronization and strict split-lock correctness.

## Runtime lifecycle and diagnostics

- [x] Release dead worker registrations, fail pending/in-flight launches once, bound connection waits, and bind a fresh worker on the next launch. Never replay a possibly executed request. Unit coverage added; Android process-death testing remains below.
- [x] Include the current Surface in surface-change IPC and replace the supervisor's stale Surface; detach invalid surfaces.
- [ ] Verify worker death, surface ownership, resize and recreation on Android across the UI, supervisor and worker.
- [ ] Define and test the high-frequency input transport and latency budget across processes.
- [ ] Extend launch preflight to validate required individual thunk files, URI/FD grants and permissions, with actionable path and error details.
- [ ] Validate FEX thread stack bounds and report failures before execution. Reproduce and fix the historical worker stack-bound crash if it still occurs.
- [ ] Complete structured diagnostics for host features, signal and syscall setup, core initialization, thread lifecycle and thunk loading. Expose runtime progress and failures without requiring UI consumers to parse logs.
- [ ] Avoid repeated Android `PR_SET_MM_MAP` errors when the operation is unavailable; verify launch behavior remains unchanged.

## Graphics and SDL

- [ ] Stress-test SDL3 EGL/context ownership and surface recreation. Compare synthetic SDL3 events, window properties and ordering against native SDL3 behavior.
- [ ] Pin and document the SDL3 API/SONAME scope and SDL3_image dependency contract. Validate callbacks, host dependency loading and the startup, input, audio, teardown and relaunch matrix.
- [ ] Define rendering ownership and handoff between SDL video and the GL/EGL bridge.
- [ ] Audit GL proc resolution, missing-proc behavior and aliases; test the guest ABI and synchronize generated GL proc lists. Validate EGL handle conversion and context/swap on 32/64-bit guests and multiple GPU stacks.
- [x] Add the final 14 Wine GL 1.1 exports; both guest ABIs now export 336/336.
- [ ] Validate the new selection/feedback, array, pixel-copy and stipple paths on device; resolve the documented rendering limits. Complete exports are not Wine readiness.
- [ ] Reproduce the reported viewport shimmer in Brotato and Celeste, recording framebuffer and viewport state before changing the mapping.
- [ ] Validate the Unity display compatibility path on Android, including surface recreation and multiple Unity versions. Recheck the reported black-grass shader issue on the current thunk and target driver before selecting a fix.
- [ ] Review generator null-target handling, Android-specific initialization and fatal guards; add library-specific coverage for the intended behavior.
- [ ] Verify Android build definitions are scoped to the intended targets and make optional shader-translator dependencies explicit. Add SDL interface/host symbol consistency checks.

## Audio, Steam and games

- [ ] Validate OpenAL device, context, source and buffer operations; test SDL audio fallback on Android.
- [ ] Investigate disabling unsupported OpenAL real-time priority without affecting playback.
- [ ] Establish a supported Steam client integration and verify guest initialization; the presence of a client library alone does not establish a working Steam pipe.
- [ ] Implement Hytale CDN asset retrieval and validate the complete launch path.
- [ ] Collect concrete missing-libc failures before designing additional compatibility overlays; test any implemented overlay for startup, thread, allocation and lifecycle regressions.

## Application and documentation

- [x] Remove the nonfunctional separate-window setting and its unused preference API.
- [ ] Device-test the existing game drawer Exit action (`onExit -> closeGameActivity`) for native and Proton games; Android Back remains Escape.
- [ ] Verify loading-overlay readiness and stale-output behavior across repeated launches, including failure to reset the artifact directory. The output tail starts at offset zero and the worker attempts to reset the directory.
- [ ] Review launcher readiness, runtime progress, error reporting and log export against the current UI and runtime implementation; address confirmed gaps.
- [ ] Keep the central backlog and component documentation aligned with the implementation. Retain dated investigations as evidence for their stated revisions, not as claims about current builds.
