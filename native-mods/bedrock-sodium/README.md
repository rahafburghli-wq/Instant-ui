# Sodium+ v1 (ARM64 LeviPack)

Native Bedrock/LeviLauncher performance mod with always-on supported GL skips and device-aware VSync control.

This is inspired by the goals of Java Edition Sodium, not a byte-for-byte Java renderer port. It uses LeviLauncher's native preloader and EGL/OpenGL ES hooks.

## Device-aware optimization

Sodium+ scans Android manufacturer/model, SoC/board, total RAM and online CPU cores.

- Every tier requests all six implemented GL skip caches ON. A cache actually executes only when its complete hook set is installed and Arke is not detected.
- Maximum FPS tier: at least 5 GiB reported RAM and 8 online cores. This tier also requests uncapped presentation (VSync off) to preserve peak FPS.
- Balanced and Conservative tiers preserve normal VSync pacing. You can manually enable or disable VSync, but the five GL skip preferences stay locked ON.

Device tier now controls VSync behaviour only; it does not turn supported GL skip preferences off. Monitor temperature and frame-time stability when testing demanding worlds or background apps.

## Render-call caches

- Redundant glUseProgram calls can be skipped while context, link and program deletion hooks remain active.
- Redundant glActiveTexture and glBindTexture calls can be skipped per active texture unit and supported texture target.
- Redundant glBindBuffer calls are cached only for GL_ARRAY_BUFFER; all other buffer targets always pass through unchanged.
- Redundant glBindVertexArray calls can be skipped with context and deletion invalidation.
- Redundant glBindFramebuffer calls can be skipped while read and draw framebuffer bindings are tracked independently.
- Redundant glBindRenderbuffer calls can be skipped when the current EGL context is tracked; renderbuffer deletion advances a shared epoch so other threads re-query the real binding before skipping.
- Android deliberately does not hook glEnable/glDisable: menus issue many capability toggles, and the added detour cost can outweigh the savings from skipping repeats. Capability-state caching is therefore disabled on Android.
- All state caches are invalidated on context changes and the relevant object deletions. Each cache stays off if its complete hook set does not install.
- All six skip preferences are locked ON. If a visual issue appears, disable Sodium+ as a whole while troubleshooting; Arke automatically pauses the GLES caches.

These caches are experimental optimizations of redundant state-setting calls, not a replacement for Bedrock's renderer. A GL call being skipped does not guarantee an FPS gain on every world or driver.

## Gameplay resource churn

Moving through the world and switching held items can trigger short-lived texture deletion while the renderer is still using many unrelated terrain, item and UI textures. Previously, every texture deletion cleared the whole 64-unit texture-binding validity table on the render thread.

Small texture-deletion batches (up to four names) are recorded in a bounded 64-event journal. Each renderer thread replays unseen events against its own texture-unit cache and invalidates only slots that contain deleted names, so worker-thread cleanup no longer forces the render thread to discard every cached texture binding. Large deletion batches, journal overruns, and full context/settings changes still trigger conservative invalidation. During replay, the render thread copies pending records under the journal mutex, then deduplicates deleted texture names in a fixed-size hash set and scans each cached binding once after releasing the lock. This shortens the publisher critical section and avoids repeating the full binding scan for every deletion event.

The steady-state bind path remains one atomic epoch check with no journal lock or per-unit deletion scan unless a deletion actually occurred. Tests cover both same-thread cleanup and a resource worker deleting a texture while the render thread retains unrelated terrain, lightmap and HUD bindings. The held-item-switch benchmark also verifies that changing an item texture does not forward unchanged world/UI texture binds.

This reduces avoidable GL rebinding after small resource-retirement bursts. It does not make chunk generation, entity updates or GPU rendering free, and it cannot guarantee that moving gameplay will hold the same peak FPS as standing still.

## Fast Leaves

- **Fast Leaves** is enabled by default in this Android build. It writes Bedrock's `gfx_transparentleaves:0` option so leaf blocks use the opaque / fast-leaf appearance without changing the rest of the graphics preset.
- Turn it OFF in Sodium+ settings to write `gfx_transparentleaves:1` and restore transparent leaves.
- The native mod is enabled by LeviLauncher before Bedrock initializes. It applies the selected value to the active profile's existing `options.txt` at startup. Changing the toggle while Minecraft is running saves the choice for the next full restart; it does not edit the live options file.
- The helper reads the LeviLauncher profile metadata to distinguish version-isolated from shared storage, checks only the corresponding profile/shared options paths, and updates only the `gfx_transparentleaves` line using a temporary file and atomic replacement. If no matching options file is found or an update fails, the status is shown in Sodium+ settings and no unrelated file is created.
- This setting is Android-only. Windows LeviLamina rendering is unchanged.

