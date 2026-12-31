# Android simpleperf and ATrace

For low-overhead release profiling, the manifest permits shell profiling using `profileable`; native libraries retain symbols via the existing packaging configuration. Debug builds also support run-as. Device/SELinux policy and available events still apply. Use matching unstripped binaries and FEX JIT maps for guest attribution; a JIT region is not automatically FEX overhead.

Tested on the connected device with NDK 29 arm64 simpleperf, debug APK and the UnityGfxDeviceW thread in `:runtime_worker`: user-only `cpu-clock:u`, 200 Hz, five seconds produced 552 samples and zero lost. Whole-process recording and the device's /system/bin/simpleperf encountered device property or access failures; success for all processes and release builds is not implied. Set `security.perf_harden` temporarily through adb shell if required and restore the previous value after recording. Do not change properties from the app.

Example (substitute actual thread ID):

```
adb push <NDK>/simpleperf/bin/android/arm64/simpleperf /data/local/tmp/simpleperf-ndk
adb shell run-as com.critical.vexaemulator cp /data/local/tmp/simpleperf-ndk files/simpleperf-ndk
adb shell run-as com.critical.vexaemulator chmod 700 files/simpleperf-ndk
adb shell setprop security.perf_harden 0
adb shell run-as com.critical.vexaemulator files/simpleperf-ndk record -t <TID> -e cpu-clock:u -f 200 --duration 5 -o files/perf.data
adb shell run-as com.critical.vexaemulator files/simpleperf-ndk report -i files/perf.data
adb shell setprop security.perf_harden 1
```

ATrace selection must include the runtime process as well as the package: `atrace --async_start -a com.critical.vexaemulator,com.critical.vexaemulator:runtime_worker gfx`. Stop with `atrace --async_stop gfx`. Confirm actual process names on each build. GL present, swap and selected draw calls appear; trace per draw has significant capture overhead, so do not use tracing-on FPS as an uninstrumented baseline. Traces include host call wall time, not independent GPU execution time. Trace enablement and profileability are separate.
