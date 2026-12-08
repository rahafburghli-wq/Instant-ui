# Sodium+ (ARM64 LeviPack)

A native Android/LeviLauncher performance mod with automatic device profiling and editable manual settings.

Sodium+ is a Sodium-inspired Bedrock optimization layer, not a byte-for-byte port of Java Edition Sodium. Java Sodium relies on Java/Fabric and Minecraft Java renderer internals; this project uses LeviLauncher's native C++ preloader and stable EGL/OpenGL ES entry points instead.

## Automatic device optimization

When enabled, Sodium+ scans Android system properties for the phone manufacturer/model and SoC, reads total RAM and online CPU core count, then selects a conservative, balanced or high-performance profile.

- **Conservative / unknown:** keeps experimental GL caching off and preserves normal VSync pacing.
- **Balanced:** enables the redundant GL program-bind cache only when every required hook has installed successfully.
- **High performance:** applies the balanced profile and disables VSync to prioritize uncapped FPS. This can increase battery use and heat.

Manual settings are always available. Changing VSync or GL program caching marks that setting as a manual override; automatic scans leave it alone until **Reset manual overrides** is pressed. The FPS HUD can also be edited independently.

The package matches Bedrock version strings beginning with 1.26.66 (including full build strings such as 1.26.66.0). It intentionally does not match later patch releases. The profile is based on reported hardware capability, not a per-device benchmark. It cannot safely change Bedrock's internal render distance, chunk renderer, entity culling, thermal limits or Android CPU governor.

## Included

- Android device scan: manufacturer, model, SoC/board, total RAM and CPU core count.
- Automatic performance profile with per-setting manual overrides.
- FPS and frame-time overlay using the game's EGL presentation calls.
- Optional VSync disable, off for conservative and balanced profiles.
- Experimental redundant glUseProgram cache, enabled automatically only for balanced/high profiles when all context/program invalidation hooks install successfully; can be manually overridden.
- Custom Sodium+ logo with the plus mark in the upper-right.

## Safety and limitations

- No fixed game-memory offsets or speculative actor culling.
- No patches to server packets, player movement, controls or world data.
- No blanket block/entity render suppression.
- No guaranteed FPS improvement. The GL call cache is experimental and should be benchmarked on the target device before keeping it enabled.
- VSync disable can increase power use, heat and frame-time variance.

## Target

- Minecraft Bedrock: 1.26.66
- Android ABI: arm64-v8a
- LeviLauncher Android native preloader
- Android API 28 build target
- Android NDK 28.2.13676358 (r28c)

## Build

The GitHub Actions workflow at .github/workflows/build-bedrock-sodium.yml builds an ARM64 LeviPack and uploads it as an artifact.

For a local build with the Android NDK, CMake 3.22+ and Ninja:

```bash
git clone https://github.com/LiteLDev/preloader-android.git third_party/preloader
cmake -S . -B build-arm64 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 \
  -DPRELOADER_ANDROID_ROOT="$PWD/third_party/preloader"
cmake --build build-arm64 --target levi_package --parallel
```

The output is build-arm64/sodium-plus-1.1.1-arm64-v8a.levipack.

## Install

1. Import sodium-plus-1.1.1-arm64-v8a.levipack in LeviLauncher.
2. Enable the Sodium+ module in LeviLauncher's Mod Menu.
3. Keep the FPS/frame-time HUD enabled for the first benchmark.
4. Check the detected model, SoC, RAM and CPU profile under Automatic optimization.
5. Test the auto profile in the same world/server; if rendering glitches appear, disable the GL program-bind cache.
6. Import and activate InstantUI-Bedrock-1.26.66.mcpack as a Global Resource if you also want the Instant UI transition changes.

The overlay measures presented frames; it does not prove that the mod itself increased FPS. In-game verification is still required on the target phone.
