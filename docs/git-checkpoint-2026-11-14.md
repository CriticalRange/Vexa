# VEXA and FEX checkpoint — 2026-11-14

The current working changes were saved in VEXA on `codex/runtime-checkpoint-20261114` and FEX on `codex/vexa-runtime-checkpoint-20261114`. FEX is pinned at `a680ea977ddf6021df78c173175fda244a016bf1` in `scripts/fex.lock.json`.

VEXA origin/main had three commits absent from the local baseline, including the experimental FEX 2610 integration. A trial merge showed incompatible runtime/binary changes and conflicts. The merge was aborted after the full local checkpoint was committed; neither main branch was force-pushed or rewritten. The checkpoint branches preserve the current device-tested implementation without silently switching to the experimental FEX build.

Four evolved FEX compatibility patches (proton-fs, rootfs-open, android-pid, android-mmap) were refreshed against the committed source using an isolated temporary Git index. The FEX working tree was not reset or modified by the refresh. Strict pin verification passes with the exact clean FEX commit. Patch files retain required diff context whitespace; ordinary changed source files pass diff whitespace checks.

Validation before publication: app debug unit tests and debug APK assembly passed; 19 portable compatibility tests passed. Previous i386 device GPU and WSI timing results remain documented in the Tomb Raider render audit; the checkpoint is not a claim that resolution-change corruption or all compatibility/performance limitations are fixed. Build outputs, caches and other existing ignored files remain local; tracked runtime payloads and non-ignored project files are included.
