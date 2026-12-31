# 06 — Shader capture, replay and persistent pipeline cache (offline audit)

Date: 2026-11-15. Scope: current dirty VEXA/FEX sources and saved local evidence only. No phone connection, device command, build, source fix, or cache mutation on a device was performed. The only retained audit output is this document. No AGENTS.md exists in VEXA or its checked parent directories; adjacent FEX/AGENTS.md only permits AI-generated contributions.

## Conclusion

The Fossilize layer really was loaded into the saved GTA process (`build/cef-diagnostics/ge1034-test/live-maps.txt:6605-6609`). Its implementation has concrete persistence races and synchronous save stalls worth fixing. That does **not** establish shader compilation as GTA's sustained 18.9–30 FPS ceiling. GTA preload completeness, actual application-cache hit rate, and timestamps correlating novel pipeline creation with its deep dips are absent from the saved GTA evidence.

Tomb Raider provides counterevidence to a broad shared-lock diagnosis: 401 calls total 291.682 ms, p95 0.884 ms, maximum 33.711 ms; maximum lock wait 0.002 ms, total lock wait 0.005 ms. Synchronous save consumed 116.422 ms total and peaked at 32.348 ms. Creation plus recording peaked at 31.795 ms. These include startup and gameplay, not an isolated steady-state sample. See `build/tombraider-shader-perf-summary.json` and `docs/tombraider-performance-2026-11-14.md:7-9`.

## Verified execution path and what it covers

- `app/src/main/java/com/critical/vexaemulator/x11/ProtonLaunch.kt:53` unconditionally calls ShaderPreparation for each prepared PE launch. `ShaderPreparation.kt:43-47` selects the game-specific `shadercache/<identity>/v1`, every `.foz` except `combined.tmp.foz`, and the native ARM64 replay tool. This is scoped per game but not per CEF executable/process, Vulkan device or driver UUID in the filename.
- `ShaderPreparation.kt:87-91` invokes `--num-threads 2 --on-disk-pipeline-cache preparing.bin`, clears inherited Fossilize/VEXA_SHADER environment for replay, and waits before launching the game. This is **startup work**, separate from the later guest DXVK compiler pool.
- `../FEX/ThunkLibs/libvulkan/Host.cpp:134-145,1054-1067` registers the native layer search path and enables `VK_LAYER_fossilize` if enumerated. The status file is written before vkCreateInstance returns and alone would be insufficient proof; saved live maps provide stronger loaded-module evidence.
- `third_party/Fossilize/layer/device.cpp:102-126` loads driver.bin, rejects size outside 32 bytes–256 MiB and checks version, vendor/device IDs and pipelineCacheUUID. Driver version is logged, not a separate invalidation field; UUID is the appropriate compatibility identity checked here. Header validation does not prove every cached pipeline remains useful.
- `layer/dispatch.cpp:907-934` and `1083-1110` use a per-device mutex around merge, native pipeline creation/recording, reverse merge and save. A supplied application cache gets the layer cache merged into it and its contents merged back; null application cache uses layer diskCache. Both merges ignore VkResult. This does not convert all future graphics states into precompiled states.
- The normal recording path records successful pipeline create infos (`dispatch.cpp:794-808`). A future unobserved combination still has to compile when first encountered. Unsupported recording pNext structures can fail capture. Fossilize replay warms recorded Vulkan pipelines; it does not itself add graphics-pipeline-library support to Mali or DXVK.

## Findings, ordered by practical priority

### P1 — Shared driver.bin publication loses cache contributions across processes; same-PID devices also collide on temporary names

**Confidence: high for the algorithm; occurrence and FPS effect in GTA are unmeasured.**

Proof: `device.hpp:38-45` gives each Device its own diskMutex/diskCache/diskPath. `device.cpp:104` maps all of them in the same game directory to driver.bin. They load once at initialization (`105-123`). `device.cpp:140-146` uses `driver.bin.tmp.<PID>` and renames it over driver.bin without a cross-process lock or re-reading/merging the latest published cache.

Two processes can both load base C, accumulate independent A and B, and publish C+A followed by C+B. The second valid atomic replacement drops A from the persistent file. An otherwise idle launcher/CEF device can close later and replace a richer game cache with its own older snapshot. Atomic rename prevents partial visibility for *different temporary paths*, but does not union the updates. Actual concurrent CEF/GTA cache writes were not captured, so this is a reachable condition rather than a measured explanation of the saved dips.

Within one PID, two independent VkDevice objects have separate mutexes and **the same temporary filename**. Both can open it with `wb`; one truncates the other's file, and either rename/unlink can act on the other's pathname. On POSIX a second writer may also keep an already-published inode open and continue writing it. Different PID suffixes do not protect this within-PID case.

