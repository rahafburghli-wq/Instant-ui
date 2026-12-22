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
    bool program_bind_cache = true;
    bool manual_texture_cache_override = false;
    bool texture_bind_cache = true;
    bool manual_buffer_cache_override = false;
    bool buffer_bind_cache = true;
    bool manual_vertex_array_cache_override = false;
    bool vertex_array_bind_cache = true;
    bool manual_framebuffer_cache_override = false;
    bool framebuffer_bind_cache = true;
    bool fast_leaves = true;
    bool entity_frustum_culling = false;
    bool native_perspective_culling = false;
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
            return {"Always-on Optimization", "Keep all implemented GL skip preferences ON; runtime hook and renderer checks still apply."};
        if (name == "show_fps")
            return {"Show FPS", "Display the Sodium+ FPS and frame-time overlay."};
        if (name == "show_gl_stats")
            return {"Show GL Statistics", "Collect and display OpenGL state-call statistics. This adds a small measurement cost."};
        if (name == "hud_refresh_ms")
            return {"HUD Refresh Interval", "Overlay refresh interval in milliseconds.", 250, 2000};
        if (name == "state_call_culling")
            return {"GL State-Call Culling", "Always ON master preference for implemented OpenGL state skips; runtime safety checks still apply."};
        if (name == "disable_vsync")
            return {"Disable VSync", "Request an uncapped EGL swap interval. Device drivers may still apply their own frame limit."};
        if (name == "manual_vsync_override")
            return {"Manual VSync Override", "When false, Automatic Optimization controls VSync. When true, Disable VSync is used."};
        if (name == "manual_program_cache_override")
            return {"Manual Program Cache Override", "Legacy setting; ignored because the Program Bind Cache is locked ON."};
        if (name == "program_bind_cache")
            return {"Program Bind Cache", "Skip repeated OpenGL program binds when the cache is available and safe."};
        if (name == "manual_texture_cache_override")
            return {"Manual Texture Cache Override", "Legacy setting; ignored because the Texture Bind Cache is locked ON."};
        if (name == "texture_bind_cache")
            return {"Texture Bind Cache", "Skip repeated OpenGL texture binds when the cache is available and safe."};
        if (name == "manual_buffer_cache_override")
            return {"Manual Buffer Cache Override", "Legacy setting; ignored because the Buffer Bind Cache is locked ON."};
        if (name == "buffer_bind_cache")
            return {"Buffer Bind Cache", "Skip repeated OpenGL buffer binds when the cache is available and safe."};
        if (name == "manual_vertex_array_cache_override")
            return {"Manual Vertex Array Cache Override", "Legacy setting; ignored because the Vertex Array Bind Cache is locked ON."};
        if (name == "vertex_array_bind_cache")
            return {"Vertex Array Bind Cache", "Skip repeated OpenGL vertex-array binds when the cache is available and safe."};
        if (name == "manual_framebuffer_cache_override")
            return {"Manual Framebuffer Cache Override", "Legacy setting; ignored because the Framebuffer Bind Cache is locked ON."};
        if (name == "framebuffer_bind_cache")
            return {"Framebuffer Bind Cache", "Skip repeated OpenGL framebuffer binds when the cache is available and safe."};
        if (name == "fast_leaves")
            return {"Fast Leaves", "Writes Bedrock's gfx_transparentleaves preference before startup (0 = opaque, 1 = transparent). The status confirms the options file write, not the in-game visual result."};
        if (name == "entity_frustum_culling")
            return {"Experimental Entity Culling", "Conservative Player-camera actor-queue culling for the exact Bedrock 1.26.70.03_RC2 ARM64 build. OFF by default; never changes entity simulation."};
        if (name == "native_perspective_culling")
            return {"Experimental Native Perspective Culling", "Requests Bedrock's verified native perspective chunk selector on the exact 1.26.70 ARM64 build. Does not change render distance. OFF by default; yielded to Catalyst."};
        return {};
    }
};

} // namespace pl::config
