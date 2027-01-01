# VEXA

VEXA is an Android application for running Linux x86-64 programs through FEX and Android compatibility layers. It includes program and game management, runtime preparation, graphics integration and diagnostics. Compatibility depends on the guest, device, driver and packaged runtime; inclusion in the application does not guarantee that a program works.

The Android app is in `app/`, native runtime code in `app/src/main/cpp/`, guest compatibility libraries and probes in `guest-tests/`, and build and validation tools in `scripts/`. Other projects' sources are in `third_party/`, which is not part of this repository: the build downloads what is missing there, our FEX fork (`third_party/FEX`) and the texture layer (`third_party/bcn_layer`) included. Only `third_party/dxvk`, needed to rebuild DXVK, has to be cloned by hand. The Gradle `FEX_ROOT` property or environment variable selects another FEX tree. Refer to the build configuration for toolchain and staging requirements.

## Install

Connect the phone with USB debugging on and run:

```
./gradlew assembleDebug
```

This prepares the PC, builds, installs the app and completes everything on the phone: guest libraries, thunks, Proton, its Debian system, the Steam client libraries and Valve's ARM64 Steam client. It ends with a check that names any missing file. Only what differs is copied, and games, saves and logins are never removed. Tests are not part of this command.

- `-PVEXA_DEPLOY=OFF` builds without touching the phone.
- `python scripts/deploy.py --runtime-only` pushes only changed guest libraries and thunks from the last build.
- `python scripts/deploy.py --check` reports what is missing without changing anything.
- `python scripts/prepare_pc.py --sdk <Android SDK>` lists tools that only you can install.

- [Architecture](docs/ARCHITECTURE.md)
- [Open work](TODO.md)
- [Documentation index](docs/README.md)
- [Proton integration and validation limits](docs/proton-integration.md)
- [Unity display compatibility](docs/unity-display.md)