Offline Python tempfile fixture executed in this audit (all temporary files removed): two snapshots `base+A` and `base+B`, then ordered `os.replace(A, driver); os.replace(B, driver)`, produced `base+B; A update absent=True`. Opening the same temp twice with `wb` and controlled close order produced `BBBB`, confirming shared-name clobber on the Windows host too. This reproduces file-publication logic using byte stand-ins, **not Vulkan cache semantics or phone timing**; POSIX open-inode behavior is a source-derived additional condition.

Safe recommendation: unique temp names including a device/random identity; coordinate publication per directory/driver identity and merge the latest compatible cache before replacing, or publish per-process/device shards and merge safely at a quiescent preparation boundary. A file lock around rename alone does not repair stale-snapshot last-writer loss. Preserve incompatible-driver shards separately; never concatenate opaque driver cache blobs. Measure resulting hit rates and cold/warm launch hitches before claiming improvement.

### P2 — Save and pipeline creation run synchronously under one device mutex

**Confidence: high for blocking path and TR save hitch; low that it dominates GTA steady state.**

`device.cpp:130-146` performs two vkGetPipelineCacheData calls, allocates/copies the full blob, fwrite, fclose and rename synchronously. Trigger is the first create call, each 128th call, or the next creation after five seconds (`133`), plus forced close (`149-151`). It is not a background five-second timer. Even cached creation can trigger a full save because there is no dirty/growth detection. The wrapper retains diskMutex through these operations (`dispatch.cpp:907-934`), thereby serializing all app compiler threads for this device, including creation itself.

TR evidence isolates a 32.348 ms save, so short stalls are established there. It also establishes essentially no observed lock contention in that recording; an assertion that removing the mutex alone fixes ongoing FPS contradicts it. GTA needs its own create/save event timestamps correlated with visible frame dips.

Safe recommendation: coalesce persistence and move file writes/rename off caller threads using immutable snapshots. Keep required Vulkan cache synchronization around vkGetPipelineCacheData/merge, and account for object lifetime; simply removing the mutex is unsafe. Measure snapshot-copy time separately from IO, record bytes and dirty generation, bound pending snapshots, and avoid forcing unchanged saves. An opt-in save-policy A/B should retain cache input and rendering settings.

### P2 — Every launch replays unchanged archives; no completed-input skip key exists

**Confidence: high; primarily startup latency/power, not continuing gameplay FPS.**

`ShaderPreparation.kt:43-49,66-91` always enumerates, copies the previous cache, attempts a merge and launches replay when archives exist. preload.json is written (`135-139`) but never read as a completed-work key. It records counts/status without a content fingerprint, driver UUID, replay build version or options signature. A warm driver cache can accelerate replay, but replay still parses/creates pipelines. The total wall budget begins before merge (`46,94`), so merge consumes part of the nominal 30-minute budget.

Safe recommendation: skip only for an explicitly validated tuple of archive content identities, compatible driver UUID/vendor/device, replay/layer build identity and relevant options, with a valid matching driver.bin. New recordings or an invalid/missing driver cache invalidate the key. An mtime/length-only key can miss changed contents. Retain an explicit refresh route and bounded cancellation.

Counterevidence/limit: saved TR preload reports 354 graphics + 1 compute, clean completion and 926 ms total (`build/tombraider-shader-preload.json`); its replay log identifies TombRaider.exe. That is real recorded coverage for that archive, not coverage of all future TR gameplay, and is not GTA evidence. `build/shader-final-run-manifest.json` belongs to Brawlhalla, so its cache output must not be attributed to GTA.

### P2 conditional — Consolidation/deletion assumes no active recorder; length/mtime checks do not establish quiescence

**Confidence: high for missing protocol; only reachable if a previous/current recorder overlaps prepare.**

The preparation file lock (`ShaderPreparation.kt:56-61`) is acquired only by the Kotlin preparation function; layer writers do not acquire it. Archives/snapshots are selected **before** that lock (`44,49`). Merge reads them at `76-80`. After complete replay, `113-120` publishes pipelines.foz and deletes old inputs if their length/mtime still match the early snapshot.

A recorder may have an archive open, write nothing during that snapshot/merge/check interval, then resume writing after the file is deleted. On Android/POSIX those writes can land in an unlinked inode and disappear when closed. Alternatively the consolidated pipelines.foz itself can change between snapshot and publication; that target is replaced without the per-file deletion guard. A size/mtime equality check only excludes observed changes during the window; it cannot prove no future writer retains the inode. Selecting databases before the preparation lock also allows a second prepare's list to become stale while another prepare consolidates/deletes it.

Counterevidence: the intended sequence prepares before a new game's launch; session_guard now cleans abandoned tagged descendants. If all previous writers are guaranteed ended and overlapping prepares are excluded, this path is safe. That precondition is not asserted by ShaderPreparation or the capture library, and a legitimate same-session multiprocess launcher should not be confused with an orphan.

Safe recommendation: snapshot only after acquiring the prepare lock, explicitly establish writer quiescence using session lifecycle plus a shared reader/writer protocol, and compact closed immutable shards. Do not delete/rewrite an archive still owned by a recorder. Test suspended-open writer/resume and overlapping prepares with a POSIX filesystem fixture before enabling compaction changes.

