# Sodium+ 2.1.6 (ARM64 LeviPack)

Native Bedrock/LeviLauncher performance mod with device-aware maximum-FPS profiles, editable manual settings, and optional render optimizations.

This is inspired by the goals of Java Edition Sodium, not a byte-for-byte Java renderer port. It uses LeviLauncher's native preloader and EGL/OpenGL ES hooks.

## Device-aware optimization

Sodium+ scans Android manufacturer/model, SoC/board, total RAM and online CPU cores.

- Maximum FPS tier: at least 5 GiB reported RAM and 8 online cores. Enables uncapped presentation (VSync off) and each GL state cache whose full hook set is ready.
- Balanced tier: at least 4 GiB RAM and 6 online cores. Enables supported GL state caches but keeps normal VSync pacing.
- Conservative / unknown: keeps experimental state caches off and preserves normal VSync pacing.

The thresholds account for Android reporting somewhat less usable memory than the advertised RAM. Your Redmi Note 14 4G 6 GB / 8-core model should fall into Maximum FPS if its system reports the expected RAM and cores; check the detected profile shown in Mod Menu.

## Render-call caches

- Redundant glUseProgram calls can be skipped while context, link and program deletion hooks remain active.
- Redundant glActiveTexture and glBindTexture calls can be skipped per active texture unit and supported texture target.
- Redundant glBindBuffer calls are cached only for GL_ARRAY_BUFFER; all other buffer targets always pass through unchanged.
- Redundant glBindVertexArray calls can be skipped with context and deletion invalidation.
- Redundant glBindFramebuffer calls can be skipped while read and draw framebuffer bindings are tracked independently.
- All state caches are invalidated on context changes and the relevant object deletions. Each cache stays off if its complete hook set does not install.
- Manual settings can override either cache independently. Disable the texture cache first if textures flicker, appear stale or render incorrectly.

These caches are experimental optimizations of redundant state-setting calls, not a replacement for Bedrock's renderer. A GL call being skipped does not guarantee an FPS gain on every world or driver.

## Manual settings

- HUD / UI graphics-state optimization: the shared GL caches can reduce redundant state setup in HUD and menu rendering as well as world rendering. This does not skip widget draw calls or reduce the vanilla HUD redraw frequency.
- FPS / frame-time HUD (a separate Sodium+ performance overlay; turn it off after testing to remove its sampling/overlay work).
- Disable VSync.
- Skip redundant GL program binds.
- Skip redundant GL texture binds.
- Skip redundant GL array-buffer, vertex-array and framebuffer binds.
- Automatic optimization and a reset button to clear manual overrides.

The "Optimize HUD / UI graphics state" switch controls the shared GL caches. On supported Balanced / Maximum FPS profiles they can be enabled automatically. The cache applies globally to the renderer, so it may also reduce redundant state changes in HUD/menu passes, but it is not a selective HUD optimization or entity/widget culling. Arke compatibility forces the caches off.

Manual values take priority over subsequent scans until Reset manual overrides is pressed.

## UI responsiveness

Instant UI overrides Bedrock's standard UI transition timing variables and loading-bar animation timing to zero. This removes supported visual animation delays only. It does not shorten world loading, server response time, resource downloads or game initialization.

## Limits

Sodium+ does not overclock the CPU/GPU, change Android's governor, bypass thermal limits, or change render distance. Entity frustum culling is opt-in and off by default for maximum FPS. Enable it only when it improves frame time in your world; per-actor AABB/frustum checks can add CPU overhead on phones. Restart Minecraft after enabling so the native actor-render hooks are installed. When culling is off at startup, those hooks are not installed at all. The feature is frustum culling only: it hooks `LevelRendererCamera::render`, classifies each camera with `getCameraType`, and skips an entity draw call only during the active player-camera pass when Bedrock reports the entity bounds outside that camera's frustum. Shadow and other camera passes are left untouched. Android uses the preloader RTTI/vtable resolver as a fallback if the game does not export the camera render or camera-type methods. It does not perform wall/terrain occlusion culling, does not cull block entities, and does not stop entity simulation. The graphics settings screen keeps the requested toggle separate from hook readiness and shows both hook status and the number of actor draws actually skipped. If required symbols/hooks cannot be resolved, the setting remains on but the status explicitly reports that culling is unavailable. VSync-off mode may increase heat, battery drain and frame-time variance. Stop using experimental GL caches if visual glitches or crashes appear.

No fixed memory offsets, server packet hooks, movement edits or gameplay automation are used.

## Target and build

- Minecraft Bedrock: 1.26.70 (manifest matches version strings beginning with 1.26.70)
- Android ABI: arm64-v8a
- LeviLauncher Android native preloader
- Android NDK 28.2.13676358 (r28c)

GitHub Actions builds sodium-plus-2.1.6-arm64-v8a.levipack.

## Install and test

1. Remove older Sodium+ versions from LeviLauncher.
2. Import sodium-plus-2.1.6-arm64-v8a.levipack.
3. Enable Sodium+ and check the detected tier in its Automatic optimization category.
4. Test identical world and render settings before/after; compare average FPS and frame-time, not only peak FPS.
5. If texture issues appear, disable Skip redundant GL texture binds; if program/shader issues appear, disable Skip redundant GL program binds.
6. Turn off the FPS HUD after testing to shave off its small overlay/sampling work.

Real-device behavior still needs to be tested on your phone.


## Graphics and HUD options (2.1.6)

- The Sodium+ FPS/frame-time overlay is off by default. Enable it in the HUD / UI optimizations category only when needed; this overlay is not the game's HUD.
- The HUD refresh interval can be adjusted from 250 to 2000 ms. Higher values reduce overlay refresh work.
- GL skip counters are optional and off by default; they only increment while the Sodium+ FPS overlay and its statistics toggle are both enabled.
- The "Optimize HUD / UI graphics state" switch enables the same shared GL state caches for HUD/menu and world rendering: duplicate GL program, texture, array-buffer, vertex-array and framebuffer state changes are skipped when their complete hook sets are available. It does not reduce vanilla HUD widget draw count or redraw frequency and is not entity culling.
- Entity frustum culling is off by default (opt in from Graphics optimizations, then restart Minecraft to install its hooks). It uses runtime-resolved Bedrock symbols and stays inactive if its complete hook set cannot be installed. Because per-actor AABB/frustum checks add CPU work, enable it only if it improves your frame time in your world. It still needs live-device verification on Android 1.26.70.
- If an `mods/arke` directory is present beside Sodium+ in the mods directory, Sodium+ disables all redundant GL state-call caches to reduce shader-renderer conflicts. The guard is automatic; manual cache switches cannot override it.

The Android artifact uses EGL/OpenGL ES and the Android preloader. Its entity-frustum hook is separate from the Windows LeviLamina implementation and requires live-device verification.
