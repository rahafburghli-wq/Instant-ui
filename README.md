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

GitHub Actions builds sodium-plus-1.3.5-arm64-v8a.levipack for ARM64 and Bedrock 1.26.70. The device scan selects Maximum FPS, Balanced or Conservative based on reported memory and cores. Manual settings remain editable and override subsequent scans until reset.

The redundant GL state caches are experimental and only enabled if their complete EGL/GL hook sets install. Sodium+ also exposes independent 1–92 chunk camera-distance limits for entities and block entities when the matching Bedrock renderer hooks install; these limits do not change loaded terrain or server simulation distance. Compare frame-time and watch for texture/rendering glitches. VSync-off mode can increase heat and battery use.

This is a native Bedrock optimization layer inspired by Sodium, not the Java Edition Sodium renderer port. For Bedrock 1.26.70 on Android, use a LeviLauncher build with the 1.26.70 runtime-library handling. It does not overclock hardware, alter thermal limits, or replace Bedrock's chunk renderer.
