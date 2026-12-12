# Sodium+ 3.1.0 (ARM64 LeviPack)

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
- Repeated glEnable/glDisable calls can be skipped for selected non-indexed GLES capabilities (cull, depth, stencil and related toggles). Indexed scissor and blend state are intentionally excluded because they have indexed state variants.
- All state caches are invalidated on context changes and the relevant object deletions. Each cache stays off if its complete hook set does not install.
- Manual settings can override either cache independently. Disable the texture cache first if textures flicker, appear stale or render incorrectly.

These caches are experimental optimizations of redundant state-setting calls, not a replacement for Bedrock's renderer. A GL call being skipped does not guarantee an FPS gain on every world or driver.


## Adaptive render resolution (3.1.0)

Android builds now include an opt-in render-resolution controller using the EGL window-surface and Android native-window buffer APIs.

- Manual render scale: 50–100%, in 5% steps; 100% preserves the original buffer size.
- Adaptive mode samples FPS once per second. After two consecutive low-FPS samples it reduces scale by 5%; after four higher-than-target samples it raises scale by 2%.
- The minimum adaptive scale and target FPS are configurable.
- The feature remains off by default and only activates when the EGL surface and native-window hook set is fully installed.
- It changes the game surface buffer resolution, so the entire frame (including menus) can become softer. Test touch precision and visual quality before using a lower scale.
- If Catalyst or Ampere Lite is detected, Sodium+ leaves resolution at 100% and does not install its native-window scaling hooks.

This is a native buffer-resolution scaler, not a Bedrock render-distance, entity-distance, HZB, GPU-driven draw, or LOD implementation. Catalyst and Ampere Lite are not bundled or redistributed by Sodium+; their compiled packages remain separate mods.

## Catalyst / Ampere Lite coexistence mode

Sodium+ checks sibling mod folder names, manifest text (case-insensitive), nested native-library filenames, and Android's loaded-library map for Catalyst and Ampere Lite. It can therefore recognize packages whose manifests do not contain the exact display name, provided their folder/library names or loaded library paths identify them.

When either companion is detected, Sodium+ enters a conservative compatibility mode:

- It skips its EGL native-window resolution hooks and forces render scale back to 100%.
- It disables adaptive resolution and its VSync override, leaving frame pacing to the companion / game.
- It does not install Sodium+'s EGL context hooks or GL state-cache hooks, and keeps every GL cache disabled.
- Manual controls cannot re-enable those competing features while a companion is detected.
- The `eglSwapBuffers` observer remains for the optional Sodium+ FPS overlay; it does not change GL state or surface size.

This mode is automatic and applies when Catalyst, Ampere Lite, or both are present. It does not load, patch, bundle, or redistribute either companion. Detection and safe-mode behavior still need live-device validation with the exact mod builds; because their uploaded libraries are compiled binaries without source, Sodium+ cannot guarantee compatibility with every version or loader arrangement.

## Manual settings

- HUD / UI graphics-state optimization: the shared GL caches can reduce redundant state setup in HUD and menu rendering as well as world rendering. This does not skip widget draw calls or reduce the vanilla HUD redraw frequency.
- FPS / frame-time HUD (a separate Sodium+ performance overlay; turn it off after testing to remove its sampling/overlay work).
- Disable VSync.
- Skip redundant GL program binds.
- Skip redundant GL texture binds.
- Skip redundant GL array-buffer, vertex-array and framebuffer binds.
- Skip repeated enable/disable state changes for supported GLES capabilities.
- Automatic optimization and a reset button to clear manual overrides.

The "Optimize HUD / UI graphics state" switch controls the shared GL caches. On supported Balanced / Maximum FPS profiles they can be enabled automatically. The cache applies globally to the renderer, so it may also reduce redundant state changes in HUD/menu passes, but it is not a selective HUD optimization or entity/widget culling. Arke compatibility forces the caches off.

Manual values take priority over subsequent scans until Reset manual overrides is pressed.

## UI responsiveness

Instant UI overrides Bedrock's standard UI transition timing variables and loading-bar animation timing to zero. This removes supported visual animation delays only. It does not shorten world loading, server response time, resource downloads or game initialization.

## Limits

Sodium+ does not overclock CPU/GPU, change Android's governor, bypass thermal limits, modify Minecraft's internal chunk renderer, add entity/block-entity culling, alter render distance, implement HZB occlusion, GPU-driven indirect draws, distant terrain LOD, or change particle/water/glass/entity draw distances. Those require verified Bedrock renderer hooks that are not part of the current Sodium+ source. Entity culling is not included because this build does not expose a safe Bedrock entity visibility/render-list interface; attempting it through generic GL hooks could incorrectly hide visible entities. VSync-off mode may increase heat, battery drain and tearing. Stop using experimental GL caches if visual glitches or crashes appear.

No fixed memory offsets, server packet hooks, movement edits or gameplay automation are used.

## Target and build

- Minecraft Bedrock: 1.26.70 (manifest matches version strings beginning with 1.26.70)
- Android ABI: arm64-v8a
- LeviLauncher Android native preloader
- Android NDK 28.2.13676358 (r28c)

GitHub Actions builds sodium-plus-3.1.0-arm64-v8a.levipack.

## Install and test

1. Remove older Sodium+ versions from LeviLauncher.
2. Import sodium-plus-3.1.0-arm64-v8a.levipack.
3. Enable Sodium+ and check the detected tier in its Automatic optimization category.
4. Test identical world and render settings before/after; compare average FPS and frame-time, not only peak FPS.
5. If texture issues appear, disable Skip redundant GL texture binds; if program/shader issues appear, disable Skip redundant GL program binds.
6. Turn off the FPS HUD after testing to shave off its small overlay/sampling work.

