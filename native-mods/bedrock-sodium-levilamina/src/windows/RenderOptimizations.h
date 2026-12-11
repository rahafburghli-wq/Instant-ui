#pragma once

// Native LeviLamina render hooks for Windows x64.
bool SodiumPlusRenderOptimizationsStart();
void SodiumPlusRenderOptimizationsStop();
void SodiumPlusRenderOptimizationsSetSettings(bool entityFrustumCulling, bool chunkMaterialCache);
