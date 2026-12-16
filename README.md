# Instant UI + Sodium+

[![CodSpeed](https://img.shields.io/endpoint?url=https://codspeed.io/badge.json)](https://app.codspeed.io/rahafburghli-wq/Instant-ui?utm_source=badge)

Two separate components for Minecraft Bedrock 1.26.70 on LeviLauncher Android:

- **Instant UI** — resource pack that sets supported UI screen/container transition times and loading-bar animation timing to zero.
- **Sodium+ 3.1.3** — native performance mod with device-aware profiles, editable manual settings, and lower-overhead graphics-state caches.

## Instant UI

Build and test with Python 3.10+:

    python -m unittest discover -s tests -v
    python tools/build_pack.py

This changes UI animation timing only. It does not shorten world loading, network delays, server responses, resource downloads or Minecraft initialization.

## Sodium+ 3.1.3

- **Android ARM64:** LeviLauncher native preloader for Bedrock 1.26.70, packaged as a `.levipack`; LeviMC also receives a matching `.mcmod` catalog package.
- **Windows x64:** LeviLamina 26.60.x / Minecraft client 1.26.60.5, packaged as a ZIP with its own `icon.png` and manifest icon entry.
- Android keeps its EGL/OpenGL ES cache fast paths and device-aware profiles.
- Windows arms D3D12/DXGI hooks synchronously during `load()` and uses a lower-overhead per-command-list D3D12 state cache with a safe cross-thread fallback.
- The Windows FPS/frame-time overlay remains available for verification; diagnostic state-call counters are opt-in and off by default.
- GL resource deletion now invalidates only the matching resource cache category; texture deletion preserves already-known texture-unit metadata instead of forcing a full cache reset.

### Rendering scope

Sodium+ 3.1.3 contains **no entity frustum culling**, **no chunk-material cache**, and **no chunk-renderer hooks**. Normal entity, block-entity and chunk rendering remain on Bedrock's original paths. The graphics optimizations only skip redundant graphics-state setup calls.

### Performance expectations

The 3.1.3 Windows changes remove an asynchronous startup race and reduce Sodium+'s per-state-call overhead. They do not overclock the phone, bypass thermal limits, or create extra GPU capacity. Apps such as YouTube can compete with Minecraft for system memory, CPU scheduling and GPU/video resources, so an in-game comparison needs to use the same background-app state.

### Benchmarks

The Android GL hook detours (the state-call caches) have CPU benchmarks that run on Linux with a fake GL driver, so the overhead of each hook can be tracked on every pull request with [CodSpeed](https://app.codspeed.io/rahafburghli-wq/Instant-ui):

    cmake -S native-mods/bedrock-sodium/benchmarks -B build/bench -DCODSPEED_MODE=simulation
    cmake --build build/bench --target bench_gl_hooks --parallel
    ./build/bench/bench_gl_hooks

See `native-mods/bedrock-sodium/README.md` for what they measure.

GitHub Actions compilation and package checks confirm that the modules build and package correctly. They do not substitute for FPS and frame-time testing on real Android and Windows devices.
