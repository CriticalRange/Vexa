# Brotato Linux startup crash

Device: Xiaomi 2407FPN8EG, Android 16. Steam app 1942280, Linux Brotato 1.2.0.3.

The startup crash was a guest null dereference at x86 RIP `0x43f651`
(`movq (%rbx), %rdx`), after creating two GLX contexts. RBX held the
null XVisualInfo returned by glXGetVisualFromFBConfig. This was established
with temporary RestoreRIPFromHostPC logging; that instrumentation was removed.

The GL guest bridge's VexaGlxVisualInfo resolves XDefaultScreen,
XDefaultVisual and XGetVisualInfo from guest libX11. The Android X11 shim
provided only the last of these, so visual lookup returned null. Added
XDefaultScreen and XDefaultVisual using the initialized Display/Screen data.

Validation: assembleDebug passed; installed APK launched with the saved
`programId=steam-1942280` profile and reached the rendered main menu while
the runtime worker remained alive. No rendering-driver override was required.
Evidence: `build/brotato-diagnosis/menu.png` and captured stack samples.
This verifies startup, not sustained gameplay or audio quality.
