# Brawlhalla and Helltaker Windows device tests — 2026-11-14

Phone: TSORX4OB45L779WO, Android 16, Mali-G720-Immortalis MC12. Existing VEXA debug APK containing the Vulkan BGRA transport fix was used. All game tests used visible GameActivity.

## Brawlhalla: launch blocked

The Windows installation already existed at files/guests/steam-291550, so it was not downloaded again. Original Brawlhalla.exe is PE x86_64. Two launches were tested: library programId=steam-291550 and a direct GameActivity launch with the documented -noeac option. Both displayed: “A debugger has been found running in your system. Please, unload it from memory and restart your program.” No game menu or match was reached. The dialog alone does not identify the failing detector or establish its root cause. No executable/Steam DLL/anti-cheat patch was applied, and the library record was not changed.

Evidence: build/brawlhalla-initial.png and build/brawlhalla-noeac-result.png. Logs: build/brawlhalla-steam-291550.log, build/brawlhalla-fex_stderr.log and build/brawlhalla-windows-noeac-review-steam-291550.log. Phone direct artifacts: files/artifacts/brawlhalla-windows-noeac-review. The official historical announcement documents the optional launch argument: https://store.steampowered.com/news/posts/?appids=291550&enddate=1657116033&feed=steam_community_announcements . The test does not establish current online/EAC compatibility.

## Helltaker: installed and short gameplay test passed

Downloaded the official Windows 64-bit helltaker.zip from developer https://vanripper.itch.io/helltaker, upload 3925536, 77,857,618 bytes. SHA-256: a9dc060ee75e6a45e8200f70780954179243e5a6a509c7093c32d587eefef04f. Archive and provenance are retained under third_party/helltaker. Extracted files are installed at files/guests/helltaker-windows. No game EXE or Steam DLL modifications were needed.

Unity 2019.2.9f1 initialized D3D11 on the Mali device. Passed the graphics selector, intro dialogue and first chapter. Arrow key input moved the character and changed the first puzzle counter from 23 to 20; text, red terrain and characters rendered. Evidence: build/helltaker-progress2.png and build/helltaker-movement.png. The graphics selector may still appear at launch; Enter activates Play. The requested 1280x720 arguments are stored, but the selector also offered a saved 960x540 mode on the second run; no resolution/performance claim is made.

Added a custom library entry Helltaker (Windows), id helltaker-windows, system windows, Helltaker.exe, D3D11/windowed arguments. The old custom-programs.json is backed up at build/custom-programs-before-helltaker.json. SteamAppId=90000128 is an internal Proton prefix identifier required by the current VEXA PE launcher; it is not a claim of Steam ownership or a Steam download. Both the initial direct launch and a second launch from the saved programId succeeded. Prefix: files/compatdata/90000128/pfx. Native Steam/steamwebhelper was not launched; final process inventory contained no steamwebhelper.

The short test does not verify completion, long-session stability or audio quality. ALSA debug writes during the first run reported err=0, which does not prove audible output. No runtime source change or APK rebuild was required for this test batch.
