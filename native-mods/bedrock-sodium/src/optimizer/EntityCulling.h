#pragma once

#include <cstdint>
#include <string>

namespace bedrock_sodium::entity_culling {

// Experimental, exact-build Android entity render-queue culling.
// The feature is disabled by default and only installs after the user opts in.
void setEnabled(bool enabled) noexcept;
bool ensureInstalled() noexcept;
void shutdown() noexcept;
bool ready() noexcept;
std::uint64_t culledDrawCalls() noexcept;
std::string status();

} // namespace bedrock_sodium::entity_culling
