# Sodium+ 2.1.0 — Windows GDK x64 port

This is a separate Windows x64 native build for LeviLauncher GDK instances. It is not the Android `.levipack` and does not reuse Android EGL/OpenGL ES code.

## Loader and installation

- Platform: Windows x64 / Minecraft Bedrock GDK through LeviLauncher.
- Loader: LeviLauncher built-in `preload-native` DLL loader.
- Package: `sodium-plus-2.1.0-windows-x64.mcmod`.
- Import the `.mcmod` in LeviLauncher → Manage Mods for the selected GDK instance, enable Sodium+, then restart the game.
- Keep this package separate from the Android ARM64 package.

## Windows-specific features

- Optional FPS and frame-time HUD, implemented as a click-through Windows overlay. It is off by default. Some exclusive-fullscreen/window-composition modes may prevent an external overlay from appearing.
- HUD refresh interval configurable from 250 to 2000 ms.
- Optional VSync disabling through DXGI `Present` / `Present1` interception. It is off by default; the game/display's normal sync interval is preserved.
- Experimental D3D12 graphics-state call culling: skips repeated `SetPipelineState` and `SetGraphicsRootSignature` calls on tracked command lists. It is off by default.
- If an `Arke` folder is detected beside Sodium+ in the instance's `mods` directory, D3D12 state-call suppression is disabled to reduce renderer-hook conflicts.

**This is not entity or block-entity visibility culling.** It does not hide off-screen entities or chunks. True visibility culling requires a verified Bedrock scene/visibility hook, which this Windows port does not implement.

## Configuration

After the first launch, Sodium+ creates `config.ini` beside `sodium-plus.dll`. Close Minecraft before editing it:

```ini
disable_vsync=0
skip_redundant_pipeline_state=0
skip_redundant_root_signature=0
hud_enabled=0
hud_refresh_ms=500
```

Set a value to `1` to enable a toggle and `0` to disable it. `hud_refresh_ms` is clamped to 250–2000. The configuration is re-read while the game is running, approximately once per second.

`SodiumPlus.log` is written beside the DLL. If a renderer issue appears, keep both `skip_redundant_*` settings at `0`. With Arke present, the state-call settings remain disabled automatically.

## Build and verification

The project uses CMake, Visual Studio x64, and MinHook v1.3.4 (fetched at configure time):

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
cmake --build build --config Release --target mcmod_package
```

GitHub Actions verifies the PE architecture, package archive, manifest, and DLL entry. A successful CI build does not replace testing in a real GDK game instance. This port is not considered runtime-verified until it has been tested in Minecraft GDK.
