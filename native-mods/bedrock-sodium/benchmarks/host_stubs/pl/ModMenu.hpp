// Host stand-in for the LeviLauncher Mod Menu API, for benchmark builds.
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pl::modmenu {

enum class DrawCommandType { Text };

struct DrawCommand {
    DrawCommandType type{};
    float x{};
    float y{};
    std::uint32_t color{};
    float size{};
    std::string text;
};

enum class ConfigControlTypeV2 { Info, Toggle, Button, SliderInt };

struct ConfigNodeV2 {
    std::string id, key, category, title, description;
    ConfigControlTypeV2 type{};
    std::string defaultValue, currentValue, actionValue;
    std::string minValue, maxValue, step, unit;
    bool hasCurrentValue{};
};

class ConfigSchemaBuilder {
public:
    ConfigSchemaBuilder &category(std::string id, std::string title, std::string description) {
        mJson += id;
        mJson += title;
        mJson += description;
        return *this;
    }
    ConfigSchemaBuilder &defaultCategory(std::string id) {
        mJson += id;
        return *this;
    }
    ConfigSchemaBuilder &node(ConfigNodeV2 node) {
        mJson += node.id;
        mJson += node.description;
        return *this;
    }
    [[nodiscard]] std::string toJson() const { return mJson; }

private:
    std::string mJson;
};

using ToggleCallback = void (*)(std::string_view, bool);
using ConfigCallback = void (*)(std::string_view, std::string_view, std::string_view);

class ModuleBuilder {
public:
    ModuleBuilder(std::string, std::string) {}
    ModuleBuilder &modId(std::string) { return *this; }
    ModuleBuilder &description(std::string) { return *this; }
    ModuleBuilder &defaultEnabled(bool) { return *this; }
    ModuleBuilder &onToggle(ToggleCallback) { return *this; }
    ModuleBuilder &onConfigChanged(ConfigCallback) { return *this; }
    bool registerModule() { return true; }
};

inline void submitDrawCommands(std::string_view, std::span<const DrawCommand>) {}
inline void setConfigSchemaJson(std::string_view, std::string) {}
inline void clearConfigSchema(std::string_view) {}
inline void unregisterModule(std::string_view) {}

} // namespace pl::modmenu
