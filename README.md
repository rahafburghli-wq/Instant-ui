# Instant UI + Sodium+

Two separate components for Minecraft Bedrock 1.26.70 on LeviLauncher Android:

- **Instant UI** — resource pack that sets supported UI screen/container transition times and loading-bar animation timing to zero.
- **Sodium+ 2.1.9** — native performance mod with device-aware profiles, editable manual settings, and redundant graphics-state caches.

## Instant UI

Build and test with Python 3.10+:

    python -m unittest discover -s tests -v
    python tools/build_pack.py

This changes UI animation timing only. It does not shorten world loading, network delays, server responses, resource downloads or Minecraft initialization.

## Sodium+ 2.1.9

- **Android ARM64:** LeviLauncher native preloader, Bedrock 1.26.70, packaged as a `.levipack`.
- **Windows x64:** LeviLamina 26.60.x / Minecraft client 1.26.60.5, packaged as a ZIP.
- Android uses EGL/OpenGL ES state caches and device-aware profiles.
- Windows uses D3D12 command-list state caching and a hardware profile.
- Manual settings remain available; optional FPS overlays are off by default.

### Rendering scope

This rollback removes entity frustum culling and the chunk-material/chunk-render cache experiments completely. Sodium+ does **not** hook entity rendering or chunk rendering. The game's normal entity, block-entity and chunk-rendering paths are left intact. The remaining GL/D3D12 optimizations only skip redundant graphics-state setup calls.

CI verifies native builds and package layouts. It does not prove a specific real-device FPS increase; actual performance must be measured in-game.