Real-device behavior still needs to be tested on your phone.


## Graphics and HUD options (3.1.0)

- The Sodium+ FPS/frame-time overlay is off by default. Enable it in the HUD / UI optimizations category only when needed; this overlay is not the game's HUD.
- The HUD refresh interval can be adjusted from 250 to 2000 ms. Higher values reduce overlay refresh work.
- GL skip counters are optional and off by default.
- The "Optimize HUD / UI graphics state" switch enables the same shared GL state caches for HUD/menu and world rendering: duplicate GL program, texture, array-buffer, vertex-array and framebuffer state changes are skipped when their complete hook sets are available. It does not reduce vanilla HUD widget draw count or redraw frequency and is not entity culling.
- Entity and block-entity visibility culling is not enabled: this build has no verified safe visibility-list hook.
- If an `mods/arke` directory is present, or Catalyst / Ampere Lite is detected, Sodium+ disables its GL state-call caches. The guard is automatic; manual cache switches cannot override it.

The Android artifact uses EGL/OpenGL ES and the Android preloader. The separate Windows x64 LeviLamina client package targets LeviLamina 26.60.x / Minecraft 1.26.60.5 and uses Direct3D 12 state caching.


## Explicitly excluded rendering features

This build contains **no entity frustum culling**, **no chunk-material cache**, and **no chunk-renderer hooks or chunk-rendering modifications**. Bedrock's normal entity and chunk rendering paths are left intact. The existing GL state-call cache only skips redundant graphics-state binding calls; it does not skip entity or block rendering.


## Sodium+ 3.1.0 hot-path changes

- The active GL cache set is published as one atomic bitmask, so each hooked GL operation checks one cache-state value instead of repeatedly loading module, setting and hook-readiness flags.
- Repeated capability toggles for selected GLES states are cached per EGL context; unknown and indexed-only state paths always pass through.
- The current EGL context is read from the thread-local context tracked by the `eglMakeCurrent` hook; the EGL query remains as a safe fallback when no context has been tracked.
- GL skip counters do not perform atomic increments unless both the Sodium+ FPS overlay and its optional GL-statistics display are enabled.
- Turning a cache or the module off invalidates cached state at the transition. Disabled hooks then pass through without repeatedly invalidating the same TLS cache on every call.

These changes reduce Sodium+'s own per-call overhead. They do not guarantee a specific FPS increase, and they cannot reclaim GPU or memory resources used by other apps such as YouTube. Test on the same device, world, render settings and background-app state when comparing builds.

## Benchmarks

`benchmarks/` measures the CPU cost of the EGL/GLES hook detours with Google Benchmark, and CodSpeed runs them on every pull request (`.github/workflows/codspeed.yml`). They build on Linux x86_64: `src/mod/BedrockSodium.cpp` is compiled unchanged against small stand-ins for the EGL/GLES and LeviLauncher preloader headers (`benchmarks/host_stubs/`), and the GL driver is replaced by a fake one that only records state.

    cmake -S native-mods/bedrock-sodium/benchmarks -B build/bench -DCODSPEED_MODE=simulation
    cmake --build build/bench --target bench_gl_hooks --parallel
    ./build/bench/bench_gl_hooks

What they measure:

- `BM_FrameTrace[caches_on|caches_off]`: one synthetic frame (about 15,750 state calls: world passes plus a HUD pass) replayed through the detours, then `eglSwapBuffers`.
- `BM_UseProgram`, `BM_ActiveTexture`, `BM_BindTexture`, `BM_BindArrayBuffer`, `BM_BindVertexArray`, `BM_BindFramebuffer`: 4,096 calls of one detour, with every call `redundant` (skipped by the cache) or `changing` (forwarded to the driver).
- `BM_BindTexturePassthrough`: the cost of a detour when its cache is off.
- `BM_ContextSwitchRebind`, `BM_DeleteTexturesRebind`: cache invalidation after `eglMakeCurrent` and `glDeleteTextures`, including the `glGetIntegerv` re-queries.
- `BM_DeleteBuffersBulk`, `BM_DeleteVertexArraysBulk`, `BM_DeleteFramebuffersBulk`: hook cost for deletion batches of 1, 64, 1,024 and 16,384 object names, guarding against linear scans on world-resource cleanup.
- `BM_EnableDisable`: cost of redundant and changing capability toggles through the new non-indexed state cache.

The fake driver costs almost nothing, so these numbers are Sodium+'s own overhead only. They do not include the time a real driver saves when a call is skipped, and they are not an FPS measurement.


## Scoped resource-deletion invalidation (3.1.0)

Deleting a texture, buffer, vertex array, or framebuffer no longer flushes every GL state cache. Sodium+ maintains a separate object epoch for each cache category so other caches remain hot. For buffer, VAO and framebuffer deletion, membership checks are capped at four names. Larger batches invalidate only the matching cache in constant time rather than linearly scanning a potentially huge world/chunk resource-retirement list; tiny batches preserve unaffected cached bindings. Texture deletion clears a fixed-size binding-validity table and preserves the known active texture unit and unit limit. Epoch changes still invalidate the resource category across threads that share EGL contexts, so deleted names cannot be reused from stale cache state. Program link/delete invalidation is isolated to the program cache. Context changes and settings transitions still invalidate all applicable caches.

This targets avoidable state re-queries during high-frequency resource cleanup. The CodSpeed before/after comparison for this change is pending, and no measured in-game lag-spike reduction is claimed.
