#include "mod/BedrockSodium.h"
#include "optimizer/DeviceProfile.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>

#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>

namespace bedrock_sodium {
namespace detail {

using EglSwapBuffersFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
using EglSwapIntervalFn = EGLBoolean (*)(EGLDisplay, EGLint);
using EglMakeCurrentFn = EGLBoolean (*)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
using EglDestroyContextFn = EGLBoolean (*)(EGLDisplay, EGLContext);
using GlUseProgramFn = void (*)(GLuint);
using GlDeleteProgramFn = void (*)(GLuint);
using GlLinkProgramFn = void (*)(GLuint);
using GlActiveTextureFn = void (*)(GLenum);
using GlBindTextureFn = void (*)(GLenum, GLuint);
using GlDeleteTexturesFn = void (*)(GLsizei, const GLuint *);

constexpr std::string_view ModuleId = "bedrock_sodium.main";

std::atomic<BedrockSodiumMod *> gMod{nullptr};
std::atomic<bool> gModuleEnabled{true};
std::atomic<bool> gShowFps{true};
std::atomic<bool> gDisableVsync{false};
std::atomic<bool> gProgramBindCache{false};
std::atomic<bool> gProgramBindCacheReady{false};
std::atomic<bool> gTextureBindCache{false};
std::atomic<bool> gTextureBindCacheReady{false};
std::atomic<bool> gAutoOptimize{true};
std::atomic<bool> gManualVsyncOverride{false};
std::atomic<bool> gManualCacheOverride{false};
std::atomic<bool> gManualTextureCacheOverride{false};
std::mutex gDeviceProfileMutex;
optimizer::DeviceProfile gDeviceProfile;
std::atomic<std::uint64_t> gContextEpoch{1};
std::atomic<std::uint64_t> gSkippedProgramBinds{0};
std::atomic<std::uint64_t> gSkippedTextureCalls{0};
std::atomic<float> gFps{0.0f};
std::atomic<float> gFrameMilliseconds{0.0f};

void *gOriginalSwapBuffers{};
void *gOriginalSwapInterval{};
void *gOriginalMakeCurrent{};
void *gOriginalDestroyContext{};
void *gOriginalUseProgram{};
void *gOriginalDeleteProgram{};
void *gOriginalLinkProgram{};
void *gOriginalActiveTexture{};
void *gOriginalBindTexture{};
void *gOriginalDeleteTextures{};

struct ProgramCache {
    EGLContext context{EGL_NO_CONTEXT};
    GLuint program{};
    std::uint64_t epoch{};
    bool valid{};
};

thread_local ProgramCache tProgramCache;

constexpr std::size_t kTextureUnitCacheSize = 64;
constexpr std::size_t kTextureTargetCacheCount = 4;
struct TextureCache {
    EGLContext context{EGL_NO_CONTEXT};
    std::uint64_t epoch{};
    std::array<std::array<GLuint, kTextureTargetCacheCount>, kTextureUnitCacheSize> bindings{};
    std::array<std::array<bool, kTextureTargetCacheCount>, kTextureUnitCacheSize> valid{};
    unsigned int activeUnit{};
    int maxUnits{};
    bool contextValid{};
    bool activeUnitValid{};
};
thread_local TextureCache tTextureCache;

thread_local EGLContext tCurrentEglContext{EGL_NO_CONTEXT};
thread_local EGLDisplay tCurrentDisplay{EGL_NO_DISPLAY};
thread_local EGLSurface tCurrentDrawSurface{EGL_NO_SURFACE};
thread_local EGLDisplay tIntervalDisplay{EGL_NO_DISPLAY};
thread_local EGLSurface tIntervalSurface{EGL_NO_SURFACE};
thread_local EGLint tRequestedSwapInterval{1};
thread_local EGLint tAppliedSwapInterval{std::numeric_limits<EGLint>::min()};
thread_local bool tHasRequestedSwapInterval{false};

bool parseBool(std::string_view value) {
    return value == "true" || value == "1" || value == "on" || value == "yes" ||
           value == "enabled";
}

template <typename Function>
Function functionFrom(void *address) {
    return reinterpret_cast<Function>(address);
}

void *findSymbol(void *primary, void *fallback, const char *name) {
    void *symbol = dlsym(RTLD_DEFAULT, name);
    if (!symbol && primary) symbol = dlsym(primary, name);
    if (!symbol && fallback) symbol = dlsym(fallback, name);
    return symbol;
}

EGLBoolean swapBuffersDetour(EGLDisplay display, EGLSurface surface) {
    const auto original = functionFrom<EglSwapBuffersFn>(gOriginalSwapBuffers);
    if (!original) return EGL_FALSE;

    const bool moduleActive = gModuleEnabled.load(std::memory_order_relaxed);
    const bool disableVsync = moduleActive &&
        gDisableVsync.load(std::memory_order_relaxed);
    if (tHasRequestedSwapInterval && tIntervalDisplay == display &&
        tIntervalSurface == surface && gOriginalSwapInterval) {
        const EGLint wanted = disableVsync ? 0 : tRequestedSwapInterval;
        if (wanted != tAppliedSwapInterval) {
            const auto setInterval = functionFrom<EglSwapIntervalFn>(gOriginalSwapInterval);
            if (setInterval) {
                setInterval(display, wanted);
                tAppliedSwapInterval = wanted;
            }
        }
    }

    if (auto *mod = gMod.load(std::memory_order_acquire)) {
        mod->onPresent();
    }
    return original(display, surface);
}

EGLBoolean swapIntervalDetour(EGLDisplay display, EGLint interval) {
    const auto original = functionFrom<EglSwapIntervalFn>(gOriginalSwapInterval);
    if (!original) return EGL_FALSE;

    tIntervalDisplay = display;
    tIntervalSurface = tCurrentDisplay == display ? tCurrentDrawSurface : EGL_NO_SURFACE;
    tRequestedSwapInterval = interval;
    tHasRequestedSwapInterval = tIntervalSurface != EGL_NO_SURFACE;

    const bool disableVsync =
        gModuleEnabled.load(std::memory_order_relaxed) &&
        gDisableVsync.load(std::memory_order_relaxed);
    const EGLint wanted = disableVsync ? 0 : interval;
    const EGLBoolean result = original(display, wanted);
    if (result == EGL_TRUE) tAppliedSwapInterval = wanted;
    return result;
}

EGLBoolean makeCurrentDetour(EGLDisplay display, EGLSurface draw,
                             EGLSurface read, EGLContext context) {
    const auto original = functionFrom<EglMakeCurrentFn>(gOriginalMakeCurrent);
    if (!original) return EGL_FALSE;

    const EGLBoolean result = original(display, draw, read, context);
    if (result == EGL_TRUE) {
        if (tCurrentEglContext != context || tCurrentDrawSurface != draw ||
            tCurrentDisplay != display) {
            gContextEpoch.fetch_add(1, std::memory_order_relaxed);
            tProgramCache.valid = false;
            tHasRequestedSwapInterval = false;
            tAppliedSwapInterval = std::numeric_limits<EGLint>::min();
            tCurrentEglContext = context;
            tCurrentDisplay = display;
            tCurrentDrawSurface = draw;
        }
    }
    return result;
}

EGLBoolean destroyContextDetour(EGLDisplay display, EGLContext context) {
    const auto original = functionFrom<EglDestroyContextFn>(gOriginalDestroyContext);
    if (!original) return EGL_FALSE;

    const EGLBoolean result = original(display, context);
    if (result == EGL_TRUE) {
        gContextEpoch.fetch_add(1, std::memory_order_relaxed);
        if (tProgramCache.context == context) tProgramCache.valid = false;
        if (tCurrentEglContext == context) {
            tCurrentEglContext = EGL_NO_CONTEXT;
            tCurrentDisplay = EGL_NO_DISPLAY;
            tCurrentDrawSurface = EGL_NO_SURFACE;
            tHasRequestedSwapInterval = false;
            tAppliedSwapInterval = std::numeric_limits<EGLint>::min();
        }
    }
    return result;
}

int textureTargetIndex(GLenum target) {
    switch (target) {
        case GL_TEXTURE_2D: return 0;
        case GL_TEXTURE_CUBE_MAP: return 1;
        case GL_TEXTURE_3D: return 2;
        case GL_TEXTURE_2D_ARRAY: return 3;
        default: return -1;
    }
}
bool textureCacheRequested() {
    return gModuleEnabled.load(std::memory_order_relaxed) &&
           gTextureBindCache.load(std::memory_order_relaxed) &&
           gTextureBindCacheReady.load(std::memory_order_acquire);
}
void resetTextureCacheForCurrentContext() {
    const EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tTextureCache.contextValid = false;
        tTextureCache.activeUnitValid = false;
        return;
    }
    const std::uint64_t epoch = gContextEpoch.load(std::memory_order_acquire);
    if (tTextureCache.contextValid && tTextureCache.context == context &&
        tTextureCache.epoch == epoch) return;
    for (auto &unit : tTextureCache.valid) unit.fill(false);
    tTextureCache.context = context;
    tTextureCache.epoch = epoch;
    tTextureCache.contextValid = true;
    tTextureCache.activeUnitValid = false;
    tTextureCache.maxUnits = 0;
    GLint maxUnits = 0;
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &maxUnits);
    if (maxUnits > 0) tTextureCache.maxUnits = std::min(maxUnits, static_cast<GLint>(kTextureUnitCacheSize));
    GLint activeTexture = static_cast<GLint>(GL_TEXTURE0);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
    if (activeTexture >= static_cast<GLint>(GL_TEXTURE0) && tTextureCache.maxUnits > 0) {
        const GLint unit = activeTexture - static_cast<GLint>(GL_TEXTURE0);
        if (unit >= 0 && unit < tTextureCache.maxUnits) {
            tTextureCache.activeUnit = static_cast<unsigned int>(unit);
            tTextureCache.activeUnitValid = true;
        }
    }
}
void invalidateTextureCache() {
    tTextureCache.contextValid = false;
    tTextureCache.activeUnitValid = false;
}
void activeTextureDetour(GLenum texture) {
    const auto original = functionFrom<GlActiveTextureFn>(gOriginalActiveTexture);
    if (!original) return;
    if (!textureCacheRequested()) { invalidateTextureCache(); original(texture); return; }
    resetTextureCacheForCurrentContext();
    if (!tTextureCache.contextValid || tTextureCache.maxUnits <= 0 || texture < GL_TEXTURE0) {
        tTextureCache.activeUnitValid = false; original(texture); return;
    }
    const auto unit = static_cast<unsigned int>(texture - GL_TEXTURE0);
    if (unit >= static_cast<unsigned int>(tTextureCache.maxUnits)) {
        tTextureCache.activeUnitValid = false; original(texture); return;
    }
    if (tTextureCache.activeUnitValid && tTextureCache.activeUnit == unit) {
        gSkippedTextureCalls.fetch_add(1, std::memory_order_relaxed); return;
    }
    original(texture);
    tTextureCache.activeUnit = unit;
    tTextureCache.activeUnitValid = true;
}
void bindTextureDetour(GLenum target, GLuint texture) {
    const auto original = functionFrom<GlBindTextureFn>(gOriginalBindTexture);
    if (!original) return;
    if (!textureCacheRequested()) { invalidateTextureCache(); original(target, texture); return; }
    const int targetIndex = textureTargetIndex(target);
    if (targetIndex < 0) { original(target, texture); return; }
    resetTextureCacheForCurrentContext();
    if (!tTextureCache.contextValid || !tTextureCache.activeUnitValid ||
        tTextureCache.activeUnit >= kTextureUnitCacheSize) { original(target, texture); return; }
    const auto unit = static_cast<std::size_t>(tTextureCache.activeUnit);
    const auto targetSlot = static_cast<std::size_t>(targetIndex);
    if (tTextureCache.valid[unit][targetSlot] && tTextureCache.bindings[unit][targetSlot] == texture) {
        gSkippedTextureCalls.fetch_add(1, std::memory_order_relaxed); return;
    }
    original(target, texture);
    tTextureCache.bindings[unit][targetSlot] = texture;
    tTextureCache.valid[unit][targetSlot] = true;
}
void deleteTexturesDetour(GLsizei count, const GLuint *textures) {
    const auto original = functionFrom<GlDeleteTexturesFn>(gOriginalDeleteTextures);
    if (original) original(count, textures);
    gContextEpoch.fetch_add(1, std::memory_order_acq_rel);
    invalidateTextureCache();
}

