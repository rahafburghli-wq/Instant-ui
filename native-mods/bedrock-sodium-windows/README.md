# Sodium+ 2.1.0 — Windows GDK x64

Separate Windows x64 native mod package for LeviLauncher GDK instances. This is not the Android ARM64 \`.levipack\`.

## Platform package

- Minecraft Bedrock GDK x64 through LeviLauncher.
- Loader manifest type: \`preload-native\`.
- Package: \`sodium-plus-2.1.0-windows-x64.mcmod\`.
- Import into LeviLauncher → Manage Mods for the selected GDK instance, enable Sodium+, then restart Minecraft.

## HUD / UI rendering-state optimization

The **Optimize HUD / UI state calls** option uses shared D3D12 command-list state caches. It can reduce repeated graphics-state setup while Minecraft records HUD and menu commands, as well as during world rendering.

When the cache is enabled, Sodium+ skips repeated identical calls for:

- Pipeline state objects and graphics root signatures.
- Primitive topology.
- Viewports and scissor rectangles.
- Blend factor and stencil reference.
- Descriptor heaps.

The caches are tracked per D3D12 command list and invalidated on command-list reset/clear and when the setting changes. They do not replace Bedrock's renderer and do not remove vanilla HUD widgets, skip HUD draw calls, or change the HUD redraw rate. Any frame-rate improvement depends on how often Bedrock repeats these state calls on that device.

## Automatic profile and compatibility

On startup, the Windows build reads total physical RAM and logical processor count:

- **Maximum FPS:** at least 5 GiB RAM and 8 logical processors. Enables supported D3D12 state caches and disables VSync unless manually overridden.
- **Balanced:** at least 4 GiB RAM and 6 logical processors. Enables supported D3D12 state caches and preserves VSync unless manually overridden.
- **Conservative / unknown:** leaves the state caches off.

This is a basic Windows hardware tier, not the Android model/SoC scanner. It does not benchmark the GPU.

If an Arke folder is detected beside Sodium+ in the instance \`mods\` directory, D3D12 state-call caches are forced off to reduce renderer-hook conflicts. This is a compatibility mitigation, not a guarantee against every Arke issue.

## Monitoring HUD

- Optional FPS and frame-time overlay; off by default.
- Adjustable update interval from 250 to 2000 ms.
- Optional D3D12 skipped-call counters; off by default.
- The overlay is a click-through desktop layer and may not appear in every exclusive-fullscreen or composition mode.

This performance overlay is separate from Minecraft's built-in HUD and does not optimize the overlay itself.

## Configuration

After first launch, Sodium+ creates \`config.ini\` beside \`sodium-plus.dll\`. Close Minecraft before editing:

\`\`\`ini
auto_optimize=1
hud_ui_manual_override=0
optimize_hud_ui_state_calls=1
vsync_manual_override=0
disable_vsync=0
hud_enabled=0
hud_show_state_stats=0
hud_refresh_ms=500
\`\`\`

- Set \`auto_optimize=0\` to turn off hardware-tier selection.
- To manually control state caching, set \`hud_ui_manual_override=1\` and \`optimize_hud_ui_state_calls=1\` or \`0\`.
- To manually control VSync, set \`vsync_manual_override=1\` and \`disable_vsync=1\` or \`0\`.
- Set \`hud_enabled=1\` to show FPS/frame time.
- Set \`hud_show_state_stats=1\` to include cumulative skipped D3D12 call counts.
- \`hud_refresh_ms\` is clamped to 250–2000 ms.

The settings are re-read while Minecraft is running, approximately once per second. \`SodiumPlus.log\` records the detected profile, Arke status and installed hooks.

## Feature parity and limits

The Android build uses EGL/OpenGL ES hooks: program binds, active-texture/texture binds, array-buffer binds, vertex-array binds and read/draw framebuffer binds. It also has an Android manufacturer/model/SoC/RAM/CPU profile and LeviLauncher in-game settings.

The Windows build uses D3D12 command-list state hooks listed above and a Windows RAM/processor tier. The implementations are platform-specific equivalents, not identical APIs. Windows options are edited in \`config.ini\`, not through Android's Mod Menu UI.

Neither platform currently implements entity or block-entity visibility culling, selective HUD-widget culling, or reduced vanilla HUD redraw frequency. The HUD/UI feature is graphics-state setup optimization only.

## Build and verification

CMake + Visual Studio x64 + MinHook v1.3.4:

\`\`\`powershell
cmake -S . -B build -A x64
cmake --build build --config Release
cmake --build build --config Release --target mcmod_package
\`\`\`

GitHub Actions verifies that the DLL is PE x64 and that the \`.mcmod\` archive contains the matching manifest and DLL. CI compilation and package checks do not replace testing inside a live Minecraft GDK instance.
