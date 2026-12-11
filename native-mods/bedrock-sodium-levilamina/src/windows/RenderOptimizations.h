#pragma once

#include <cstdint>

// Native LeviLamina render hooks for Windows x64.
bool SodiumPlusRenderOptimizationsStart();
void SodiumPlusRenderOptimizationsStop();
void SodiumPlusRenderOptimizationsSetSettings(bool entityFrustumCulling);
std::uint64_t SodiumPlusRenderOptimizationsGetCulledDrawCount();
