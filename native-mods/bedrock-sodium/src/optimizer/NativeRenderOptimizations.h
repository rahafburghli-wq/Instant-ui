#pragma once

#include <string>

namespace bedrock_sodium::native_render {

bool install(bool arkeDetected, bool catalystDetected = false);
void configure(bool moduleEnabled, bool arkeDetected, bool catalystDetected,
               bool chunkCulling, bool beaconCulling,
               bool terrainAtlasDownscale);
void shutdown();
std::string status();

} // namespace bedrock_sodium::native_render
