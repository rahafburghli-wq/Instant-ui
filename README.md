# Instant UI + Sodium+

Two separate components for Minecraft Bedrock 1.26.70 on LeviLauncher Android:

- Instant UI — resource pack that sets supported UI screen/container transition times and loading-bar animation timing to zero.
- Sodium+ — native ARM64 LeviPack with device profiling, maximum-FPS presentation mode, redundant program/texture/array-buffer/vertex-array/framebuffer binding caches and editable manual controls.

## Instant UI

Build and test with Python 3.10+:

    python -m unittest discover -s tests -v
    python tools/build_pack.py

This changes UI animation timing only. It does not shorten world loading, network delays, server responses, resource downloads or Minecraft initialization.

## Sodium+

Source: native-mods/bedrock-sodium/

GitHub Actions builds sodium-plus-2.1.0-arm64-v8a.levipack for ARM64 and Bedrock 1.26.70. The device scan selects Maximum FPS, Balanced or Conservative based on reported memory and cores. Manual settings remain editable and override subsequent scans until reset.

This v2 release restores the Sodium+ 1.3.1 code snapshot from immediately before entity and block-entity render-distance controls were added. It does not include the later FrameGen, terrain LOD/fog, RAM/stutter guard or Android performance-hint experiments.

The redundant GL state caches are experimental and only enabled if their complete EGL/GL hook sets install. Compare frame-time and watch for texture/rendering glitches. VSync-off mode can increase heat and battery use.

This is a native Bedrock optimization layer inspired by Sodium, not the Java Edition Sodium renderer port. It does not overclock hardware, alter thermal limits, or replace Bedrock's chunk renderer.


## Sodium+ 2.1.0 graphics / HUD safety

The FPS HUD now starts off, has a configurable 250–2000 ms refresh interval, and its GL counters are optional. The graphics master switch controls redundant GL state-call culling only; it does not cull entities or block entities. When an `mods/arke` directory is detected, Sodium+ automatically keeps its GL state caches disabled.

Sodium+ has two separate LeviLauncher native-preloader builds: Android ARM64 (`.levipack`) using EGL/OpenGL ES, and Windows GDK x64 (`.mcmod`) using Direct3D 12. They are separate platform implementations and neither declares a LeviLamina dependency. The LeviMC catalog metadata in `lip.toml` exposes `android-arm64` and `win-x64` client variants with dedicated package archives. A versioned catalog release is produced by `.github/workflows/publish-sodium-plus-levimc.yml`.
