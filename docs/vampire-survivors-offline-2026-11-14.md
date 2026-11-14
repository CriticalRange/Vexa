# Vampire Survivors Windows offline — 2026-11-14

## Result

On the Xiaomi Mali-G720 device, the Windows Unity 6000.0.62f1 build now reaches the title, offline menu, character selection and first-level gameplay through visible GameActivity. Screenshots show correct red title art and red health bar, green terrain and readable text. The short unattended level ran to 00:14, 13 kills, then normal Game Over; input returned from that screen. This is a short functional test, not a sustained performance/audio validation.

## White-screen cause and fix

Before offline setup Player.log reported SteamApi_Init=false and a Steamworks login NullReferenceException. The per-game standard Goldberg steam_api64.dll/config now allows offline login. The original DLL is retained at files/review-proton-20261114/vampire-offline/steam_api64.original.dll; the game EXE is unchanged. Networking and overlay are disabled, DLC.txt is empty, and saves are isolated in vexa_offline_saves. This does not launch native Steam/Steamwebhelper.

The remaining white screen was repeated Vulkan swapchain creation failure: Android AHB BGRA format 5 was reported by the Mali Vulkan ICD as R8G8B8A8_UNORM (37), whereas DXVK requested B8G8R8A8_UNORM (44). VEXA rejected the format before any presentation. OpenGL is not shipped in this Windows player (force-glcore logs missing shaders).

vulkan_wsi.cpp now retains the guest BGRA image and imports a separate native RGBA AHB transport image on this format-mismatch path. Presentation converts channels with a nearest GPU blit and preserves the existing completion/IdleNotify lifetime protocol. A raw copy was explicitly rejected after an actual pure-red native probe appeared blue. For sRGB swapchains an intermediate BGRA UNORM image preserves encoded bytes before the conversion blit, avoiding accidental sRGB decoding. Same-format imports retain their existing path. The fallback adds GPU transfer work and memory; performance cost is not benchmarked.

## Validation

- Android-native production WSI state harness passed: transfer barriers and BGRA blit; sRGB intermediate first/reused layouts; existing acquire deadlines, retirement, queue serialization, failed-submit cleanup and worker tests.
- Actual Mali ICD: 3,000 two-image UNORM Acquire semaphore+fence/render/Present cycles passed; pure-red output visually verified red after blit.
- Actual Mali ICD: 1,000 sRGB two-image cycles passed (synchronization/execution validation, no midtone gamma measurement).
- Debug APK build succeeded and was installed. Game relaunched using GameActivity, D3D11/DXVK, force-gfx-direct and 1280x720 windowed.
- Correct-color warning/title/menu, character selection, first-level enemies/attacks/health/normal Game Over verified. ALSA logs show feeding buffers with err=0; actual audible quality not verified.
- Process inventory showed Wine/Proton processes including Proton's Windows steam.exe launcher, no steamwebhelper. That Windows launcher is distinct from native Steam CEF.

The phone library record for steam-1794680 now retains the validated graphics arguments. Previous installed.json is backed up beside the original DLL. Direct review launch script: build/launch-vampire-offline-dx-direct.py; its debug environment is not persisted as library configuration.

Evidence: build/vampire-wsi-red-blit.png, build/vampire-blit-next.png, build/vampire-blit-menu.png, build/vampire-stage-start.png, build/vampire-gameplay-check.png; build/vampire-wsi-blit-apk.log. Offline DLL provenance: build/vampire-offline-layer.json.
