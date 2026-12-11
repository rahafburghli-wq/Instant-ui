# Sodium+ 2.1.6 — Windows LeviLamina client

Windows x64 client mod for LeviLamina 26.60.x, targeting Minecraft client 1.26.60.5. This is separate from the Android LeviLauncher Preloader and Windows LeviLauncher native-preloader builds. It is not a Bedrock 1.26.70 LeviLamina build.

## Features
- D3D12 command-list state caching for repeated pipeline, root-signature, topology, viewport, scissor, blend, stencil and descriptor-heap calls.
- Entity frustum culling is opt-in and off by default for maximum FPS; enable it only if it improves frame time in your world, then restart Minecraft so its hooks can be installed. When enabled, it hooks `LevelRendererCamera::render` and checks `getCameraType()` so only the Player-camera pass can skip actors. It uses each actor renderer's bounds and the active player camera's sphere culler; shadow-camera passes are excluded, and entity simulation is never skipped. The config setting is independent of hook readiness. When the FPS HUD's state-statistics option is enabled, it also displays the total number of actor draw calls actually skipped.
- Automatic Windows profile based on physical RAM and logical processor count.
- Optional VSync change for the Maximum FPS profile unless manually overridden.
- Optional click-through FPS/frame-time overlay, disabled by default.
- Optional cumulative redundant D3D12 state-call counters; counting is disabled unless the HUD and its state-statistics option are both visible.
- Arke detection disables state caching as a compatibility precaution.

The HUD/UI option only caches redundant graphics-state setup. It does not cull vanilla HUD widgets or reduce vanilla HUD redraw frequency. Entity culling is frustum-only; wall/terrain occlusion culling and block-entity culling are not included.

## Configuration
The mod creates `config.ini` in its LeviLamina mod config directory and rereads it approximately once per second:

```ini
auto_optimize=1
hud_ui_manual_override=0
optimize_hud_ui_state_calls=1
vsync_manual_override=0
disable_vsync=0
entity_frustum_culling_opt_in=0
hud_enabled=0
hud_show_state_stats=0
hud_refresh_ms=500
```

- Set `auto_optimize=0` to disable automatic hardware tier selection.
- For manual state caching, set `hud_ui_manual_override=1` and `optimize_hud_ui_state_calls=1` or `0`.
- For manual VSync control, set `vsync_manual_override=1` and `disable_vsync=1` or `0`.
- Set `entity_frustum_culling_opt_in=1` to enable optional CPU-side entity AABB/frustum checks (off by default). Restart Minecraft after changing this option; actor-render hooks are not installed when it is off. The old `entity_frustum_culling` key is intentionally ignored so existing configurations do not re-enable the expensive checks after updating.
- Set `hud_enabled=1` to show FPS/frame time.
- Set `hud_show_state_stats=1` to show skipped D3D12 call counts.
- `hud_refresh_ms` is clamped to 250–2000 ms.