### P2/P3 — Capture has 255 numbered shard slots per base/feature hash; exhaustion disables subsequent writes for that recorder

**Confidence: high; not shown exhausted in GTA.**

`instance.cpp:414-422` appends the application-feature hash to the base path and constructs the concurrent database. `fossilize_db.cpp:2103-2119` tries exclusively created numbered `.1.foz` through `.255.foz` files, then sets need_writeonly_database=false regardless of success and returns false when no slot exists. `1131` uses `fopen(..., "wbx")` for exclusive overwrite. Thus shards are designed to avoid concurrent **capture archive** file clobbering; this is separate from the custom driver.bin publication bug. There is no retry in this recorder after all slots are occupied. Successful quiescent consolidation normally recycles the space; repeated incomplete replay, crashes or unsupported captures can prevent it.

Safe recommendation: count free/occupied shards in diagnostics; report exhaustion explicitly, use unique immutable shards or retry a safe allocation strategy, and compact only closed shards. Do not present 255 as a pipeline-count cap: each allocated shard can contain many pipelines. No source limit on total recorded pipelines was found in the inspected recorder path.

### P3 — Header-valid cache rejection disables the layer cache instead of retrying blank

**Confidence: high for source; driver rejection frequency unknown.**

`device.cpp:114-123` validates the public header then calls vkCreatePipelineCache once. If it fails, diskCache becomes null and all custom caching/serialization is skipped for that Device. Replay already retries with blank initial data on failure (`cli/fossilize_replay.cpp:2130-2138`). A header-valid damaged or rejected payload can therefore disable the runtime layer cache for the session, despite continued recording.

Safe recommendation: retry an empty cache, preserve/quarantine the rejected blob and log VkResult. Header mismatch is already handled correctly by clearing bytes. Do not discard every cache solely because driverVersion text changes if the Vulkan compatibility UUID remains valid.

## Replay status and actual coverage limits

`ShaderPreparation.kt:31-35` requires exit 0, no Fossilize ERROR or `skipping.`, and matching expected/played counts. This is materially stronger than trusting process exit. Replay success counts increment only on VK_SUCCESS (`cli/fossilize_replay.cpp:1548-1554`, compute equivalent), and unsupported states emit `skipping.` (`1280-1283,1319-1322`). Native replay validates vendor/device/UUID (`1983-2032`). These are existing safeguards worth retaining.

Cache publication is intentionally weaker than archive consolidation: `ShaderPreparation.kt:110-112` promotes a nontrivial working cache after clean exit/no ERROR even if skipped/mismatched pipelines make `complete=false`; consolidation needs complete at `113`. Partial warming may still be useful, and preload.json correctly reports incomplete. Do not call a promoted driver.bin proof of full replay. The literal warning checks are coupled to tool wording; structured replay result data would make future upgrades safer.

Saved GTA does not include matching preload.json, preload.log or cache-events.log for the GE10-34 gameplay process. Its layer map is verified, but cache bytes loaded, cache contents, expected/compiled counts, creation feedback and per-frame novel state count remain unknown. Saved `GTA5_d3d11.log` is a mixed multi-launch historical log: it reports graphicsPipelineLibrary=0/not supported repeatedly (`127,196` and subsequent sections) and once eight DXVK compiler threads (`804`). Treat those as historical observations, not independently confirmed effective settings for PID22410's profiled run.

Current adjacent DXVK source defaults dxvk.numCompilerThreads to zero/automatic (`../dxvk/src/dxvk/dxvk_options.cpp:8`), uses hardware_concurrency capped at 64 for 64-bit then applies a positive explicit override (`dxvk_pipemanager.cpp:82-95`), and starts workers at Lowest priority (`118`). Those guest compiler workers differ from native replay's fixed two threads. GPL requires supported device features/properties and configuration (`dxvk_device.cpp:106-112`); a capture layer cannot supply those hardware features. Avoid increasing compiler thread count blindly: the layer currently serializes same-device pipeline calls, while extra guest threads can add CPU/memory pressure during loading.

## Next bounded verification, when device work is authorized separately

1. Preserve GTA's exact cache inputs and runtime/settings. Capture its preload result, archive hashes/counts, cache-events and a run manifest, while distinguishing CEF and GTA PIDs/devices.
2. Add opt-in structured events for cache identity, bytes, publication generation, result codes, creation feedback hit/miss, new recorded pipeline hash and create/save duration. Existing total/create timing includes recorder work and does not isolate raw driver compilation.
3. Correlate startup, first traversal/novel-state hitches, and a repeated warm stationary scene separately. A lower average FPS without repeated pipeline creation cannot be assigned to shader cache persistence from this evidence.
4. Validate multi-PID publication, same-PID multi-device paths, corrupted-header-valid blob fallback, 255 occupied shard slots, and live-writer compaction offline before any performance change. Then use a controlled repeatable gameplay comparison; no FPS gain is estimated here.

