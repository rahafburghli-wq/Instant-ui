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

Sodium+ now has separate loader-specific builds:

- **Android ARM64 / LeviLauncher Preloader:** `.levipack` and catalog package from Sodium+ 2.1.0, targeting Bedrock 1.26.70 and using EGL/OpenGL ES.
- **Windows GDK x64 / LeviLauncher Preloader:** legacy native `.mcmod` from Sodium+ 2.1.0, targeting Bedrock 1.26.70 and using Direct3D 12.
- **Windows x64 / LeviLamina client:** new native client mod under `native-mods/bedrock-sodium-levilamina/`, targeting LeviLamina 26.60.x and its Minecraft 1.26.60.5 client. This is a real `LL_REGISTER_MOD` module and uses LeviLamina's load/enable/disable lifecycle.

The Resource Hub metadata is versioned in `lip.toml`. The Windows listing now selects the LeviLamina client variant; the Android listing continues to use the existing Android ARM64 package. The Windows LeviLamina build and release are handled by `.github/workflows/build-sodium-plus-levilamina.yml`. CI success verifies compilation and package layout; in-game testing on a real LeviLamina instance is still needed.
