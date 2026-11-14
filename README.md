# VEXA

VEXA is an Android application for running Linux x86-64 programs through FEX and Android compatibility layers. It includes program and game management, runtime preparation, graphics integration and diagnostics. Compatibility depends on the guest, device, driver and packaged runtime; inclusion in the application does not guarantee that a program works.

The Android app is in `app/`, native runtime code in `app/src/main/cpp/`, guest compatibility libraries and probes in `guest-tests/`, and build and validation tools in `scripts/` and `tools/`. FEX is a separate source tree; the Gradle `FEX_ROOT` property or environment variable selects it. Refer to the build configuration for toolchain and staging requirements.

- [Architecture](docs/ARCHITECTURE.md)
- [Open work](TODO.md)
- [Documentation index](docs/README.md)
- [Proton integration and validation limits](docs/proton-integration.md)
- [Unity display compatibility](docs/unity-display.md)
