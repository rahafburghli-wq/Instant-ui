#pragma once

#include <optional>
#include <string_view>

#include <pl/Config.hpp>

namespace bedrock_sodium {

struct SodiumPlusConfig {
    int version = 1;
    bool auto_optimize = true;
    bool show_fps = false;
    bool show_gl_stats = false;
    int hud_refresh_ms = 500;
    bool state_call_culling = true;
    bool disable_vsync = false;
    bool manual_vsync_override = false;
    bool manual_program_cache_override = false;
    bool program_bind_cache = false;
    bool manual_texture_cache_override = false;
    bool texture_bind_cache = false;
    bool manual_buffer_cache_override = false;
    bool buffer_bind_cache = false;
    bool manual_vertex_array_cache_override = false;
    bool vertex_array_bind_cache = false;
    bool manual_framebuffer_cache_override = false;
    bool framebuffer_bind_cache = false;
};

} // namespace bedrock_sodium

namespace pl::config {

template <> struct Schema<bedrock_sodium::SodiumPlusConfig> {
    static constexpr std::string_view title = "Sodium+ Settings";
    static constexpr std::string_view description =
        "Persistent Android performance settings shared by LeviLauncher's Configure editor and the in-game Mod Menu.";

    static constexpr FieldSchema field(std::string_view name) {
        if (name == "version")
            return {"Config Version", "Managed by Sodium+; do not change.", std::nullopt, std::nullopt, true};
        if (name == "auto_optimize")
            return {"Automatic Optimization", "Scan the device and choose safe performance settings automatically."};
        if (name == "show_fps")
            return {"Show FPS", "Display the Sodium+ FPS and frame-time overlay."};
        if (name == "show_gl_stats")
            return {"Show GL Statistics", "Collect and display OpenGL state-call statistics. This adds a small measurement cost."};
        if (name == "hud_refresh_ms")
            return {"HUD Refresh Interval", "Overlay refresh interval in milliseconds.", 250, 2000};
        if (name == "state_call_culling")
            return {"GL State-Call Culling", "Master switch for skipping redundant OpenGL state changes when supported."};
        if (name == "disable_vsync")
            return {"Disable VSync", "Request an uncapped EGL swap interval. Device drivers may still apply their own frame limit."};
        if (name == "manual_vsync_override")
            return {"Manual VSync Override", "When false, Automatic Optimization controls VSync. When true, Disable VSync is used."};
        if (name == "manual_program_cache_override")
            return {"Manual Program Cache Override", "Keep the Program Bind Cache value instead of using the automatic device profile."};
        if (name == "program_bind_cache")
            return {"Program Bind Cache", "Skip repeated OpenGL program binds when the cache is available and safe."};
        if (name == "manual_texture_cache_override")
            return {"Manual Texture Cache Override", "Keep the Texture Bind Cache value instead of using the automatic device profile."};
        if (name == "texture_bind_cache")
            return {"Texture Bind Cache", "Skip repeated OpenGL texture binds when the cache is available and safe."};
        if (name == "manual_buffer_cache_override")
            return {"Manual Buffer Cache Override", "Keep the Buffer Bind Cache value instead of using the automatic device profile."};
        if (name == "buffer_bind_cache")
            return {"Buffer Bind Cache", "Skip repeated OpenGL buffer binds when the cache is available and safe."};
        if (name == "manual_vertex_array_cache_override")
            return {"Manual Vertex Array Cache Override", "Keep the Vertex Array Bind Cache value instead of using the automatic device profile."};
        if (name == "vertex_array_bind_cache")
            return {"Vertex Array Bind Cache", "Skip repeated OpenGL vertex-array binds when the cache is available and safe."};
        if (name == "manual_framebuffer_cache_override")
            return {"Manual Framebuffer Cache Override", "Keep the Framebuffer Bind Cache value instead of using the automatic device profile."};
        if (name == "framebuffer_bind_cache")
            return {"Framebuffer Bind Cache", "Skip repeated OpenGL framebuffer binds when the cache is available and safe."};
        return {};
    }
};

} // namespace pl::config
