# Instant UI + Sodium+

[![CodSpeed](https://img.shields.io/endpoint?url=https://codspeed.io/badge.json)](https://app.codspeed.io/rahafburghli-wq/Instant-ui?utm_source=badge)

Two separate components for Minecraft Bedrock 1.26.70 on LeviLauncher Android:

- **Instant UI** — resource pack that sets supported UI screen/container transition times and loading-bar animation timing to zero.
- **Sodium+ 3.0.0** — native performance mod with device-aware profiles, editable manual settings, and lower-overhead graphics-state caches.

## Instant UI

Build and test with Python 3.10+:

    python -m unittest discover -s tests -v
    python tools/build_pack.py

This changes UI animation timing only. It does not shorten world loading, network delays, server responses, resource downloads or Minecraft initialization.

## Sodium+ 3.0.0

- **Android ARM64:** LeviLauncher native preloader, Bedrock 1.26.70, packaged as a `.levipack`.
- **Windows x64:** LeviLamina 26.60.x / Minecraft client 1.26.60.5, packaged as a ZIP.
- Android uses EGL/OpenGL ES cache fast paths and device-aware profiles.
- Windows uses a per-command-list D3D12 state cache with an owner-thread fast path and a safe cross-thread fallback.
- Optional FPS overlays and their atomic statistics counters are off by default.
- GL resource deletion now invalidates only the matching resource cache category; texture deletion preserves already-known texture-unit metadata instead of forcing a full cache reset.

### Rendering scope

Sodium+ 3.0.0 contains **no entity frustum culling**, **no chunk-material cache**, and **no chunk-renderer hooks**. Normal entity, block-entity and chunk rendering remain on Bedrock's original paths. The graphics optimizations only skip redundant graphics-state setup calls.

### Performance expectations

The 3.0.0 changes reduce the CPU overhead inside Sodium+'s own hooks. They do not overclock the phone, bypass thermal limits, or create extra GPU capacity. Apps such as YouTube can compete with Minecraft for system memory, CPU scheduling and GPU/video resources, so an in-game comparison needs to use the same background-app state.

### Benchmarks

The Android GL hook detours (the state-call caches) have CPU benchmarks that run on Linux with a fake GL driver, so the overhead of each hook can be tracked on every pull request with [CodSpeed](https://app.codspeed.io/rahafburghli-wq/Instant-ui):

    cmake -S native-mods/bedrock-sodium/benchmarks -B build/bench -DCODSPEED_MODE=simulation
    cmake --build build/bench --target bench_gl_hooks --parallel
    ./build/bench/bench_gl_hooks

See `native-mods/bedrock-sodium/README.md` for what they measure.

GitHub Actions compilation and package checks confirm that the modules build and package correctly. They do not substitute for FPS and frame-time testing on real Android and Windows devices.
