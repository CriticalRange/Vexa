# Legendary suitability for VEXA — 2026-11-14

## Decision

Legendary is a good candidate for the **Epic account, library, download/import and launch-parameter layer**. It is not a replacement for Rockstar Games Launcher, and the current VEXA Windows launch path cannot accept it unchanged. GTA V readiness remains conditional on actual Epic entitlement/launcher handoff and Rockstar operation in the same Proton prefix. No account login, game download or phone interaction was performed for this audit.

## Sources and revision

Inspected upstream Legendary commit `170964e75affc0c04be467ec2b12879376738ef5` (2026-11-04), version 0.21.1, cloned into ignored build/legendary-audit. Dependencies in pyproject.toml are Python >=3.10, requests, filelock and pycryptodomex; webview is optional. Upstream declares GPL-3.0-or-later; redistribution must account for its license.

- [Legendary source](https://github.com/legendary-gl/legendary/tree/170964e75affc0c04be467ec2b12879376738ef5)
- [Dependency metadata](https://github.com/legendary-gl/legendary/blob/170964e75affc0c04be467ec2b12879376738ef5/pyproject.toml)
- [Launch construction](https://github.com/legendary-gl/legendary/blob/170964e75affc0c04be467ec2b12879376738ef5/legendary/core.py#L836)
- [JSON return before subprocess launch](https://github.com/legendary-gl/legendary/blob/170964e75affc0c04be467ec2b12879376738ef5/legendary/cli.py#L688)
- [Rockstar offline instructions](https://support.rockstargames.com/articles/25mTxnG63MfCGZua50IhjH/launching-grand-theft-auto-v-on-pc-in-offline-mode)
- [Epic Rockstar authorization](https://www.epicgames.com/help/c-32735058/c-37477814/rockstar-games-a16947732)

## Verified source fit and gaps

| Component | Finding | VEXA implication |
|---|---|---|
| Epic authentication/library | Auth, library and metadata APIs are implemented; list-games/list-installed support JSON. Webview is optional. | Reuse core/backend behind Android UI; external-browser authorization can avoid embedding Epic's full Windows launcher. Actual account flow is untested. |
| Downloads/import | Manifest/chunk downloader supports resume and installed-game import. | Initially install on PC and transfer/import files to avoid making Android download throughput a blocker. This does not transfer a valid Rockstar activation by itself. |
| Downloader resources | Multiprocess downloader uses SharedMemory and queues; defaults to up to 16 workers and 1 GiB shared memory. | Explicitly tune workers/memory and test Python POSIX shared memory/semaphores/cancellation under the Android app UID. Existing FEX /dev/shm remapping is a useful foundation, not proof of compatibility. |
| Launch parameters | get_launch_parameters assembles installed executable, game metadata arguments, exchange-code auth, optional ownership token, cwd/environment and Wine wrapper/prefix. CLI launch --json returns these before Popen. | Consume parameters as structured data and let GameActivity/runtime supervisor launch and own the process tree. Do not let an independent Legendary Popen bypass lifecycle/surface management. |
| Existing VEXA launcher | ProtonLaunch.prepare requires nonzero numeric SteamAppId, uses compatdata/<id> and Steam-oriented shader/cache identity. ShaderPreparation repeats the SteamAppId assumption. | Add an explicit store/game identity and stable non-Steam prefix/cache key. Separate real store authentication from runtime bookkeeping; do not equate a fabricated Steam ID with Epic ownership. |
| Rockstar handoff | No Rockstar/GTA-specific implementation found by source search; the generic path passes metadata executable and Epic parameters. Rockstar's own offline instructions still start with signing into its launcher. | Test Rockstar installer/login and the actual Epic game's installed launch metadata in one prefix. Legendary cannot be claimed to remove Rockstar requirements. |
| Runtime packaging | Current VEXA session helper is guest Linux Python under FEX. Current Legendary is Python with a native crypto dependency. | A guest Linux installation is the shortest reuse path; it still needs requests TLS/CA, Cryptodome and multiprocessing tests. A native Android ARM64 sidecar is a later packaging project, not a drop-in desktop Linux binary. |
| Lifecycle/UI | VEXA proton_session.py already retains a session until wineserver exits and supervises helper children. | Reuse this ownership with a store-aware launcher chain; visible windows remain in GameActivity. |

## Bounded local smoke checks

Created an isolated Windows virtual environment under ignored build/legendary-check-venv and installed the inspected source. `legendary --version`, `legendary launch --help`, and `legendary list-installed --json` succeeded. The config directory was explicitly isolated; the installed list was empty. No user's Epic credentials were read or imported.

A synthetic in-memory fixture exercised get_launch_parameters with the Linux platform branch: custom Wine wrapper and prefix were retained, exchange-code arguments were generated from fake data, and an argument containing spaces kept its boundary. Evidence: build/legendary-mock-launch-result.json. This is a launch-construction check only; it does not test real Epic authentication, GTA metadata, Rockstar, downloads, TLS on Android or phone execution.

## Recommended implementation sequence

1. Add an Epic backend adapter and explicit store identity; preserve the current Steam path and GameActivity supervision.
2. Package a pinned Legendary backend in the existing guest rootfs; validate help/imports, HTTPS certificates, crypto, file locks and multiprocessing with small bounded fixtures before any large download.
3. Authenticate Epic through the user's browser flow, list owned apps, and inspect the actual GTA Legacy app/manifest/executable/prerequisites. Do not guess the Epic app identifier or availability from ownership of Enhanced.
4. Import files downloaded by the user's PC, install Rockstar into the same app-private prefix, and test its visible login/startup. This is the decisive GTA blocker.
5. Request fresh Epic launch parameters immediately before launch and pass structured arguments to GameActivity's session. Keep auth-bearing JSON/arguments out of persistent diagnostics.
6. Only after launcher authorization succeeds, test Legacy Story Mode with the existing Vulkan path. Revisit in-device download performance separately.

No production Epic integration or Rockstar compatibility fix is included in this research checkpoint. The source audit supports proceeding with a prototype, not a promise that GTA V will launch.
