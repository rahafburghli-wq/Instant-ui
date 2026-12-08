#include "optimizer/DeviceProfile.h"
#include <sys/system_properties.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
namespace bedrock_sodium::optimizer {
namespace {
constexpr std::uint64_t GiB = 1024ULL * 1024ULL * 1024ULL;
std::string readProperty(const char *key) {
    char value[PROP_VALUE_MAX]{};
    const int length = __system_property_get(key, value);
    return length > 0 ? std::string(value, static_cast<std::size_t>(length)) : std::string{};
}
}
std::string DeviceProfile::tierName() const {
    switch (tier) {
        case Tier::Conservative: return "Conservative";
        case Tier::Balanced: return "Balanced";
        case Tier::High: return "Maximum FPS";
        case Tier::Unknown: default: return "Unknown / safe fallback";
    }
}
std::string DeviceProfile::summary() const {
    const std::string deviceName = manufacturer.empty() ? model :
        (model.empty() ? manufacturer : manufacturer + " " + model);
    std::ostringstream out;
    out << "Device: " << (deviceName.empty() ? "Unknown Android device" : deviceName);
    out << " | SoC: " << (soc.empty() ? (board.empty() ? "not reported" : board) : soc);
    if (ramBytes > 0) {
        out << " | RAM: " << std::fixed << std::setprecision(1)
            << (static_cast<double>(ramBytes) / static_cast<double>(GiB)) << " GiB";
    } else {
        out << " | RAM: not reported";
    }
    out << " | CPU cores: " << (cpuCores > 0 ? std::to_string(cpuCores) : "not reported");
    out << " | Profile: " << tierName();
    return out.str();
}
DeviceProfile scanDevice() {
    DeviceProfile profile;
    profile.manufacturer = readProperty("ro.product.manufacturer");
    profile.model = readProperty("ro.product.model");
    if (profile.model.empty()) profile.model = readProperty("ro.product.marketname");
    profile.soc = readProperty("ro.soc.model");
    profile.board = readProperty("ro.board.platform");
    if (profile.board.empty()) profile.board = readProperty("ro.hardware");
    struct sysinfo info {};
    if (sysinfo(&info) == 0) {
        profile.ramBytes = static_cast<std::uint64_t>(info.totalram) *
                           static_cast<std::uint64_t>(info.mem_unit);
    }
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    if (cores > 0 && cores < 1024) profile.cpuCores = static_cast<int>(cores);
    if (profile.ramBytes >= 5ULL * GiB && profile.cpuCores >= 8) {
        // Six-GB retail devices may expose slightly under 6 GiB to Android.
        profile.tier = Tier::High;
    } else if (profile.ramBytes >= 4ULL * GiB && profile.cpuCores >= 6) {
        profile.tier = Tier::Balanced;
    } else if (profile.ramBytes > 0 || profile.cpuCores > 0) {
        profile.tier = Tier::Conservative;
    } else {
        profile.tier = Tier::Unknown;
    }
    return profile;
}
} // namespace bedrock_sodium::optimizer
