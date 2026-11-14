# Debugging

Record the guest, device, Android version, graphics driver, VEXA and FEX revisions, build options, runtime assets and launch settings before diagnosing a failure. Verify the binary loaded by the running process where possible; a source revision or successful build alone does not identify the installed runtime.

Start with application and worker logs and the launch artifacts. `RuntimeWorkerService` forwards native log events to the supervisor; the application also has a logs screen. Optional root diagnostics are controlled by `RootLogCollector` and are not required for ordinary launches. Collect sensitive logs and guest data only as needed and preserve saves before experiments.

For graphics, distinguish guest execution, host thunk and driver behavior, surface lifecycle, presentation and GPU execution. Keep host and guest thunk versions paired. Verify actual output, not only successful initialization. For Proton, also distinguish the executable, prefix, rootfs, X11 server and helper-process lifetimes; see [Proton integration](proton-integration.md).

For performance, compare repeated runs in the same scene and settings, with frequency and thermal state recorded. Report frame-time distributions and profiling overhead. JIT samples can represent translated guest work, and a swap or fence wait is not a direct GPU timing measurement. Trace draw calls only in short diagnostic captures because they add overhead.

The FEX 2610 candidate's GL ATrace sections are opt-in: create `files/vexa_gl_atrace.flag` before starting the runtime and enable Android tracing for the runtime process. The thunk also checks `VEXA_GL_ATRACE=1` in its host process environment; a guest-only environment setting is insufficient. Confirm that the installed GL host thunk includes this option before relying on it. The option is read once per process; remove the flag or unset the host environment variable and restart the runtime after capture.

Device results are scoped to the tested APK, runtime, guest, driver and conditions. Record missing permissions or missing symbols as limitations rather than inferring a cause. Test clean installs and upgrades separately after runtime packaging changes.
