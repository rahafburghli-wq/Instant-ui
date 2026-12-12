// Host stand-in for the LeviLauncher preloader mod API, for benchmark builds.
#pragma once

#include <filesystem>
#include <string>

namespace ll::mod {

class Logger {
public:
    template <typename... Args> void info(Args &&...) {}
    template <typename... Args> void warn(Args &&...) {}
    template <typename... Args> void error(Args &&...) {}
};

class NativeMod {
public:
    static NativeMod *current() {
        static NativeMod mod;
        return &mod;
    }
    Logger &getLogger() { return mLogger; }
    std::filesystem::path getModDir() const { return {}; }
    std::string getId() const { return "bedrock_sodium"; }

private:
    Logger mLogger;
};

} // namespace ll::mod
