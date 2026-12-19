#pragma once

// Minimal host-only stand-in for LeviLauncher's typed config API.
// The production Android build uses the real preloader header instead.
// This stub exists only so the GL-hook benchmark can compile on Linux.

#include <filesystem>
#include <optional>
#include <string_view>

namespace pl::config {

struct FieldSchema {
    std::string_view title;
    std::string_view description;
    std::optional<double> minimum;
    std::optional<double> maximum;
    bool readOnly{false};
};

template <typename T>
struct Schema {
    static constexpr std::string_view title{};
    static constexpr std::string_view description{};

    static constexpr FieldSchema field(std::string_view) {
        return {};
    }
};

template <typename T>
class ConfigFile {
public:
    T& value() { return mValue; }
    const T& value() const { return mValue; }

    bool load() { return true; }
    bool save() const { return true; }

    const std::filesystem::path& configPath() const {
        return mConfigPath;
    }

private:
    T mValue{};
    std::filesystem::path mConfigPath{"benchmark-config.json"};
};

} // namespace pl::config

// The real preloader exposes its runtime mod API through this namespace.
namespace pl { namespace mod = ll::mod; }
