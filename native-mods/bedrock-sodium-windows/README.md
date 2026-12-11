# Sodium+ 2.1.0 — Windows GDK x64 port

This is a separate Windows x64 native build for LeviLauncher GDK instances. It is not the Android .levipack and does not reuse Android EGL/OpenGL ES code.

## Loader and installation

- Platform: Windows x64 / Minecraft Bedrock GDK through LeviLauncher.
- Loader: LeviLauncher built-in preload-native DLL loader.
- Package: sodium-plus-2.1.0-windows-x64.mcmod.
- Import the .mcmod in LeviLauncher → Manage Mods for the selected GDK instance, enable Sodium+, then restart the game.

Keep this package separate from the Android ARM64 package.

## Windows-specific features

- Optional VSync override through DXGI Present and Present1 interception.
- Optional FPS/frame-time HUD using a small click-through Windows overlay. It is disabled by default.
- Adjustable HUD update interval (250–2000 ms).
- Experimental duplicate D3D12 pipeline-state and graphics-root-signature call suppression. It skips an identical state call on the same command list and resets its cache on command-list Reset and ClearState.
- If an arke folder is detected beside Sodium+ in the instance mods directory, D3D12 state-call suppression is automatically disabled to reduce renderer-hook conflicts.

The D3D12 state-call setting is not entity or block-entity visibility culling. This build does not claim to hide off-screen entities or blocks. Visibility culling requires a verified Bedrock visibility-list hook; generic draw-call suppression would be unsafe.

## Configuration

On first launch the mod creates config.ini next to sodium-plus.dll:

    vsync=1
    skip_redundant_pipeline_state=1
    skip_redundant_root_signature=1
    hud_enabled=0
    hud_refresh_ms=500

Edit the values while Minecraft is closed, then relaunch. Settings are also re-read periodically while the game is running. A value of 1 means enabled and 0 means disabled. The HUD is disabled by default. VSync remains enabled by default to avoid forcing tearing on every display.

## Logs and safety

SodiumPlus.log is written next to the DLL. If visual issues appear, set both skip_redundant values to 0 and relaunch. For shader or renderer-mod conflicts, test with Arke and other graphics hooks disabled.

## Build

This folder builds with CMake, Visual Studio x64, and MinHook v1.3.4 (fetched at configure time):

    cmake -S . -B build -A x64
    cmake --build build --config Release
    cmake --build build --config Release --target mcmod_package

GitHub Actions runs the same Windows x64 build and uploads the .mcmod artifact. CI compilation and package checks do not replace testing on a real GDK game instance.