## Coexisting Android performance mods

Sodium+ checks the active LeviLauncher mods directory for Catalyst and Ampere Lite by folder name and the package `manifest.json` identity.

- When Catalyst is detected, Sodium+ yields EGL VSync/FPS-unlock control so the two mods do not compete for swap-interval settings.
- Sodium+'s verified OpenGL ES state caches and bounded texture-resource invalidation remain enabled (unless Arke is detected). They only skip redundant state-setting calls and retain their context/object invalidation checks.
- When Ampere Lite is detected, Sodium+ reports it in the settings compatibility status and leaves its controls untouched. No unverified Ampere Lite hook is disabled or patched.
- This detection is a conservative compatibility aid, not proof that every third-party hook is chain-safe. The exact Catalyst/Ampere Lite builds and settings still need real-device testing together with Sodium+.

The mod detector reads each installed mod folder name and at most 32 KiB from its `manifest.json`; it does not read private app data or alter another mod's files.

## Manual settings

- HUD / UI graphics-state optimization: the shared GL caches can reduce redundant state setup in HUD and menu rendering as well as world rendering. This does not skip widget draw calls or reduce the vanilla HUD redraw frequency.
- FPS / frame-time HUD (a separate Sodium+ performance overlay; turn it off after testing to remove its sampling/overlay work).
- Disable VSync.
- Skip redundant GL program binds.
- Skip redundant GL texture binds.
- Skip redundant GL array-buffer, vertex-array, framebuffer and renderbuffer binds.
- Automatic optimization and a reset button to clear manual overrides.

The six implemented GL skip preferences are always ON and are requested on every Android device tier. The caches apply globally to the renderer, so they may reduce redundant state changes in HUD/menu passes, but they are not selective HUD optimization or entity/widget culling. Runtime activation still requires the complete hook set for each cache. When Arke is detected, Sodium+ keeps the OpenGL ES caches inactive for shader compatibility; the preferences remain ON but do not execute. Vulkan uses a different graphics API, so these OpenGL ES skips do not optimize Arke's Vulkan rendering path.

Only VSync has a manual override. The supported GL skip preferences remain locked ON after device scans and restarts.

## UI responsiveness

Instant UI overrides Bedrock's standard UI transition timing variables and loading-bar animation timing to zero. This removes supported visual animation delays only. It does not shorten world loading, server response time, resource downloads or game initialization.

## Limits

Sodium+ does not overclock CPU/GPU, change Android's governor, bypass thermal limits, replace Minecraft's chunk renderer, add entity visibility culling, or change render distance. This baseline leaves Bedrock's native chunk and visibility-selection paths unchanged. Maximum FPS VSync-off mode may increase heat, battery drain and tearing; users can manually enable VSync when they prefer display-paced rendering. Stop using experimental GL caches if visual glitches or crashes appear.

No fixed memory offsets, server packet hooks, movement edits or gameplay automation are used.

## Target and build

- Minecraft Bedrock: 1.26.70 and 1.26.71 for the existing EGL/GLES state caches (manifest prefix: 1.26.7*)
- Android ABI: arm64-v8a
- LeviLauncher Android native preloader
- Android NDK 28.2.13676358 (r28c)

GitHub Actions builds sodium-plus-v1-arm64-v8a.levipack and the matching LeviMC catalog asset sodium-plus-v1-android-arm64.mcmod. Both packages include the exact same icon.png.

## Install and test

1. Remove older Sodium+ versions from LeviLauncher.
2. Import sodium-plus-v1-arm64-v8a.levipack.
3. Enable Sodium+ and check the detected tier in its Automatic optimization category.
4. Test identical world and render settings before/after; compare average FPS and frame-time, not only peak FPS.
5. This baseline keeps the EGL/GLES state-cache path and later bounded texture-resource invalidation, but does not install the extra Bedrock-native chunk, beacon or terrain-atlas hooks.
6. Turn off the FPS HUD after testing to shave off its small overlay/sampling work.

Real-device behavior still needs to be tested on your phone.


## Graphics and HUD options (v1)