void useProgramDetour(GLuint program) {
    const auto original = functionFrom<GlUseProgramFn>(gOriginalUseProgram);
    if (!original) return;

    const bool cacheEnabled =
        gModuleEnabled.load(std::memory_order_relaxed) &&
        gProgramBindCache.load(std::memory_order_relaxed) &&
        gProgramBindCacheReady.load(std::memory_order_relaxed);
    if (!cacheEnabled) {
        tProgramCache.valid = false;
        original(program);
        return;
    }

    const EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tProgramCache.valid = false;
        original(program);
        return;
    }

    const std::uint64_t epoch = gContextEpoch.load(std::memory_order_relaxed);
    if (tProgramCache.valid && tProgramCache.context == context &&
        tProgramCache.epoch == epoch && tProgramCache.program == program) {
        gSkippedProgramBinds.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    original(program);
    tProgramCache.context = context;
    tProgramCache.program = program;
    tProgramCache.epoch = epoch;
    tProgramCache.valid = true;
}

void deleteProgramDetour(GLuint program) {
    const auto original = functionFrom<GlDeleteProgramFn>(gOriginalDeleteProgram);
    if (original) original(program);

    // Invalidate every thread's cache, including shared EGL contexts.
    gContextEpoch.fetch_add(1, std::memory_order_relaxed);
    tProgramCache.valid = false;
}

