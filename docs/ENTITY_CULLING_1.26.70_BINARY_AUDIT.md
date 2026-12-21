# Android Bedrock 1.26.70 entity-culling binary audit

Date: 2026-12-21

This note records static analysis of the user-provided Android ARM64 library and RenderDragon asset archive. It is an investigation record, **not an enabled culling implementation**.

## Input verification

Archive: `70v2.zip`

Library entry: `70v2/libminecraftpe.so`

- Size: 343,574,896 bytes
- Format: ELF64, little-endian, AArch64 shared object
- Build string found in the binary: `1.26.70.03_RC2`
- GNU Build ID: `c49cfa3e05869104c8915406b8865945b9d9c8a7`

The Build ID matches `kSupportedBuildId` in `src/optimizer/NativeRenderOptimizations.cpp` on this branch. Therefore the existing exact-build native-renderer scanner targets this same engine build.

## What the symbols reveal

The binary is stripped. Normal dynamic-symbol lookup does not expose these names:

- `LevelRendererCamera::render`
- `LevelRendererCamera::getCameraType`
- `LevelRendererCamera::isAABBVisible`
- `ActorRenderDispatcher::render` (either overload)
- `Actor::getAABB`
- `ActorRenderer::getRenderBounds`

The RTTI-style class-name string `19LevelRendererCamera` is also absent. The old culling implementation's dlsym lookups therefore cannot be assumed to work on this binary, and its RTTI/vtable fallback must not be presumed valid.

## Camera function lead — not yet validated for hooking

Static disassembly produced a possible camera-render candidate at image-relative address `0xad546c0`. Its AArch64 entry saves `x0`, `x1`, `x2`, and `x3` in a way consistent with the historical `LevelRendererCamera::render(BaseActorRenderContext&, ViewRenderObject const&, IClientInstance&)` ABI. A possible data table at `0x13be66a0` has a function at slot 24 pointing to this address, which is consistent with the historical vtable-slot assumption.

A second candidate at `0xad785d8` returns the constant `3` and appears at slot 2 of that same table. It could be a camera-type method, but the class identity and meaning of enum value 3 have **not** been proved.

These are leads only. The data table has not been conclusively identified as the `LevelRendererCamera` vtable, nor has the runtime camera type been validated. Do not install a hook at either address yet.

## RenderDragon assets

Archive: `70.zip`

Relevant materials found:

- `HiZDownSample.material.bin`: a PostFX material with min/max downsample passes; its fragment shader samples four depth locations and combines their minimum/maximum values.
- `ChunkOccluder.material.bin` and `SimpleOccluder.material.bin`: depth-only opaque occluder materials.
- `Actor.material.bin` and `Entity.material.bin`: actor/entity drawing materials.

These resources confirm that the renderer contains hierarchical-depth/occluder-related rendering assets. They do **not** establish that entity draws are currently culled through this Hi-Z path. The archive contains no file named `HiZBuffer.material.bin`.

## Why culling is not enabled yet

The historical actor-level implementation relied on actor render dispatcher hooks plus actor AABB and camera visibility functions. This engine binary does not export those function names, and no validated replacements have yet been found.

The old implementation also performed an AABB/frustum check per actor. Historical project testing found that cost could exceed the saved rendering work in scenes with few off-screen entities; entity culling was consequently made opt-in and OFF by default.

## Next reverse-engineering requirements

Before writing or enabling the runtime feature:

1. Prove the camera class/vtable identity and the camera-type values for the player, shadow, and other render passes.
2. Locate and validate the actor-render dispatch points for both historical overloads, or identify a safer higher-level visible-actor collection hook.
3. Locate the exact actor bounds and camera visibility function(s), and validate their calling conventions and data layouts.
4. Add strict Build-ID and instruction-signature checks, all-or-nothing hook installation, and an OFF-by-default persisted setting.
5. Keep the existing FPS-tested release candidate unchanged until real-device A/B tests confirm no regressions.

No runtime culling hook, render-distance change, or release build change is made by this audit.
