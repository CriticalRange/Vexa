# BCn mip object cache v2

This replaces the v1 block/pixel table. The local fork remains
`../bcn_layer`, branch `codex/vexa-astc-persistent-cache`. VEXA's portable fork
patch is `scripts/patches/bcn-vexa.patch`.

## Object identity and same-session reuse

The GPU hashes the actual decoded RGBA words with SHA-256 leaves of at most
256 pixels and a binary SHA-256 Merkle tree. Geometry, source BC format and
encoder policy are also compared. The CPU never guesses upload contents from
application memory at command-record time. The CPU SHA implementation is a
portable reference for tests; runtime hashing runs on the GPU.

An object represents one uploaded mip/layer or a partial-upload region, using
the padded encoder dimensions. It stores a 96-byte versioned/checksummed header
and the ASTC payload. There are no sixteen-pixel keys duplicated for every
block. A 4096×4096 object stores 16 MiB of ASTC plus 96 bytes of header.
Identical content/shape/format is reusable across distinct image handles and
mip levels. Arbitrary game archive formats do not enter this protocol.

After the first successful execution fence, the completion worker publishes
the immutable ASTC object to the current GPU atlas. Newly recorded uploads in
the **same Vulkan device/session** can use it immediately. A resubmitted
recording can also use its own immutable first capture when the current GPU
digest matches. A changed source digest misses rather than returning stale
texels. Only the first execution writes the CPU-readable capture; mutable
lookup/claim state occupies a separate GPU-only allocation.

Atlas entries are appended into separate noncoherent atoms. An earlier
recording has a fixed entry count and keeps its atlas generation alive, so CPU
publication cannot overwrite bytes that its GPU commands read. Full atlas
generations are retired; a global reservation prevents retained recordings
from making unlimited generations. If memory admission fails, encoding still
works and this upload simply does not acquire a cache capture.

## Independent budgets

| Budget | Default | Scope |
| --- | ---: | --- |
| Disk | 2048 MiB | Per game, `VEXA_BCN_DISK_MB` |
| GPU resident atlases | 64 MiB | Per process, including pinned generations, `VEXA_BCN_GPU_MB` |
| Capture/hash/job buffers | 32 MiB | Per process, including retained recordings, `VEXA_BCN_WORK_MB` |
| Persistence queue | 32 MiB | Per process, including the write currently in flight |

Atlas buffers use roughly half the GPU budget per generation. Vulkan memory
requirements are admitted **before vkAllocateMemory**. Work reservations also
round each allocation up to 16-KiB pages so thousands of tiny mips cannot evade
the budget. These are cache allocation budgets, not a limit on total game RAM;
the original BC shadows, game resources, bounded CPU file-validation temporaries,
filesystem metadata and driver bookkeeping also consume memory.

Disk uses 256 shard directories, a bounded recent-file metadata index and LRU
timestamps. Payloads are read one at a time for a bounded warm start, rather
than loading the entire disk cache into RAM. At most 512 recent candidates are
considered on warm start, and each read must fit available atlas space. Disk
trimming runs after the first persistence job, then after 32 MiB written or
128 new objects; therefore the disk target can temporarily have bounded write
overshoot. The retained file-count limit is 65,536. GPU generation retirement
is separate from disk LRU eviction.

The Vulkan completion worker does not write cache files. It submits an owned
ASTC payload to a separate low-priority disk worker. Queue saturation rejects
admission immediately instead of waiting; the live GPU entry is retained.
Atomic publication, checksums, corruption repair and version rejection protect
subsequent loads. Informational per-upload logging is off by default and can
be enabled with `BCN_LAYER_LOG_LEVEL=info`.

## Limits and acceptance evidence

- A hit skips ASTC encoding and its per-block pixel load. BC decoding,
  GPU content hashing and upload still run.
- A cold object outside the bounded resident warm set may encode on its first
  use even when a disk copy exists. This design avoids a GPU→CPU disk lookup
  round trip in the submission path; it does not promise zero runtime misses.
- Oversized objects or exhausted budgets skip cache admission safely. A whole
  8K ASTC object exceeds the default work budget; this does not prevent normal
  conversion, but such objects are not fully cached under these defaults.
- Existing v1 files are not reinterpreted: launches use `texturecache/<game>/v2`.
- BC format, image usage, readback and view coverage restrictions from v1 still
  apply. This remains Vulkan interception, not an OpenGL texture cache.

Validation commands:

```
python scripts/build_bcn_layer.py
python guest-tests/compat/run_bcn_mip_tests.py --gpu
python ../bcn_layer/tests/run_policy_tests.py
./gradlew.bat :app:assembleDebug :app:testDebugUnitTest --console=plain
```

Host tests cover SHA-256 standard vectors, object size/content/shape/policy,
atomic concurrent persistence, corruption/truncation/repair, bounded directory
metadata, disk LRU, a deliberately blocked I/O sink with immediate queue
rejection, actual production-manager allocation caps/failure cleanup,
same-session publication, immutable atlas ranges and generation retirement.
The GPU fixture runs the actual compiled hash and ASTC shaders on the desktop
NVIDIA RTX 3050, from 4×4 through 4096×4096, and compares hashes/output bytes
through misses, atlas hits, CB resubmits and changed source data.

See `build/bcn-v2-tests.log` and `build/bcn-v2-integration-result.json` for the
latest evidence. Desktop GPU tests do not establish Android/Mali gameplay,
visual quality or an FPS improvement. No phone installation/test was performed.
