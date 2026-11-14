# Architecture

## Application and processes

The Android manifest declares the launcher and program management activities, `GameActivity`, `RuntimeService` in `:runtime`, `RuntimeWorkerService` in `:runtime_worker`, and a separate X11 service in `:xserver`. The UI prepares a launch request and provides the Android surface; the supervisor communicates with the worker using the runtime IPC messages. The worker invokes the native runtime on a dedicated execution thread.

`RuntimeService` forwards surface updates and launch requests to the worker and receives logs and start results. It clears its connection state when the worker disconnects or its binding dies. Automatic recovery of an interrupted request is not established by this behavior and remains a backlog item. Surface recreation and missing-surface cases require end-to-end device validation.

## Native runtime and guest environment

Native runtime code under `app/src/main/cpp/runtime/` prepares configuration, paths and FEX execution. The FEX source and build are selected externally. Guest libraries, thunks, rootfs assets and Android host libraries form the compatibility boundary. GL, EGL, SDL, audio and Vulkan paths have distinct contracts; their availability depends on the selected guest and packaged artifacts.

Host and guest thunks are versioned together through their generated interfaces. When building or deploying them, verify that both halves come from compatible source and that the running process actually loads the intended files. A successful native build does not by itself establish game compatibility.

The separate X11/Proton path is described in [proton-integration.md](proton-integration.md). Runtime diagnostics and test principles are described in [DEBUGGING_STRATEGY.md](DEBUGGING_STRATEGY.md); open work is tracked in [TODO.md](../TODO.md).