void linkProgramDetour(GLuint program) {
    const auto original = functionFrom<GlLinkProgramFn>(gOriginalLinkProgram);
    if (original) original(program);

    // Linking can change a program's executable; the next bind must go through GL.
    gContextEpoch.fetch_add(1, std::memory_order_relaxed);
    tProgramCache.valid = false;
}

void onModuleToggle(std::string_view, bool enabled) {
    gModuleEnabled.store(enabled, std::memory_order_relaxed);
}

void refreshSettingsSchema();

void applyAutomaticProfile() {
    optimizer::DeviceProfile profile = optimizer::scanDevice();
    {
        std::lock_guard<std::mutex> lock(gDeviceProfileMutex);
        gDeviceProfile = profile;
    }

    if (gAutoOptimize.load(std::memory_order_relaxed)) {
        const bool performanceCapable =
            profile.tier == optimizer::Tier::Balanced ||
            profile.tier == optimizer::Tier::High;
        const bool maximumFps = profile.tier == optimizer::Tier::High;
        if (!gManualCacheOverride.load(std::memory_order_relaxed)) {
            gProgramBindCache.store(performanceCapable && gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        if (!gManualTextureCacheOverride.load(std::memory_order_relaxed)) {
            gTextureBindCache.store(performanceCapable && gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        if (!gManualVsyncOverride.load(std::memory_order_relaxed)) {
            gDisableVsync.store(maximumFps, std::memory_order_relaxed);
        }
    }

    refreshSettingsSchema();
}

void onConfigChanged(std::string_view, std::string_view key,
                     std::string_view value) {
    const bool enabled = parseBool(value);
    if (key == "show_fps") {
        gShowFps.store(enabled, std::memory_order_relaxed);
    } else if (key == "disable_vsync") {
        gManualVsyncOverride.store(true, std::memory_order_relaxed);
        gDisableVsync.store(enabled, std::memory_order_relaxed);
    } else if (key == "program_bind_cache") {
        gManualCacheOverride.store(true, std::memory_order_relaxed);
        gProgramBindCache.store(enabled && gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
    } else if (key == "texture_bind_cache") {
        gManualTextureCacheOverride.store(true, std::memory_order_relaxed);
        gTextureBindCache.store(enabled && gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateTextureCache();
    } else if (key == "auto_optimize") {
        gAutoOptimize.store(enabled, std::memory_order_relaxed);
        if (enabled) applyAutomaticProfile();
        else refreshSettingsSchema();
        return;
    } else if (key == "scan_device") {
        applyAutomaticProfile();
        return;
    } else if (key == "reset_manual_overrides") {
        gManualVsyncOverride.store(false, std::memory_order_relaxed);
        gManualCacheOverride.store(false, std::memory_order_relaxed);
        gManualTextureCacheOverride.store(false, std::memory_order_relaxed);
        if (gAutoOptimize.load(std::memory_order_relaxed)) {
            applyAutomaticProfile();
        } else {
            gDisableVsync.store(false, std::memory_order_relaxed);
            gProgramBindCache.store(false, std::memory_order_relaxed);
            gTextureBindCache.store(false, std::memory_order_relaxed);
            invalidateTextureCache();
            refreshSettingsSchema();
        }
        return;
    }
    refreshSettingsSchema();
}

void addInfoNode(pl::modmenu::ConfigSchemaBuilder &schema,
                 std::string id, std::string category,
                 std::string title, std::string description) {
    pl::modmenu::ConfigNodeV2 node;
    node.id = std::move(id);
    node.category = std::move(category);
    node.title = std::move(title);
    node.description = std::move(description);
    node.type = pl::modmenu::ConfigControlTypeV2::Info;
    schema.node(std::move(node));
}

void refreshSettingsSchema() {
    if (!gMod.load(std::memory_order_acquire)) return;

    optimizer::DeviceProfile profile;
    {
        std::lock_guard<std::mutex> lock(gDeviceProfileMutex);
        profile = gDeviceProfile;
    }

    pl::modmenu::ConfigSchemaBuilder schema;
    schema.category("automatic", "Automatic optimization",
                    "Detects your Android device and selects a safe performance profile.")
          .category("manual", "Manual settings",
                    "Manual changes override the matching automatic setting until reset.")
          .defaultCategory("automatic");

    pl::modmenu::ConfigNodeV2 autoNode;
    autoNode.id = "auto_optimize";
    autoNode.key = "auto_optimize";
    autoNode.category = "automatic";
    autoNode.title = "Automatic optimization";
    autoNode.description = "Scan device capabilities and apply the recommended Sodium+ profile.";
    autoNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    autoNode.defaultValue = "true";
    autoNode.currentValue = gAutoOptimize.load(std::memory_order_relaxed) ? "true" : "false";
    autoNode.hasCurrentValue = true;
    schema.node(std::move(autoNode));

    addInfoNode(schema, "device_info", "automatic", "Detected device",
                profile.summary());

    pl::modmenu::ConfigNodeV2 scanButton;
    scanButton.id = "scan_device";
    scanButton.key = "scan_device";
    scanButton.category = "automatic";
    scanButton.title = "Scan device and apply profile";
    scanButton.description = "Re-read the Android model, SoC, RAM and CPU core count.";
    scanButton.type = pl::modmenu::ConfigControlTypeV2::Button;
    scanButton.actionValue = "scan";
    schema.node(std::move(scanButton));

    pl::modmenu::ConfigNodeV2 resetButton;
    resetButton.id = "reset_manual_overrides";
    resetButton.key = "reset_manual_overrides";
    resetButton.category = "automatic";
    resetButton.title = "Reset manual overrides";
    resetButton.description = "Return VSync and GL program caching to automatic control.";
    resetButton.type = pl::modmenu::ConfigControlTypeV2::Button;
    resetButton.actionValue = "reset";
    schema.node(std::move(resetButton));

    const std::string overrideStatus =
        std::string("VSync: ") +
        (gManualVsyncOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic") +
        " | Program cache: " +
        (gManualCacheOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic") +
        " | Texture cache: " +
        (gManualTextureCacheOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic");
    addInfoNode(schema, "override_status", "automatic", "Control status",
                overrideStatus);

    pl::modmenu::ConfigNodeV2 fpsNode;
    fpsNode.id = "show_fps";
    fpsNode.key = "show_fps";
    fpsNode.category = "manual";
    fpsNode.title = "FPS / frame-time HUD";
    fpsNode.description = "Show the in-game performance overlay.";
    fpsNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    fpsNode.defaultValue = "true";
    fpsNode.currentValue = gShowFps.load(std::memory_order_relaxed) ? "true" : "false";
    fpsNode.hasCurrentValue = true;
    schema.node(std::move(fpsNode));

    pl::modmenu::ConfigNodeV2 vsyncNode;
    vsyncNode.id = "disable_vsync";
    vsyncNode.key = "disable_vsync";
    vsyncNode.category = "manual";
    vsyncNode.title = "Disable VSync";
    vsyncNode.description = "May raise uncapped FPS, but can increase battery use, heat and frame-time variance.";
    vsyncNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    vsyncNode.defaultValue = "false";
    vsyncNode.currentValue = gDisableVsync.load(std::memory_order_relaxed) ? "true" : "false";
    vsyncNode.hasCurrentValue = true;
    schema.node(std::move(vsyncNode));

    pl::modmenu::ConfigNodeV2 cacheNode;
    cacheNode.id = "program_bind_cache";
    cacheNode.key = "program_bind_cache";
    cacheNode.category = "manual";
    cacheNode.title = "Skip redundant GL program binds";
    cacheNode.description = "Experimental. Skips duplicate glUseProgram calls when context and program invalidation hooks are ready.";
    cacheNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    cacheNode.defaultValue = "false";
    cacheNode.currentValue = gProgramBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    cacheNode.hasCurrentValue = true;
    schema.node(std::move(cacheNode));

    pl::modmenu::ConfigNodeV2 textureNode;
    textureNode.id = "texture_bind_cache";
    textureNode.key = "texture_bind_cache";
    textureNode.category = "manual";
    textureNode.title = "Skip redundant GL texture binds";
    textureNode.description = "Experimental. Skips duplicate active-texture and texture-binding calls; disable this first if you see texture glitches.";
    textureNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    textureNode.defaultValue = "false";
    textureNode.currentValue = gTextureBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    textureNode.hasCurrentValue = true;
    schema.node(std::move(textureNode));

    addInfoNode(schema, "profile_policy", "automatic", "How the profile works",
                "Balanced and Maximum FPS profiles enable only caches whose complete hook sets installed. Maximum FPS also disables VSync; this can raise heat and battery use. Manual controls above always take priority.");

    pl::modmenu::setConfigSchemaJson(ModuleId, schema.toJson());
}

} // namespace detail

BedrockSodiumMod &BedrockSodiumMod::instance() {
    static BedrockSodiumMod mod;
    return mod;
}

BedrockSodiumMod::BedrockSodiumMod()
    : mSelf(*ll::mod::NativeMod::current()) {}

bool BedrockSodiumMod::load() {
    mSelf.getLogger().info("Sodium+ 1.2.0 loaded for arm64-v8a / Minecraft 1.26.66");
    return true;
}

bool BedrockSodiumMod::enable() {
    detail::gMod.store(this, std::memory_order_release);
    detail::gModuleEnabled.store(true, std::memory_order_relaxed);

    const bool registered = pl::modmenu::ModuleBuilder(
        std::string(detail::ModuleId), "Sodium+")
        .modId(mSelf.getId())
        .description("Device-aware Android performance profiles with editable manual EGL/GLES controls.")
        .defaultEnabled(true)
        .onToggle(detail::onModuleToggle)
        .onConfigChanged(detail::onConfigChanged)
        .registerModule();

    mModuleRegistered.store(registered, std::memory_order_release);
    if (!registered) {
        mSelf.getLogger().error("Failed to register Sodium+ in LeviLauncher's Mod Menu");
    }

    const bool hooksReady = installHooks();
    detail::applyAutomaticProfile();
    if (!hooksReady) {
        mSelf.getLogger().warn("EGL swap hook unavailable; FPS HUD and frame sampling will be unavailable");
    }
    if (!detail::gProgramBindCacheReady.load(std::memory_order_acquire)) {
        mSelf.getLogger().warn("GL program-bind cache unavailable; it remains safely disabled");
    }

    mSelf.getLogger().info("Sodium+ enabled; EGL present hook: {}",
                           hooksReady ? "ready" : "unavailable");
    return true;
}

bool BedrockSodiumMod::disable() {
    detail::gModuleEnabled.store(false, std::memory_order_relaxed);
    detail::gProgramBindCache.store(false, std::memory_order_relaxed);
    detail::gProgramBindCacheReady.store(false, std::memory_order_relaxed);
    detail::gTextureBindCache.store(false, std::memory_order_relaxed);
    detail::gTextureBindCacheReady.store(false, std::memory_order_relaxed);
    detail::invalidateTextureCache();
    detail::gMod.store(nullptr, std::memory_order_release);

    removeHooks();

    if (mModuleRegistered.exchange(false, std::memory_order_acq_rel)) {
        pl::modmenu::submitDrawCommands(
            detail::ModuleId, std::span<const pl::modmenu::DrawCommand>{});
        pl::modmenu::clearConfigSchema(detail::ModuleId);
        pl::modmenu::unregisterModule(detail::ModuleId);
    }
    return true;
}

bool BedrockSodiumMod::unload() {
    disable();
    closeGraphicsLibraries();
    mSelf.getLogger().info("Sodium+ unloaded");
    return true;
}

bool BedrockSodiumMod::installHooks() {
    if (!mEglLibrary) {
        mEglLibrary = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!mGlesLibrary) {
        mGlesLibrary = dlopen("libGLESv3.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!mGlesFallbackLibrary) {
        mGlesFallbackLibrary = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!mEglLibrary) {
        const char *error = dlerror();
        mSelf.getLogger().error("Could not open libEGL.so: {}",
                                error ? error : "unknown error");
        return false;
    }

    void *swapBuffers = dlsym(mEglLibrary, "eglSwapBuffers");
    if (swapBuffers) {
        mSwapBuffersHook = pl::memory::HookHandle(
            swapBuffers, reinterpret_cast<void *>(&detail::swapBuffersDetour),
            &detail::gOriginalSwapBuffers);
    }

    void *swapInterval = dlsym(mEglLibrary, "eglSwapInterval");
    if (swapInterval) {
        mSwapIntervalHook = pl::memory::HookHandle(
            swapInterval, reinterpret_cast<void *>(&detail::swapIntervalDetour),
            &detail::gOriginalSwapInterval);
    }

    void *makeCurrent = dlsym(mEglLibrary, "eglMakeCurrent");
    if (makeCurrent) {
        mMakeCurrentHook = pl::memory::HookHandle(
            makeCurrent, reinterpret_cast<void *>(&detail::makeCurrentDetour),
            &detail::gOriginalMakeCurrent);
    }

    void *destroyContext = dlsym(mEglLibrary, "eglDestroyContext");
    if (destroyContext) {
        mDestroyContextHook = pl::memory::HookHandle(
            destroyContext, reinterpret_cast<void *>(&detail::destroyContextDetour),
            &detail::gOriginalDestroyContext);
    }

    void *useProgram = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glUseProgram");
    if (useProgram) {
        mUseProgramHook = pl::memory::HookHandle(
            useProgram, reinterpret_cast<void *>(&detail::useProgramDetour),
            &detail::gOriginalUseProgram);
    }

    void *deleteProgram = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glDeleteProgram");
    if (deleteProgram) {
        mDeleteProgramHook = pl::memory::HookHandle(
            deleteProgram, reinterpret_cast<void *>(&detail::deleteProgramDetour),
            &detail::gOriginalDeleteProgram);
    }

    void *linkProgram = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glLinkProgram");
    if (linkProgram) {
        mLinkProgramHook = pl::memory::HookHandle(
            linkProgram, reinterpret_cast<void *>(&detail::linkProgramDetour),
            &detail::gOriginalLinkProgram);
    }
    void *activeTexture = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glActiveTexture");
    if (activeTexture) {
        mActiveTextureHook = pl::memory::HookHandle(
            activeTexture, reinterpret_cast<void *>(&detail::activeTextureDetour),
            &detail::gOriginalActiveTexture);
    }
    void *bindTexture = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glBindTexture");
    if (bindTexture) {
        mBindTextureHook = pl::memory::HookHandle(
            bindTexture, reinterpret_cast<void *>(&detail::bindTextureDetour),
            &detail::gOriginalBindTexture);
    }
    void *deleteTextures = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glDeleteTextures");
    if (deleteTextures) {
        mDeleteTexturesHook = pl::memory::HookHandle(
            deleteTextures, reinterpret_cast<void *>(&detail::deleteTexturesDetour),
            &detail::gOriginalDeleteTextures);
    }
    const bool contextHooksReady = mMakeCurrentHook.installed() && mDestroyContextHook.installed();
    const bool programCacheHooksReady = contextHooksReady && mUseProgramHook.installed() &&
        mDeleteProgramHook.installed() && mLinkProgramHook.installed();
    const bool textureCacheHooksReady = contextHooksReady && mActiveTextureHook.installed() &&
        mBindTextureHook.installed() && mDeleteTexturesHook.installed();
    detail::gProgramBindCacheReady.store(programCacheHooksReady, std::memory_order_release);
    detail::gTextureBindCacheReady.store(textureCacheHooksReady, std::memory_order_release);
    if (!programCacheHooksReady) mSelf.getLogger().warn("Program-bind cache unavailable: required hooks did not all install");
    if (!textureCacheHooksReady) mSelf.getLogger().warn("Texture-bind cache unavailable: required hooks did not all install");
    return mSwapBuffersHook.installed();
}

void BedrockSodiumMod::removeHooks() {
    mSwapBuffersHook.reset();
    mSwapIntervalHook.reset();
    mMakeCurrentHook.reset();
    mDestroyContextHook.reset();
    mUseProgramHook.reset();
    mDeleteProgramHook.reset();
    mLinkProgramHook.reset();
    mActiveTextureHook.reset();
    mBindTextureHook.reset();
    mDeleteTexturesHook.reset();

    detail::gOriginalSwapBuffers = nullptr;
    detail::gOriginalSwapInterval = nullptr;
    detail::gOriginalMakeCurrent = nullptr;
    detail::gOriginalDestroyContext = nullptr;
    detail::gOriginalUseProgram = nullptr;
    detail::gOriginalDeleteProgram = nullptr;
    detail::gOriginalLinkProgram = nullptr;
    detail::gOriginalActiveTexture = nullptr;
    detail::gOriginalBindTexture = nullptr;
    detail::gOriginalDeleteTextures = nullptr;
    detail::gProgramBindCacheReady.store(false, std::memory_order_release);
    detail::gTextureBindCacheReady.store(false, std::memory_order_release);
    detail::invalidateTextureCache();
}

void BedrockSodiumMod::closeGraphicsLibraries() {
    if (mGlesFallbackLibrary) {
        dlclose(mGlesFallbackLibrary);
        mGlesFallbackLibrary = nullptr;
    }
    if (mGlesLibrary) {
        dlclose(mGlesLibrary);
        mGlesLibrary = nullptr;
    }
    if (mEglLibrary) {
        dlclose(mEglLibrary);
        mEglLibrary = nullptr;
    }
}

void BedrockSodiumMod::onPresent() {
    if (!mModuleRegistered.load(std::memory_order_acquire) ||
        !detail::gModuleEnabled.load(std::memory_order_relaxed) ||
        !detail::gShowFps.load(std::memory_order_relaxed)) return;
    using Clock = std::chrono::steady_clock;
    const auto now = Clock::now();
    static thread_local auto sampleStart = now;
    static thread_local auto lastOverlay = Clock::time_point{};
    static thread_local std::uint32_t frameCount = 0;
    ++frameCount;

    const auto elapsed = now - sampleStart;
    if (elapsed >= std::chrono::seconds(1)) {
        const double elapsedMs = std::chrono::duration<double, std::milli>(elapsed).count();
        const float fps = elapsedMs > 0.0
            ? static_cast<float>(static_cast<double>(frameCount) * 1000.0 / elapsedMs)
            : 0.0f;
        detail::gFps.store(fps, std::memory_order_relaxed);
        detail::gFrameMilliseconds.store(
            frameCount > 0 ? static_cast<float>(elapsedMs / frameCount) : 0.0f,
            std::memory_order_relaxed);
        sampleStart = now;
        frameCount = 0;
    }

    if (lastOverlay.time_since_epoch().count() != 0 &&
        now - lastOverlay < std::chrono::milliseconds(250)) {
        return;
    }
    lastOverlay = now;
    refreshOverlay();
}

void BedrockSodiumMod::refreshOverlay() {
    const float fps = detail::gFps.load(std::memory_order_relaxed);
    const float frameMs = detail::gFrameMilliseconds.load(std::memory_order_relaxed);
    const std::uint64_t programSkips = detail::gSkippedProgramBinds.load(std::memory_order_relaxed);
    const std::uint64_t textureSkips = detail::gSkippedTextureCalls.load(std::memory_order_relaxed);
    const bool programCacheEnabled = detail::gProgramBindCache.load(std::memory_order_relaxed) &&
        detail::gProgramBindCacheReady.load(std::memory_order_relaxed);
    const bool textureCacheEnabled = detail::gTextureBindCache.load(std::memory_order_relaxed) &&
        detail::gTextureBindCacheReady.load(std::memory_order_relaxed);
    char overlayText[192]{};
    if (fps > 0.0f) {
        std::snprintf(overlayText, sizeof(overlayText),
                      "Sodium+ | %.0f FPS | %.2f ms | GL skips P/T: %llu/%llu | %s",
                      fps, frameMs, static_cast<unsigned long long>(programSkips),
                      static_cast<unsigned long long>(textureSkips),
                      (programCacheEnabled || textureCacheEnabled) ? "cache:on" : "cache:off");
    } else {
        std::snprintf(overlayText, sizeof(overlayText), "Sodium+ | measuring FPS...");
    }

    const std::array<pl::modmenu::DrawCommand, 1> commands{{
        pl::modmenu::DrawCommand{
            .type = pl::modmenu::DrawCommandType::Text,
            .x = 16.0f,
            .y = 24.0f,
            .color = 0xFFFFFFFFu,
            .size = 16.0f,
            .text = overlayText,
        },
    }};
    pl::modmenu::submitDrawCommands(detail::ModuleId, commands);
}

} // namespace bedrock_sodium
