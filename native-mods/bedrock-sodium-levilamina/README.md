# Sodium+ 3.0.0 — Windows LeviLamina client

Windows x64 client mod for LeviLamina 26.60.x, targeting Minecraft client 1.26.60.5. This is separate from the Android LeviLauncher Preloader package.

## Included
- D3D12 command-list state caching for repeated pipeline, root-signature, topology, viewport, scissor, blend, stencil and descriptor-heap calls.
- Automatic Windows performance profile based on physical RAM and logical processor count.
- Optional VSync change for the Maximum FPS profile unless manually overridden.
- Optional click-through FPS/frame-time overlay, disabled by default.
- Optional redundant D3D12 state-call counters; counting is disabled unless the HUD and its statistics option are visible.
- Arke detection disables state caching as a compatibility precaution.

## 3.0.0 command-list fast path

- Repeated state calls on a command list recorded by its owning thread use a thread-local weak reference and direct per-list state access, avoiding the global command-list map lookup and lock on the common path.
- If the same command list is accessed from another thread, Sodium+ permanently switches that entry to a per-list shared-mutex path for safe state access.
- The TLS pointer is generation-invalidated when the command-state map is cleared.
- The D3D12 Reset detour preserves and returns the original HRESULT.
- Skip counters perform atomic increments only while the optional HUD statistics display is enabled.

These are mod-overhead reductions, not a guarantee of an FPS uplift. The game still competes with other running apps for GPU, memory and CPU resources.

## Explicitly excluded
- No entity frustum culling or entity-render skipping.
- No chunk-material cache, chunk-render cache, or chunk-renderer hooks.
- No changes to Bedrock's normal entity, block-entity, or chunk rendering paths.

The D3D12 state cache only skips redundant graphics-state setup calls. It does not skip entity draws, block draws, or chunk rendering.

## Configuration
The mod creates `config.ini` in its LeviLamina mod config directory and rereads it approximately once per second:

```ini
auto_optimize=1
hud_ui_manual_override=0
optimize_hud_ui_state_calls=1
vsync_manual_override=0
disable_vsync=0
hud_enabled=0
hud_show_state_stats=0
hud_refresh_ms=500
```

- Set `auto_optimize=0` to disable automatic hardware tier selection.
- For manual state caching, set `hud_ui_manual_override=1` and `optimize_hud_ui_state_calls=1` or `0`.
- For manual VSync control, set `vsync_manual_override=1` and `disable_vsync=1` or `0`.
- Set `hud_enabled=1` to show FPS/frame time.
- Set `hud_show_state_stats=1` to show skipped D3D12 call counts.
- `hud_refresh_ms` is clamped to 250–2000 ms.

CI validates compilation and package layout. A live test in Minecraft with LeviLamina is still required to measure actual FPS behavior.


Android-only change in Sodium+ 3.0.0: GL object-deletion invalidation is isolated by resource category, leaving unrelated Android caches hot. The Windows D3D12 code path is unchanged in this patch release.
