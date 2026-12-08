#pragma once
#include <cstdint>
#include <string>
namespace bedrock_sodium::optimizer {
enum class Tier { Unknown, Conservative, Balanced, High };
struct DeviceProfile {
    std::string manufacturer, model, soc, board;
    std::uint64_t ramBytes{};
    int cpuCores{};
    Tier tier{Tier::Unknown};
    [[nodiscard]] std::string tierName() const;
    [[nodiscard]] std::string summary() const;
};
[[nodiscard]] DeviceProfile scanDevice();
} // namespace bedrock_sodium::optimizer
