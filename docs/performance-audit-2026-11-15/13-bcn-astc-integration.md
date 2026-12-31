# BCn → ASTC persistent cache integration

Historical v1 implementation. Superseded by
`14-bcn-mip-cache-v2.md`: same-session mip objects, larger disk budget and
separately bounded GPU, work and persistence memory.

Local fork: `../bcn_layer`, branch `codex/vexa-astc-persistent-cache`, upstream
`leegao/bcn_layer` at `50993a2d51772567de9c36de4d523652773f0899`.
The VEXA patch is preserved in `scripts/patches/bcn-vexa.patch`. No remote fork or
push has been made. `scripts/build_bcn_layer.py` rebuilds with Android NDK 30,
`-O2 -g`, pinned Slang and NDK glslc. Gradle preBuild invokes it. The packaged
manifest records source-file hashes and the native library SHA256.

## Launch and data flow

GameActivity enables the native layer for Proton and native ELF launches, with
`files/texturecache/<stable-game-key>/v1` as an application-private persistent
directory. FEX loads `VK_LAYER_VEXA_bcn` below Fossilize for both guest word sizes.
The library itself is Android arm64. Diagnostic counters and profiling are off.

At upload, a GPU compute decoder produces canonical RGBA8 blocks. The ASTC shader
checks the persistent table using a hash **and all sixteen exact pixels**. A hit
writes the cached ASTC block; a miss encodes and captures it. Captured records
are read only after a successful submission fence, on the existing completion
worker. Atomic, checksummed, versioned shards are written there, outside the game
thread. Invalid files are ignored. Recorded GPU resources stay alive through
command-buffer resubmission and pool/reset lifetimes.

On a subsequent device/session creation the table is loaded from disk. This
skips ASTC encoding for matching blocks, **not BC decoding or texture upload**.
The table is immutable during that session; newly captured misses become usable
on the next session. There is no promise of zero first-run stalls or zero
completion-worker overhead. Capture/table allocation and initial disk loading
still have costs.

## Coverage and correctness boundaries

- General Vulkan interception; no game archive parser or game-specific whitelist.
- BC1/2/3/7 LDR use ASTC 4×4 when the actual driver features support it. BC4/5,
  signed formats and BC6 HDR retain the suitable decoded backing format.
- Optimal 2D sampled/transfer images, mip tails, arrays/cubes and padded uploads.
- Same-format copies, bit-compatible raw copies, BC codec-reinterpreting copies,
  and exact compressed readback use a GPU shadow of the original BC bytes.
- Same-format and UNORM/sRGB image views are supported. A view that changes the
  BC decoder is explicitly rejected; it cannot reinterpret already recompressed
  ASTC bits correctly. Sparse/external/linear/unsupported image usages are also
  rejected instead of advertising fabricated support.
- OpenGL-only games do not pass through this Vulkan layer. This is not a
  universal implementation of every Vulkan image feature or proof that all games
  run. Native BC-capable drivers keep their native path.

## Bounded cache and memory

Current conservative limits: 32 MiB disk shards per game directory, at most
262,144 loaded canonical records (GPU lookup table about 42 MiB), and 4 MiB
captured records plus separate atomic claims per process. Captures remain
reserved until their recording is reset/freed. Exhaustion stops new captures,
while existing table hits remain enabled. Consequently this is a bounded cache,
not an entire AAA game's preconverted texture library. Disk eviction and lookup
limits affect hit rate, never pixel-key correctness.

The original BC shadow intentionally consumes memory for exact readback/copy
semantics. BC1 + ASTC 4×4 is three times the original packed BC1 size; BC3 + ASTC
is twice packed BC3, before temporary upload resources. Both are smaller than
uncompressed RGBA8 backing, but this is not a free or zero-copy conversion.
ASTC re-encoding is lossy.

## Validation

Host fixtures exercise actual cache serialization/table code, policy and feature
chain helpers, original-bit copy/readback code, and retained submission resources.
Android shaders and the native library are compiled during the APK build.
See `build/bcn-integration-result.json` for the final build/test artifact hashes.
No phone installation, Vulkan GPU execution, visual quality comparison, or FPS
measurement was performed in this offline implementation. Those remain required
for runtime acceptance.
