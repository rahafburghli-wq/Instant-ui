# Sodium+ 2.1.0 — Windows GDK x64 port

This is a separate Windows x64 native build for LeviLauncher GDK instances. It is not the Android `.levipack` and does not reuse Android EGL/OpenGL ES code.

## Loader and installation

- Platform: Windows x64 / Minecraft Bedrock GDK through LeviLauncher.
- Loader: LeviLauncher built-in `preload-native` DLL loader.
- Package: `sodium-plus-2.1.0-windows-x64.mcmod`.
- Import the `.mcmod` in LeviLauncher → Manage Mods for the selected GDK instance, enable Sodium+, then restart the game.
- Keep this package separate from the Android ARM64 package.

## Windows-specific features

- **HUD/UI state optimization:** on by default through shared D3D12 state-call caching. It skips repeated `SetPipelineState` and `SetGraphicsRootSignature` calls on tracked command lists. This can reduce state-setup overhead in HUD/menu passes when those passes repeat the same states, as well as in world rendering.
- Optional FPS and frame-time HUD, implemented as a click-through Windows overlay. It is off by default. Some exclusive-fullscreen/window-composition modes may prevent an external overlay from appearing.
- HUD refresh interval configurable from 250 to 2000 ms.
- Optional VSync disabling through DXGI `Present` / `Present1` interception. It is off by default; the game/display's normal sync interval is preserved.
- If an `Arke` folder is detected beside Sodium+ in the instance's `mods` directory, D3D12 state-call suppression is automatically disabled to reduce renderer-hook conflicts.

**Scope and limits:** this is shared graphics-state optimization, not a HUD-only renderer hook. It does not skip HUD widgets, lower the game's HUD redraw frequency, or hide off-screen entities / block entities. True widget/draw-call culling requires a verified Bedrock UI/render-list hook, which this port does not implement. The optimization only skips redundant state-setting calls; FPS gains depend on the game's actual command stream.

## Configuration

After the first launch, Sodium+ creates `config.ini` beside `sodium-plus.dll`. Close Minecraft before editing it:

```ini
optimize_hud_ui_state_calls=1
disable_vsync=0
hud_enabled=0
hud_refresh_ms=500
```

Set `optimize_hud_ui_state_calls` to `1` to enable shared D3D12 state caching, or `0` to disable it. It defaults to `1`. Older config files using `skip_redundant_pipeline_state` and `skip_redundant_root_signature` remain supported when the new setting is absent. `hud_refresh_ms` is clamped to 250–2000. The configuration is re-read while the game is running, approximately once per second.

`SodiumPlus.log` is written beside the DLL. If graphics or menu issues appear, set `optimize_hud_ui_state_calls=0` and relaunch. With Arke present, state-call suppression is disabled automatically regardless of the config value.

## Build and verification

The project uses CMake, Visual Studio x64, and MinHook v1.3.4 (fetched at configure time):

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
cmake --build build --config Release --target mcmod_package
```

GitHub Actions verifies the PE architecture, package archive, manifest, and DLL entry. A successful CI build does not replace testing in a real GDK game instance. This port is not considered runtime-verified until it has been tested in Minecraft GDK.
