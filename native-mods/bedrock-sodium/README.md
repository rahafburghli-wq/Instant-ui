# Sodium+ 1.3.7 (ARM64 LeviPack)

Native Bedrock/LeviLauncher performance mod with device-aware maximum-FPS profiles and editable manual settings.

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

- FPS / frame-time HUD (turn it off after testing to remove its sampling/overlay work).
- Disable VSync.
- Skip redundant GL program binds.
- Skip redundant GL texture binds.
- Skip redundant GL array-buffer, vertex-array and framebuffer binds.
- Entity and block-entity render-distance settings are shown but disabled in 1.3.7 for world-entry stability; do not enable renderer callbacks until the game-build camera/object layout is verified.
- VSync remains a manual on/off setting.
- Automatic optimization and a reset button to clear manual overrides.

Manual values take priority over subsequent scans until Reset manual overrides is pressed.

## UI responsiveness

Instant UI overrides Bedrock's standard UI transition timing variables and loading-bar animation timing to zero. This removes supported visual animation delays only. It does not shorten world loading, server response time, resource downloads or game initialization.

## Limits

Sodium+ does not overclock CPU/GPU, change Android's governor, bypass thermal limits, or change terrain chunk render distance. The entity and block-entity renderer hooks are disabled in this 1.3.7 stability build because the prior implementation used unverified internal layouts. Their sliders remain locked. This does not change terrain chunk loading or server simulation distance. VSync-off mode may increase heat, battery drain and tearing. Stop using experimental GL caches if visual glitches or crashes appear.

No fixed memory offsets, server packet hooks, movement edits or gameplay automation are used.

## Target and build

- Minecraft Bedrock: 1.26.66 (manifest matches version strings beginning with 1.26.66)
- Android ABI: arm64-v8a
- LeviLauncher Android native preloader
- Android NDK 28.2.13676358 (r28c)

GitHub Actions builds sodium-plus-1.3.7-arm64-v8a.levipack.

## Install and test

1. Remove older Sodium+ versions from LeviLauncher.
2. Import sodium-plus-1.3.7-arm64-v8a.levipack.
3. Enable Sodium+ and check the detected tier in its Automatic optimization category.
4. Test identical world and render settings before/after; compare average FPS and frame-time, not only peak FPS.
5. If texture issues appear, disable Skip redundant GL texture binds; if program/shader issues appear, disable Skip redundant GL program binds.
6. Turn off the FPS HUD after testing to shave off its small overlay/sampling work.

The package target is Bedrock 1.26.66. Entity and block-entity hooks are discovered at runtime and remain fail-closed when their signature or RTTI lookup is unavailable. Their actual 1.26.66 behavior still requires an in-game check; a successful build is not proof that those render-distance sliders work on-device.
