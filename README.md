# Instant UI + Sodium+

[![CodSpeed](https://img.shields.io/endpoint?url=https://codspeed.io/badge.json)](https://app.codspeed.io/rahafburghli-wq/Instant-ui?utm_source=badge)

Two separate components for Minecraft Bedrock 1.26.70 and 1.26.71 on LeviLauncher Android:

- **Instant UI** — resource pack that sets supported UI screen/container transition times and loading-bar animation timing to zero.
- **Sodium+ v1** — native performance mod with device-aware profiles, editable manual settings, and lower-overhead graphics-state caches.

## Instant UI

Build and test with Python 3.10+:

    python -m unittest discover -s tests -v
    python tools/build_pack.py

This changes UI animation timing only. It does not shorten world loading, network delays, server responses, resource downloads or Minecraft initialization.

## Sodium+ v1

- **Android ARM64:** LeviLauncher native preloader for Bedrock 1.26.70 and 1.26.71 (`1.26.7*` manifest prefix), packaged as a `.levipack`; LeviMC also receives a matching `.mcmod` catalog package. The package now carries editable `config/config.json` and `config/config.schema.json` files.
- **Windows x64:** LeviLamina 26.60.x / Minecraft client 1.26.60.5, packaged as a ZIP with its own `icon.png`, manifest icon entry, editable `config/config.toml`, and its schema.
- Android avoids per-texture-bind epoch checks on the steady-state GL path; texture-cache invalidation is paid on the rarer cleanup path. The optional FPS overlay callback is also bypassed when the overlay is off.
- Windows includes a RenderDragon frame-pacing hook in addition to DXGI/VSync handling. It removes the engine's software frame cap when that cap is the limiting factor; it does not reduce GPU rendering workload and is not guaranteed to increase FPS in GPU-bound worlds.
- The Windows FPS/frame-time overlay reports whether RenderDragon's cap was removed; diagnostic state-call counters are opt-in and off by default.
- GL resource deletion now invalidates only the matching resource cache category; texture deletion preserves already-known texture-unit metadata instead of forcing a full cache reset.

### Rendering scope

The Catalyst-inspired development branch is still being built and tested separately. The current test branch targets the FPS limiter and editable config workflow first; the other renderer-heavy Catalyst options are not claimed as implemented yet.

Sodium+ v1 contains **no entity frustum culling**, **no chunk-material cache**, and **no chunk-renderer hooks**. Normal entity, block-entity and chunk rendering remain on Bedrock's original paths. The graphics optimizations only skip redundant graphics-state setup calls.

### Performance expectations

The Android v1.0.1 hot-path fix removes a per-bind epoch check from the frequently called texture-binding hook and keeps fixed-size invalidation on the rarer texture-deletion path. This change does not overclock the phone, bypass thermal limits, or guarantee a particular FPS uplift. Apps such as YouTube can compete with Minecraft for system memory, CPU scheduling and GPU/video resources, so an in-game comparison needs to use the same background-app state.

### Benchmarks

The Android GL hook detours (the state-call caches) have CPU benchmarks that run on Linux with a fake GL driver, so the overhead of each hook can be tracked on every pull request with [CodSpeed](https://app.codspeed.io/rahafburghli-wq/Instant-ui):

    cmake -S native-mods/bedrock-sodium/benchmarks -B build/bench -DCODSPEED_MODE=simulation
    cmake --build build/bench --target bench_gl_hooks --parallel
    ./build/bench/bench_gl_hooks

See `native-mods/bedrock-sodium/README.md` for what they measure.

GitHub Actions compilation and package checks confirm that the modules build and package correctly. Android testing on Bedrock 1.26.70 and 1.26.71 is still required; Windows is rebuilt for its existing LeviLamina 26.60.x target without new renderer optimizations.
