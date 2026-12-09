# Sodium+ 1.4.3 (ARM64 LeviPack)

Native Bedrock/LeviLauncher performance mod with device-aware maximum-FPS profiles and editable manual settings.

This is inspired by the goals of Java Edition Sodium, not a byte-for-byte Java renderer port. It uses LeviLauncher's native preloader and EGL/OpenGL ES hooks.

## Device-aware optimization

Sodium+ scans Android manufacturer/model, SoC/board, total RAM and online CPU cores.

- Maximum FPS tier: at least 5 GiB reported RAM and 8 online cores. Enables uncapped presentation (VSync off) and supported program/texture caches.
- Balanced tier: at least 4 GiB RAM and 6 online cores. Also disables VSync to remove a 60/90 FPS VSync ceiling and enables supported program/texture caches.
- Conservative / unknown: keeps experimental state caches off and preserves normal VSync pacing.

The thresholds account for Android reporting somewhat less usable memory than the advertised RAM. Your Redmi Note 14 4G 6 GB / 8-core model should fall into Maximum FPS if its system reports the expected RAM and cores; check the detected profile shown in Mod Menu.

## Render-call caches

- Redundant glUseProgram calls can be skipped while context, link and program deletion hooks remain active.
- Redundant glActiveTexture and glBindTexture calls can be skipped per active texture unit and supported texture target.
- Program/texture caches are invalidated on context changes and relevant object deletions. Buffer, vertex-array and framebuffer hooks are not installed in the low-overhead profile to avoid extra detour overhead on frequent binds.
- Manual settings can override program/texture caches independently. Disable the texture cache first if textures flicker, appear stale or render incorrectly.

These caches are experimental optimizations of redundant state-setting calls, not a replacement for Bedrock's renderer. A GL call being skipped does not guarantee an FPS gain on every world or driver.

## Manual settings

- FPS / frame-time HUD (off by default to avoid overlay/sampling work; turn it on only while measuring).
- Disable VSync.
- Skip redundant GL program binds.
- Skip redundant GL texture binds.
- VSync remains a manual on/off setting.
- Android render-thread performance hints use the platform PerformanceHintManager API when available; the OS controls core placement and dynamic frequency decisions.
- Adaptive stutter & memory guard monitors memory-pressure PSI (or MemAvailable fallback) and repeated long frames; on pressure it temporarily lowers native terrain LOD to 2 chunks, then restores the selected LOD.
- Automatic optimization and a reset button to clear manual overrides.

Manual values take priority over subsequent scans until Reset manual overrides is pressed.

## Terrain optimization port (Volt-style)

- **Chunk LOD**: 1–22 chunk start distance. Sodium+ converts the selected distance to blocks and writes the native camera's mFarChunksDistance; Bedrock then chooses its built-in TerrainLayerLOD::Low path beyond that distance. This does not inject Volt's old RenderChunk.material.bin or replace renderer shaders.
- **Tight Fog**: 1–22 chunk start distance, with a fixed two-chunk fade. It edits the native FogDistanceSetting after LevelRendererPlayer::setupFog and restores the original values before the next fog pass. It applies to terrain air fog; water, lava and powder-snow fog remain native. Tight Fog requires Chunk LOD.
- The legacy Volt-specific one-chunk-behind/grass shader treatment is not recreated byte-for-byte; this port delegates detail selection to Bedrock's native High/Low terrain LOD variants. The old material injection path is deliberately excluded because its 1.26.52 payload was documented to corrupt terrain on later builds.
- Terrain hooks are discovered from LevelRendererPlayer RTTI/vtable at runtime. Controls remain locked when their required hook cannot be resolved.

## UI responsiveness

Instant UI overrides Bedrock's standard UI transition timing variables and loading-bar animation timing to zero. This removes supported visual animation delays only. It does not shorten world loading, server response time, resource downloads or game initialization.

## Limits

Sodium+ does not overclock CPU/GPU, change Android's governor, force CPU affinity, or bypass thermal limits. The RAM guard does not forcibly free Minecraft-owned allocations. Chunk LOD changes only the engine's high/low terrain detail cutoff; Tight Fog changes only the native terrain distance-fog planes. Neither changes terrain chunk loading, server simulation distance, entity visibility or block-entity visibility. VSync-off mode may increase heat, battery drain and tearing. The Android PerformanceHintManager path only targets the EGL present thread and is skipped when the OS API is missing. Memory-pressure monitoring samples PSI or MemAvailable from a background worker; it does not try to flush Android caches. The adaptive terrain hooks require an in-game Bedrock 1.26.66 test; compilation is not proof of runtime stability.

No absolute function addresses, shader/material asset replacements, server packet hooks, movement edits or gameplay automation are used. Camera fields are read using the Bedrock 1.26.6X LeviLamina SDK layout.

## Target and build

- Minecraft Bedrock: 1.26.66 (manifest matches version strings beginning with 1.26.66)
- Android ABI: arm64-v8a
- LeviLauncher Android native preloader
- Android NDK 28.2.13676358 (r28c)

GitHub Actions builds sodium-plus-1.4.3-arm64-v8a.levipack.

## Install and test

1. Remove older Sodium+ versions from LeviLauncher.
2. Import sodium-plus-1.4.3-arm64-v8a.levipack.
3. Enable Sodium+ and check the detected tier in its Automatic optimization category.
4. Test identical world and render settings before/after; compare average FPS and frame-time, not only peak FPS.
5. If texture issues appear, disable Skip redundant GL texture binds; if program/shader issues appear, disable Skip redundant GL program binds.
6. Turn off the FPS HUD after testing to shave off its small overlay/sampling work.

The package target is Bedrock 1.26.66. Entity and block-entity render-distance controls are removed from the UI; no entity-renderer hooks are installed.
