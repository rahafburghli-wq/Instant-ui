# Instant UI + Sodium+

Two separate components for Minecraft Bedrock 1.26.66 on LeviLauncher Android:

- Instant UI — resource pack that sets supported UI screen/container transition times and loading-bar animation timing to zero.
- Sodium+ — native ARM64 LeviPack with device profiling, maximum-FPS presentation mode, low-overhead program/texture binding caches, native terrain controls and integrated FrameGen settings.

## Instant UI

Build and test with Python 3.10+:

    python -m unittest discover -s tests -v
    python tools/build_pack.py

This changes UI animation timing only. It does not shorten world loading, network delays, server responses, resource downloads or Minecraft initialization.

## Sodium+

Source: native-mods/bedrock-sodium/

GitHub Actions builds sodium-plus-1.5.1-arm64-v8a.levipack for ARM64 and Bedrock 1.26.66. The device scan selects Maximum FPS, Balanced or Conservative based on reported memory and cores. Manual settings remain editable and override subsequent scans until reset.

The FrameGen tab prioritizes native game FPS. It measures three initial native-FPS samples, never caps the game's render loop, and attempts a blended intermediate present only when source FPS is at or below half the selected 60/90/120 Hz target. If generation reduces native game FPS by more than 8% for two consecutive one-second windows, the extra GPU work is bypassed for 30 seconds before retrying. The interpolation is a simple temporal cross-fade and can show ghosting; it is not optical-flow motion compensation. The HUD keeps native game FPS separate from estimated presentation rate. The standalone FrameGen 1.3.0 LeviPack should be disabled/removed because this merged build replaces it and does not include its always-visible floating Java menu.

The redundant GL state caches are experimental and only enabled if their complete EGL/GL hook sets install. Sodium+ uses the program/texture bind caches when supported, Android render-thread PerformanceHintManager feedback when available, and adaptive memory/stutter-driven terrain LOD. Buffer, vertex-array and framebuffer hooks are omitted from the low-overhead preset. The RAM guard reduces terrain detail during memory pressure; it does not claim to free Minecraft's allocations or lock CPU frequencies. The entity/block-entity render-distance tab has been removed. VSync-off mode can increase heat and battery use.

This is a native Bedrock optimization layer inspired by Sodium, not the Java Edition Sodium renderer port. Targeted to Bedrock 1.26.66 on Android ARM64. It does not overclock hardware, alter thermal limits, or replace Bedrock's chunk renderer.
