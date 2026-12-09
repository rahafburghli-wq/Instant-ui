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

GitHub Actions builds sodium-plus-1.5.2-arm64-v8a.levipack for ARM64 and Bedrock 1.26.66. The device scan selects Maximum FPS, Balanced or Conservative based on reported memory and cores. Manual settings remain editable and override subsequent scans until reset.

The FrameGen tab is the default Sodium+ settings tab. In 2× mode it submits one blended intermediate frame between each pair of native game frames after the first frame seeds history. There is no 60 FPS threshold, source-FPS cap or intentional sleep in the game loop. Android presentation timestamps are used when EGL exposes the extension; otherwise both submissions are issued immediately. The interpolation is a simple temporal cross-fade and can show ghosting; it is not optical-flow motion compensation. The HUD shows native game FPS separately from the measured EGL swap-submission rate. The operating system/display may still drop submissions that exceed its scanout cadence. The standalone FrameGen 1.3.0 LeviPack should be disabled/removed because this merged build replaces it and does not include its always-visible floating Java menu.

The redundant GL state caches are experimental and only enabled if their complete EGL/GL hook sets install. Sodium+ uses the program/texture bind caches when supported, Android render-thread PerformanceHintManager feedback when available, and adaptive memory/stutter-driven terrain LOD. Buffer, vertex-array and framebuffer hooks are omitted from the low-overhead preset. The RAM guard reduces terrain detail during memory pressure; it does not claim to free Minecraft's allocations or lock CPU frequencies. The entity/block-entity render-distance tab has been removed. VSync-off mode can increase heat and battery use.

This is a native Bedrock optimization layer inspired by Sodium, not the Java Edition Sodium renderer port. Targeted to Bedrock 1.26.66 on Android ARM64. It does not overclock hardware, alter thermal limits, or replace Bedrock's chunk renderer.
