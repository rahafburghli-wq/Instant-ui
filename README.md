# Instant UI + Sodium+

[![CodSpeed](https://img.shields.io/endpoint?url=https://codspeed.io/badge.json)](https://app.codspeed.io/rahafburghli-wq/Instant-ui?utm_source=badge)

Two separate components for Minecraft Bedrock 1.26.70 and 1.26.71 on LeviLauncher Android:

- **Instant UI** — resource pack that sets supported UI screen/container transition times and loading-bar animation timing to zero.
- **Sodium+ v5.0.0 candidate** — native performance mod with device-aware profiles, lower-overhead graphics-state caches, and build-verified native rendering options.

## Instant UI

Build and test with Python 3.10+:

    python -m unittest discover -s tests -v
    python tools/build_pack.py

This changes UI animation timing only. It does not shorten world loading, network delays, server responses, resource downloads or Minecraft initialization.

## Sodium+ v5.0.0 candidate

- **Android ARM64:** LeviLauncher native preloader for Bedrock 1.26.70 and 1.26.71 (`1.26.7*` manifest prefix), packaged as a `.levipack`; LeviMC also receives a matching `.mcmod` catalog package.
- **Windows x64:** LeviLamina 26.60.x / Minecraft client 1.26.60.5, packaged as a ZIP with its own `icon.png` and manifest icon entry.
- Android avoids per-texture-bind epoch checks on the steady-state GL path; texture-cache invalidation is paid on the rarer cleanup path. The optional FPS overlay callback is also bypassed when the overlay is off.
- **Gameplay resource churn:** small texture-deletion batches are replayed from a bounded journal by each renderer thread, so worker-thread cleanup invalidates only cached slots that contain deleted names. Unrelated terrain, item and UI bindings remain cached; large deletion batches and journal overruns use conservative invalidation.
- New CodSpeed workloads model repeated resource deletion during chunk/resource churn and held-item switching while terrain, lightmap and UI texture units remain stable.
- Windows is included in the v1 release and rebuilt with matching package metadata; its renderer implementation is unchanged in this update.
- The Windows FPS/frame-time overlay remains available for verification; diagnostic state-call counters are opt-in and off by default.
- GL resource deletion now invalidates only the matching resource cache category; texture deletion preserves already-known texture-unit metadata instead of forcing a full cache reset.

### Rendering scope

Sodium+ v1 contains **no entity frustum culling**, **no chunk-material cache**, and **no replacement chunk renderer**. Android also offers an exact-build-verified native chunk-selector optimization, beacon beam culling, and optional terrain-atlas downscaling. Entity and block-entity rendering remain on Bedrock's original paths.

### Performance expectations

The Android v1.0.1 hot-path fix removes a per-bind epoch check from the frequently called texture-binding hook. The v1.0.6 shared-context resource-churn fix replays small texture-deletion events on each renderer thread, preserving unaffected texture bindings after item/resource changes and chunk cleanup. These changes target extra renderer overhead; they do not shorten chunk generation or entity updates, overclock the phone, bypass thermal limits, or guarantee a particular FPS uplift. Apps such as YouTube can compete with Minecraft for system memory, CPU scheduling and GPU/video resources, so an in-game comparison needs to use the same background-app state.

### Benchmarks

The Android GL hook detours (the state-call caches) have CPU benchmarks that run on Linux with a fake GL driver, so the overhead of each hook can be tracked on every pull request with [CodSpeed](https://app.codspeed.io/rahafburghli-wq/Instant-ui):

    cmake -S native-mods/bedrock-sodium/benchmarks -B build/bench -DCODSPEED_MODE=simulation
    cmake --build build/bench --target bench_gl_hooks --parallel
    ./build/bench/bench_gl_hooks

See `native-mods/bedrock-sodium/README.md` for what they measure.

GitHub Actions compilation and package checks confirm that the modules build and package correctly. Android testing on Bedrock 1.26.70 and 1.26.71 is still required; Windows is rebuilt for its existing LeviLamina 26.60.x target without new renderer optimizations.
