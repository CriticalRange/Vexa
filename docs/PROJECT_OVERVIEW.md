# Project overview

VEXA runs Linux x86-64 programs on Android using FEX and compatibility components. The application manages programs, launch requests, Android lifecycle and diagnostics; the runtime prepares the guest environment and executes the selected program. Graphics, input, audio, Steam and Windows/Proton support have separate compatibility requirements and validation limits.

The project targets reusable compatibility rather than a single game. Individual game investigations provide test cases, not universal compatibility guarantees. See the [architecture](ARCHITECTURE.md), [backlog](../TODO.md), and [documentation index](README.md).
