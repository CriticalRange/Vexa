# Compatibility findings

Compatibility depends on the guest, Android device, GPU driver and the runtime actually packaged and loaded. Check the source revision and artifact identity before applying a finding from an earlier investigation.

- Host and guest thunk interfaces must match. A successful build or an existing library file does not prove that the running process loaded the intended pair.
- Rootfs, loader, guest libraries and thunk assets must be validated together. Packaging and first-launch staging can change the files used by the runtime.
- Android process, surface, signal and allocator behavior requires device testing; host-only probes do not establish app or graphics compatibility.
- A JIT-region CPU sample can be translated guest code. CPU scheduling waits and presentation waits do not by themselves identify the source of a slowdown.
- Guest-specific findings are documented in dated investigation records; their limits are listed in each record and the [documentation index](README.md).

Open validation and implementation work is tracked in the [backlog](../TODO.md).
