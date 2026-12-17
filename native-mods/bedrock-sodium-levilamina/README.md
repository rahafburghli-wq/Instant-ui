# Sodium+ v1 — Windows LeviLamina client

Windows x64 client mod for LeviLamina 26.60.x, targeting Minecraft client 1.26.60.5. This is separate from the Android LeviLauncher Preloader package.

## Included

- D3D12 command-list state caching for repeated pipeline, root-signature, topology, viewport, scissor, blend, stencil and descriptor-heap calls.
- Automatic Windows performance profile based on physical RAM and logical processor count.
- Optional VSync change for the Maximum FPS profile unless manually overridden.
- Click-through FPS/frame-time overlay, enabled by default so users can verify that DXGI Present interception is active.
- Diagnostic D3D12 skipped-call counters are off by default; enabling them adds atomic increments to the intercepted state-call path.
- Arke detection disables state caching as a compatibility precaution.
- The exact Sodium+ icon is included as `icon.png` and referenced by the Windows mod manifest. The ZIP packages the same PNG used by the Android LeviPack and LeviMC catalog.

## Windows package in v1

- D3D12 and DXGI hooks are installed synchronously during LeviLamina's `load()` callback. Hook installation no longer waits for a new worker thread, removing a scheduling race where Bedrock could create its renderer/device first.
- The background worker now handles only the overlay and low-frequency config/compatibility polling.
- The common command-list path holds one strong thread-local reference to its state entry. Repeated calls avoid `weak_ptr::lock()` refcount traffic and the global map lookup.
- The current Windows thread ID is cached in TLS rather than queried on every intercepted state call.
- Command lists accessed from multiple threads still use the per-list shared-mutex fallback. The D3D12 state comparison and invalidation rules are unchanged.
- Diagnostic counters are opt-in to keep their atomics out of the default render path.

The Windows renderer implementation is unchanged in the v1 update; this package is rebuilt and version-aligned with the Android release. It does not claim additional Windows FPS gains.

## Explicitly excluded

- No entity frustum culling or entity-render skipping.
- No chunk-material cache, chunk-render cache, or chunk-renderer hooks.
- No changes to Bedrock's normal entity, block-entity, or chunk rendering paths.

The D3D12 state cache only skips redundant graphics-state setup calls. It does not skip entity draws, block draws, or chunk rendering.

## Configuration

The package includes `config/config.toml` and `config/config.schema.json`, so LeviLauncher can expose it in the **Configure** editor. The mod also supports legacy `config.ini` files from earlier installs; new installs use TOML. Restart Minecraft after changing renderer settings.

```toml
auto_optimize = true
hud_ui_manual_override = false
optimize_hud_ui_state_calls = true
vsync_manual_override = false
disable_vsync = false
frame_limit_manual_override = false
unlock_renderdragon_fps = true
hud_enabled = true
hud_manual_override = false
hud_show_state_stats = false
hud_stats_manual_override = false
hud_refresh_ms = 500
```

- Set `auto_optimize = false` to disable automatic hardware tier selection.
- For manual state caching, set `hud_ui_manual_override = true` and `optimize_hud_ui_state_calls = true` or `false`.
- For manual VSync control, set `vsync_manual_override = true` and `disable_vsync = true` or `false`.
- For manual RenderDragon frame-limit control, set `frame_limit_manual_override = true` and `unlock_renderdragon_fps = true` or `false`. Automatic mode enables it on the detected Maximum FPS tier.
- The FPS/frame-time overlay is enabled by default; hide it with `hud_manual_override = true` and `hud_enabled = false`.
- To enable skipped-call counters, set `hud_stats_manual_override = true` and `hud_show_state_stats = true`.
- `hud_refresh_ms` is clamped to 250–2000 ms.

## FPS testing note

The Windows build now also targets RenderDragon's own frame-time limiter, in addition to DXGI/VSync. This can remove a software cap when that cap is the bottleneck, but it does not lower GPU load, CPU world simulation, or draw-call cost. A GPU-bound scene may show little or no FPS increase. The HUD reports whether the RenderDragon cap hook applied.

Catalyst-style entity, block-entity, terrain-detail and particle distance controls are not all implemented yet. Do not treat the current build as feature parity with Catalyst.

CI validates compilation, the Windows x64 binary, manifest metadata, and icon presence. A live Minecraft/LeviLamina test is still required to measure actual FPS and frame-time changes.
