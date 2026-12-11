#pragma once
#include <filesystem>
bool SodiumPlusStart(const std::filesystem::path& modDirectory,
                     const std::filesystem::path& configDirectory,
                     void* moduleHandle);
bool SodiumPlusStop();