- The Sodium+ FPS/frame-time overlay is off by default. Enable it in the HUD / UI optimizations category only when needed; this overlay is not the game's HUD.
- The HUD refresh interval can be adjusted from 250 to 2000 ms. Higher values reduce overlay refresh work.
- GL skip counters are optional and off by default.
- All six supported GL state caches are requested ON for HUD/menu and world rendering: duplicate GL program, texture, array-buffer, vertex-array, framebuffer and renderbuffer binds are skipped only when their complete hook sets are available and Arke is absent. This does not reduce vanilla HUD widget draw count or redraw frequency and is not entity culling.
- Entity and block-entity visibility culling is not enabled: this build has no verified safe visibility-list hook.
- Bedrock-native chunk, beacon and terrain-atlas hooks are intentionally excluded from this performance-baseline build.
- The six skip preferences remain ON. If an `mods/arke` directory is present, Sodium+ pauses the OpenGL ES state-cache hooks to avoid shader-renderer conflicts. On Arke's Vulkan path the GLES caches would not optimize Vulkan calls; a dedicated Vulkan implementation would be needed.

The Android artifact uses EGL/OpenGL ES and the Android preloader. The separate Windows x64 LeviLamina client package targets LeviLamina 26.60.x / Minecraft 1.26.60.5 and uses Direct3D 12 state caching.


## Explicitly excluded rendering features

This build contains **no entity frustum culling**, **no chunk-material cache**, and **no replacement chunk renderer**. Sodium+ leaves Bedrock's native chunk and visibility-selection paths unchanged. The GL state-call caches only skip redundant graphics-state binding calls; they do not skip entity or block rendering.


## Sodium+ v1 hot-path changes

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
- `BM_ContextSwitchRebind`, `BM_DeleteTexturesRebind`: cache invalidation after `eglMakeCurrent` and `glDeleteTextures`, including cross-context state refresh.
- `BM_TextureChurnPreserveStableBindings`: moving-gameplay resource churn with eight stable item/atlas/UI texture units and one repeatedly deleted texture; verifies that unrelated binds stay cached while the deleted binding is forwarded again.
- `BM_ItemSwitchKeepsWorldBindingsWarm`: alternates held-item textures while terrain, lightmap and HUD/UI texture units remain unchanged; verifies that only the item binding reaches the fake driver.
- `BM_DeleteBuffersBulk`, `BM_DeleteVertexArraysBulk`, `BM_DeleteFramebuffersBulk`: hook cost for deletion batches of 1, 64, 1,024 and 16,384 object names, guarding against linear scans on world-resource cleanup.
- `BM_EnableDisable`: cost of redundant and changing capability toggles through the new non-indexed state cache.

The fake driver costs almost nothing, so these numbers are Sodium+'s own overhead only. They do not include the time a real driver saves when a call is skipped, and they are not an FPS measurement.


## Scoped resource-deletion invalidation (v1)

Deleting a texture, buffer, vertex array, or framebuffer no longer flushes every GL state cache. Sodium+ maintains a separate object epoch for each cache category so other caches remain hot. For buffer, VAO and framebuffer deletion, membership checks are capped at four names. Larger batches invalidate only the matching cache in constant time rather than linearly scanning a potentially huge world/chunk resource-retirement list; tiny batches preserve unaffected cached bindings. Texture deletion advances its shared object epoch and clears the fixed 64-unit validity table once for the current thread. Other shared-context threads invalidate their own table once when they next observe the new epoch. This keeps the high-frequency bind path free of a per-unit epoch read and branch. The active texture unit and device unit limit are preserved. Epoch changes still invalidate the resource category across threads that share EGL contexts, so deleted names cannot be reused from stale cache state. Program link/delete invalidation is isolated to the program cache. Context changes and settings transitions still invalidate all applicable caches.

Android v1 skips the optional FPS overlay callback when that overlay is disabled. The v1.0.1 Android hot-path fix also removes the per-texture-bind epoch check and performs fixed-size invalidation only when texture deletion actually occurs. These changes reduce avoidable CPU work in Sodium+'s hooks; real-device FPS and frame-time changes still require testing.

## Persistent settings

The ARM64 LeviPack now bundles `config/config.json` and `config/config.schema.json` for LeviLauncher's Configure editor. At runtime, Sodium+ loads its typed config from the mod's config directory, creates the default config if it is missing, and saves each setting change. Settings include always-on supported GL skips, VSync control, FPS/GL-statistics overlay options, and bounded texture-cache invalidation.

The in-game Mod Menu remains usable if config loading fails; Sodium+ logs a warning if it cannot load or save the settings file. Changes to automatic optimization are recalculated from detected hardware when the mod starts, while manual overrides are restored from the config.
