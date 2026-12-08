# Bedrock Sodium (ARM64 LeviPack)

A native Android/LeviLauncher performance mod that complements the Instant UI resource pack.

This is a Sodium-inspired Bedrock optimization layer, not a byte-for-byte port of Java Edition Sodium. Java Sodium relies on Java/Fabric and Minecraft Java renderer internals; this project uses LeviLauncher's native C++ preloader and stable EGL/OpenGL ES entry points instead.

## Included

- FPS and frame-time overlay using the game's EGL presentation calls.
- Optional VSync disable, off by default. This can remove a synchronization cap, but may increase battery use, heat and frame-time variance.
- Experimental redundant glUseProgram cache, off by default. It only activates when all context/program invalidation hooks install successfully. Context changes, context destruction, program deletion and program linking invalidate the cache.

## Intentionally not included

- No fixed game-memory offsets or speculative actor culling.
- No patches to server packets, player movement, controls or world data.
- No blanket block/entity render suppression.
- No claim of guaranteed FPS gains. The GL call cache is experimental and should be benchmarked on the target device before enabling it.

The resource pack and native mod do different jobs:

| File | Purpose |
| --- | --- |
| InstantUI-Bedrock-1.26.66.mcpack | Removes supported UI transition animations |
| bedrock-sodium-1.0.0-arm64-v8a.levipack | Adds native EGL/GLES performance options and an FPS/frame-time HUD |

## Target

- Minecraft Bedrock: 1.26.66
- Android ABI: arm64-v8a
- LeviLauncher Android native preloader
- Android API 28 build target
- Android NDK 28.2.13676358 (r28c)

## Build

The GitHub Actions workflow .github/workflows/build-bedrock-sodium.yml builds an ARM64 LeviPack and uploads it as an artifact.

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

The output is build-arm64/bedrock-sodium-1.0.0-arm64-v8a.levipack.

## Install with Instant UI

1. Import and enable bedrock-sodium-1.0.0-arm64-v8a.levipack in LeviLauncher.
2. Enable the Bedrock Sodium module in the Mod Menu.
3. Leave Disable VSync and Skip redundant GL program binds off for the first test.
4. Import and activate InstantUI-Bedrock-1.26.66.mcpack as a Global Resource.
5. Test the FPS/frame-time overlay in the same world/server before changing one rendering option at a time.

The first test should establish a baseline. The overlay measures presented frames; it does not prove that the mod itself increased FPS. In-game verification is still required on the target phone.
