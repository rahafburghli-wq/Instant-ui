#include "mod/BedrockSodium.h"
#include "optimizer/DeviceProfile.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/native_window.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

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
using GlBindBufferFn = void (*)(GLenum, GLuint);
using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
using GlBindVertexArrayFn = void (*)(GLuint);
using GlDeleteVertexArraysFn = void (*)(GLsizei, const GLuint *);
using GlBindFramebufferFn = void (*)(GLenum, GLuint);
using GlDeleteFramebuffersFn = void (*)(GLsizei, const GLuint *);
using GlEnableFn = void (*)(GLenum);
using GlDisableFn = void (*)(GLenum);
using EglCreateWindowSurfaceFn = EGLSurface (*)(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *);
using EglDestroySurfaceFn = EGLBoolean (*)(EGLDisplay, EGLSurface);
using NativeWindowSetBuffersGeometryFn = int32_t (*)(ANativeWindow *, int32_t, int32_t, int32_t);
using ThermalAcquireManagerFn = void *(*)();
using ThermalReleaseManagerFn = void (*)(void *);
using ThermalGetCurrentStatusFn = int (*)(void *);


constexpr std::string_view ModuleId = "bedrock_sodium.main";

std::atomic<BedrockSodiumMod *> gMod{nullptr};
std::atomic<bool> gModuleEnabled{true};
std::atomic<bool> gShowFps{false};
std::atomic<bool> gShowGlStats{false};
std::atomic<int> gHudRefreshMs{500};
std::atomic<bool> gArkeDetected{false};
std::atomic<bool> gStateCallCulling{true};
std::atomic<bool> gDisableVsync{false};
std::atomic<bool> gProgramBindCache{false};
std::atomic<bool> gProgramBindCacheReady{false};
std::atomic<bool> gTextureBindCache{false};
std::atomic<bool> gTextureBindCacheReady{false};
std::atomic<bool> gBufferBindCache{false};
std::atomic<bool> gBufferBindCacheReady{false};
std::atomic<bool> gVertexArrayBindCache{false};
std::atomic<bool> gVertexArrayBindCacheReady{false};
std::atomic<bool> gFramebufferBindCache{false};
std::atomic<bool> gFramebufferBindCacheReady{false};
std::atomic<bool> gPipelineStateCache{false};
std::atomic<bool> gPipelineStateCacheReady{false};
std::atomic<bool> gAutoOptimize{true};
std::atomic<bool> gManualVsyncOverride{false};
std::atomic<bool> gManualCacheOverride{false};
std::atomic<bool> gManualTextureCacheOverride{false};
std::atomic<bool> gManualBufferCacheOverride{false};
std::atomic<bool> gManualVertexArrayCacheOverride{false};
std::atomic<bool> gManualFramebufferCacheOverride{false};
std::mutex gDeviceProfileMutex;
optimizer::DeviceProfile gDeviceProfile;
std::atomic<std::uint64_t> gProgramCacheEpoch{1};
// The high 32 bits of the texture epoch mark full context/settings resets;
// the low 32 bits track texture-object deletion in shared contexts.
constexpr std::uint64_t kFullTextureCacheEpochStep = (std::uint64_t{1} << 32);
std::atomic<std::uint64_t> gTextureCacheEpoch{1};
std::atomic<std::uint64_t> gArrayBufferCacheEpoch{1};
std::atomic<std::uint64_t> gVertexArrayCacheEpoch{1};
std::atomic<std::uint64_t> gFramebufferCacheEpoch{1};
std::atomic<std::uint64_t> gCapabilityStateEpoch{1};
std::atomic<std::uint64_t> gSkippedProgramBinds{0};
std::atomic<std::uint64_t> gSkippedTextureCalls{0};
std::atomic<std::uint64_t> gSkippedBufferCalls{0};
std::atomic<std::uint64_t> gSkippedVertexArrayCalls{0};
std::atomic<std::uint64_t> gSkippedFramebufferCalls{0};
std::atomic<float> gFps{0.0f};
std::atomic<float> gFrameMilliseconds{0.0f};
std::atomic<bool> gTrackGlStats{false};

// Resolution scaling is deliberately opt-in. It changes the Android native
// buffer size for the game surface, leaving the display surface to scale the
// completed frame. The automatic controller only adjusts this when sustained
// frame-rate samples miss the configured target.
std::atomic<int> gRenderScalePercent{100};
std::atomic<int> gRenderScaleMinPercent{70};
std::atomic<int> gResolutionTargetFps{55};
std::atomic<bool> gAdaptiveResolution{false};
std::atomic<bool> gRenderScaleReady{false};
std::atomic<bool> gCatalystDetected{false};
std::atomic<bool> gAmpereDetected{false};
std::atomic<bool> gThermalAwareResolution{true};
std::atomic<bool> gThermalApiReady{false};
std::atomic<int> gThermalStatus{-1};
std::mutex gThermalMutex;
void *gThermalAcquireManager{};
void *gThermalReleaseManager{};
void *gThermalGetCurrentStatus{};
void *gThermalManager{};
std::mutex gWindowScaleMutex;
struct NativeWindowScaleState {
    int32_t width{};
    int32_t height{};
    int32_t format{};
    std::uint32_t surfaceReferences{};
};
std::unordered_map<ANativeWindow *, NativeWindowScaleState> gWindowScaleStates;
std::unordered_map<EGLSurface, ANativeWindow *> gSurfaceWindows;
thread_local bool tApplyingWindowScale = false;
void *gOriginalCreateWindowSurface{};
void *gOriginalDestroySurface{};
void *gOriginalSetBuffersGeometry{};

void bumpAllGlCacheEpochs() noexcept {
    gProgramCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    gTextureCacheEpoch.fetch_add(kFullTextureCacheEpochStep, std::memory_order_acq_rel);
    gArrayBufferCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    gVertexArrayCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    gFramebufferCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    gCapabilityStateEpoch.fetch_add(1, std::memory_order_acq_rel);
}

constexpr std::uint32_t kProgramBindCacheMask = 1u << 0;
constexpr std::uint32_t kTextureBindCacheMask = 1u << 1;
constexpr std::uint32_t kBufferBindCacheMask = 1u << 2;
constexpr std::uint32_t kVertexArrayBindCacheMask = 1u << 3;
constexpr std::uint32_t kFramebufferBindCacheMask = 1u << 4;
constexpr std::uint32_t kPipelineStateCacheMask = 1u << 5;
std::atomic<std::uint32_t> gActiveGlCacheMask{0};

void refreshActiveGlCacheMask() noexcept {
    std::uint32_t mask = 0;
    if (gModuleEnabled.load(std::memory_order_relaxed)) {
        if (gProgramBindCache.load(std::memory_order_relaxed) &&
            gProgramBindCacheReady.load(std::memory_order_acquire))
            mask |= kProgramBindCacheMask;
        if (gTextureBindCache.load(std::memory_order_relaxed) &&
            gTextureBindCacheReady.load(std::memory_order_acquire))
            mask |= kTextureBindCacheMask;
        if (gBufferBindCache.load(std::memory_order_relaxed) &&
            gBufferBindCacheReady.load(std::memory_order_acquire))
            mask |= kBufferBindCacheMask;
        if (gVertexArrayBindCache.load(std::memory_order_relaxed) &&
            gVertexArrayBindCacheReady.load(std::memory_order_acquire))
            mask |= kVertexArrayBindCacheMask;
        if (gFramebufferBindCache.load(std::memory_order_relaxed) &&
            gFramebufferBindCacheReady.load(std::memory_order_acquire))
            mask |= kFramebufferBindCacheMask;
        if (gPipelineStateCache.load(std::memory_order_relaxed) &&
            gPipelineStateCacheReady.load(std::memory_order_acquire))
            mask |= kPipelineStateCacheMask;
    }
    gActiveGlCacheMask.store(mask, std::memory_order_release);
}

bool glCacheEnabled(std::uint32_t bit) noexcept {
    return (gActiveGlCacheMask.load(std::memory_order_relaxed) & bit) != 0;
}

void refreshTrackGlStats() noexcept {
    const bool track = gModuleEnabled.load(std::memory_order_relaxed) &&
        gShowFps.load(std::memory_order_relaxed) &&
        gShowGlStats.load(std::memory_order_relaxed);
    gTrackGlStats.store(track, std::memory_order_relaxed);
}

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
void *gOriginalBindBuffer{};
void *gOriginalDeleteBuffers{};
void *gOriginalBindVertexArray{};
void *gOriginalDeleteVertexArrays{};
void *gOriginalBindFramebuffer{};
void *gOriginalDeleteFramebuffers{};
void *gOriginalEnable{};
void *gOriginalDisable{};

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

struct SimpleBindingCache {
    EGLContext context{EGL_NO_CONTEXT};
    GLuint value{};
    std::uint64_t epoch{};
    bool valid{};
};
struct FramebufferCache {
    EGLContext context{EGL_NO_CONTEXT};
    GLuint draw{};
    GLuint read{};
    std::uint64_t epoch{};
    bool valid{};
};
constexpr std::size_t kCapabilityStateCount = 8;
struct CapabilityStateCache {
    EGLContext context{EGL_NO_CONTEXT};
    std::uint64_t epoch{};
    std::array<bool, kCapabilityStateCount> enabled{};
    std::array<bool, kCapabilityStateCount> valid{};
};
thread_local SimpleBindingCache tArrayBufferCache;
thread_local SimpleBindingCache tVertexArrayCache;
thread_local FramebufferCache tFramebufferCache;
thread_local CapabilityStateCache tCapabilityStateCache;

thread_local EGLContext tCurrentEglContext{EGL_NO_CONTEXT};
thread_local EGLDisplay tCurrentDisplay{EGL_NO_DISPLAY};
thread_local EGLSurface tCurrentDrawSurface{EGL_NO_SURFACE};
thread_local EGLDisplay tIntervalDisplay{EGL_NO_DISPLAY};
thread_local EGLSurface tIntervalSurface{EGL_NO_SURFACE};
thread_local EGLint tRequestedSwapInterval{1};
thread_local EGLint tAppliedSwapInterval{std::numeric_limits<EGLint>::min()};
thread_local bool tHasRequestedSwapInterval{false};

void clearHudOverlay() {
    pl::modmenu::submitDrawCommands(
        ModuleId, std::span<const pl::modmenu::DrawCommand>{});
}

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

int32_t scaledDimension(int32_t value, int percent) noexcept {
    if (value <= 0) return value;
    int32_t scaled = static_cast<int32_t>(
        (static_cast<int64_t>(value) * std::clamp(percent, 50, 100) + 50) / 100);
    if (scaled > 1 && (scaled & 1) != 0) --scaled;
    return std::max<int32_t>(1, scaled);
}

bool renderCompanionPresent() noexcept {
    return gCatalystDetected.load(std::memory_order_relaxed) ||
           gAmpereDetected.load(std::memory_order_relaxed);
}

bool glStateCachingAllowed() noexcept {
    return !gArkeDetected.load(std::memory_order_relaxed) &&
           !renderCompanionPresent();
}

// The companion scan runs before the cache invalidation implementation below.
void invalidateGlStateCaches();

int applyNativeWindowGeometry(ANativeWindow *window, int32_t width,
                              int32_t height, int32_t format, int percent) noexcept {
    const auto original =
        functionFrom<NativeWindowSetBuffersGeometryFn>(gOriginalSetBuffersGeometry);
    if (!window || !original || width <= 0 || height <= 0) return -1;
    const int32_t scaledWidth = scaledDimension(width, percent);
    const int32_t scaledHeight = scaledDimension(height, percent);
    const bool previous = tApplyingWindowScale;
    tApplyingWindowScale = true;
    const int32_t result = original(window, scaledWidth, scaledHeight, format);
    tApplyingWindowScale = previous;
    return result;
}

bool trackNativeWindowForSurface(ANativeWindow *window) noexcept {
    if (!window || !gRenderScaleReady.load(std::memory_order_acquire)) return false;
    ANativeWindow_acquire(window);

    NativeWindowScaleState state;
    {
        std::lock_guard<std::mutex> lock(gWindowScaleMutex);
        auto it = gWindowScaleStates.find(window);
        if (it != gWindowScaleStates.end()) {
            ++it->second.surfaceReferences;
            state = it->second;
        } else {
            state.width = ANativeWindow_getWidth(window);
            state.height = ANativeWindow_getHeight(window);
            state.format = ANativeWindow_getFormat(window);
            state.surfaceReferences = 1;
            if (state.width <= 0 || state.height <= 0) {
                ANativeWindow_release(window);
                return false;
            }
            gWindowScaleStates.emplace(window, state);
        }
    }

    const int scale = renderCompanionPresent()
        ? 100 : gRenderScalePercent.load(std::memory_order_relaxed);
    if (scale < 100 &&
        applyNativeWindowGeometry(window, state.width, state.height,
                                  state.format, scale) != 0) {
        std::lock_guard<std::mutex> lock(gWindowScaleMutex);
        auto it = gWindowScaleStates.find(window);
        if (it != gWindowScaleStates.end()) {
            if (it->second.surfaceReferences > 0) --it->second.surfaceReferences;
            if (it->second.surfaceReferences == 0) gWindowScaleStates.erase(it);
        }
        ANativeWindow_release(window);
        return false;
    }
    return true;
}

void releaseNativeWindowForSurface(ANativeWindow *window) noexcept {
    if (!window) return;
    NativeWindowScaleState state;
    bool lastReference = false;
    {
        std::lock_guard<std::mutex> lock(gWindowScaleMutex);
        auto it = gWindowScaleStates.find(window);
        if (it != gWindowScaleStates.end()) {
            if (it->second.surfaceReferences > 0) --it->second.surfaceReferences;
            if (it->second.surfaceReferences == 0) {
                state = it->second;
                gWindowScaleStates.erase(it);
                lastReference = true;
            }
        }
    }
    if (lastReference) {
        applyNativeWindowGeometry(window, state.width, state.height, state.format, 100);
    }
    ANativeWindow_release(window);
}

void applyRenderScaleToTrackedWindows() noexcept {
    if (!gRenderScaleReady.load(std::memory_order_acquire)) return;
    std::vector<std::pair<ANativeWindow *, NativeWindowScaleState>> windows;
    {
        std::lock_guard<std::mutex> lock(gWindowScaleMutex);
        windows.reserve(gWindowScaleStates.size());
        for (const auto &[window, state] : gWindowScaleStates) {
            ANativeWindow_acquire(window);
            windows.emplace_back(window, state);
        }
    }

    const int scale = renderCompanionPresent()
        ? 100 : gRenderScalePercent.load(std::memory_order_relaxed);
    for (const auto &[window, state] : windows) {
        applyNativeWindowGeometry(window, state.width, state.height, state.format, scale);
        ANativeWindow_release(window);
    }
}

void setRenderScalePercent(int percent) noexcept {
    percent = std::clamp(percent, 50, 100);
    if (renderCompanionPresent()) percent = 100;
    gRenderScalePercent.store(percent, std::memory_order_relaxed);
    applyRenderScaleToTrackedWindows();
}

void initializeThermalApi(void *androidLibrary) noexcept {
    gThermalAcquireManager = androidLibrary
        ? dlsym(androidLibrary, "AThermal_acquireManager") : nullptr;
    gThermalReleaseManager = androidLibrary
        ? dlsym(androidLibrary, "AThermal_releaseManager") : nullptr;
    gThermalGetCurrentStatus = androidLibrary
        ? dlsym(androidLibrary, "AThermal_getCurrentThermalStatus") : nullptr;
    const bool ready = gThermalAcquireManager && gThermalReleaseManager &&
                       gThermalGetCurrentStatus;
    gThermalApiReady.store(ready, std::memory_order_release);
    if (!ready) gThermalStatus.store(-1, std::memory_order_relaxed);
}

void releaseThermalManager() noexcept {
    std::lock_guard<std::mutex> lock(gThermalMutex);
    const auto release = functionFrom<ThermalReleaseManagerFn>(gThermalReleaseManager);
    if (gThermalManager && release) release(gThermalManager);
    gThermalManager = nullptr;
    gThermalStatus.store(-1, std::memory_order_relaxed);
}

int queryThermalStatus() noexcept {
    if (!gThermalApiReady.load(std::memory_order_acquire)) return -1;
    const auto acquire = functionFrom<ThermalAcquireManagerFn>(gThermalAcquireManager);
    const auto getStatus = functionFrom<ThermalGetCurrentStatusFn>(gThermalGetCurrentStatus);
    if (!acquire || !getStatus) return -1;

    std::lock_guard<std::mutex> lock(gThermalMutex);
    if (!gThermalManager) gThermalManager = acquire();
    if (!gThermalManager) return -1;
    const int status = getStatus(gThermalManager);
    if (status < 0 || status > 6) return -1;
    gThermalStatus.store(status, std::memory_order_relaxed);
    return status;
}

const char *thermalStatusName(int status) noexcept {
    switch (status) {
        case 0: return "none";
        case 1: return "light";
        case 2: return "moderate";
        case 3: return "severe";
        case 4: return "critical";
        case 5: return "emergency";
        case 6: return "shutdown";
        default: return "unsupported";
    }
}

void updateAdaptiveResolution(float fps) noexcept {
    static int lowFrameWindows = 0;
    static int highFrameWindows = 0;
    if (!gAdaptiveResolution.load(std::memory_order_relaxed) ||
        !gRenderScaleReady.load(std::memory_order_acquire) ||
        renderCompanionPresent() || fps <= 0.0f) {
        lowFrameWindows = 0;
        highFrameWindows = 0;
        return;
    }

    const int target = std::clamp(gResolutionTargetFps.load(std::memory_order_relaxed), 30, 60);
    const int current = gRenderScalePercent.load(std::memory_order_relaxed);
    const int minimum = std::clamp(gRenderScaleMinPercent.load(std::memory_order_relaxed), 50, 90);
    const int thermalStatus = gThermalAwareResolution.load(std::memory_order_relaxed)
        ? queryThermalStatus() : -1;
    if (thermalStatus >= 4) {
        lowFrameWindows = highFrameWindows = 0;
        setRenderScalePercent(minimum);
        return;
    }
    if (thermalStatus == 3) {
        lowFrameWindows = highFrameWindows = 0;
        setRenderScalePercent(std::max(minimum, current - 5));
        return;
    }
    if (thermalStatus == 2) highFrameWindows = 0;
    if (fps < static_cast<float>(target - 3) || thermalStatus == 2) {
        ++lowFrameWindows;
        highFrameWindows = 0;
    } else if (fps > static_cast<float>(target + 5)) {
        ++highFrameWindows;
        lowFrameWindows = 0;
    } else {
        lowFrameWindows = 0;
        highFrameWindows = 0;
    }

    if (lowFrameWindows >= 2 && current > minimum) {
        lowFrameWindows = 0;
        setRenderScalePercent(std::max(minimum, current - 5));
    } else if (highFrameWindows >= 4 && current < 100) {
        highFrameWindows = 0;
        setRenderScalePercent(std::min(100, current + 2));
    }
}

void detectRenderCompanions(const std::filesystem::path &modsDirectory,
                            const std::filesystem::path &ownDirectory) {
    bool catalyst = false;
    bool ampere = false;

    const auto inspectNameOrManifest = [&](std::string_view rawText) {
        std::string text(rawText);
        std::transform(text.begin(), text.end(), text.begin(),
                       [](unsigned char character) {
                           return static_cast<char>(std::tolower(character));
                       });
        catalyst = catalyst || text.find("catalyst") != std::string::npos;
        ampere = ampere ||
            text.find("amperelite") != std::string::npos ||
            (text.find("ampere") != std::string::npos &&
             text.find("lite") != std::string::npos);
    };

    // Check each sibling mod's folder name, manifest, and nested library names.
    std::error_code directoryError;
    for (std::filesystem::directory_iterator it(modsDirectory, directoryError), end;
         !directoryError && it != end; it.increment(directoryError)) {
        std::error_code entryError;
        if (!it->is_directory(entryError) || it->path() == ownDirectory) continue;
        inspectNameOrManifest(it->path().filename().string());

        std::ifstream manifest(it->path() / "manifest.json");
        if (manifest) {
            const std::string contents((std::istreambuf_iterator<char>(manifest)),
                                       std::istreambuf_iterator<char>());
            inspectNameOrManifest(contents);
        }

        std::error_code nestedError;
        for (std::filesystem::recursive_directory_iterator nested(
                 it->path(), std::filesystem::directory_options::skip_permission_denied,
                 nestedError), nestedEnd;
             !nestedError && nested != nestedEnd; nested.increment(nestedError)) {
            std::error_code fileError;
            if (nested->is_regular_file(fileError)) {
                inspectNameOrManifest(nested->path().filename().string());
            }
        }
    }

    // Recognize already-loaded companion libraries even when package metadata
    // uses a generic folder or manifest name.
    std::ifstream processMaps("/proc/self/maps");
    std::string mapLine;
    while (std::getline(processMaps, mapLine)) {
        inspectNameOrManifest(mapLine);
    }

    gCatalystDetected.store(catalyst, std::memory_order_relaxed);
    gAmpereDetected.store(ampere, std::memory_order_relaxed);
    if (catalyst || ampere) {
        // Never compete with either companion for surface size, VSync policy,
        // or GL state-cache hooks.
        gAdaptiveResolution.store(false, std::memory_order_relaxed);
        gRenderScalePercent.store(100, std::memory_order_relaxed);
        gRenderScaleReady.store(false, std::memory_order_release);
        gDisableVsync.store(false, std::memory_order_relaxed);
        gProgramBindCache.store(false, std::memory_order_relaxed);
        gTextureBindCache.store(false, std::memory_order_relaxed);
        gBufferBindCache.store(false, std::memory_order_relaxed);
        gVertexArrayBindCache.store(false, std::memory_order_relaxed);
        gFramebufferBindCache.store(false, std::memory_order_relaxed);
        gPipelineStateCache.store(false, std::memory_order_relaxed);
        refreshActiveGlCacheMask();
        refreshTrackGlStats();
        invalidateGlStateCaches();
    }
}

EGLSurface createWindowSurfaceDetour(EGLDisplay display, EGLConfig config,
                                     EGLNativeWindowType nativeWindow,
                                     const EGLint *attributes) {
    const auto original =
        functionFrom<EglCreateWindowSurfaceFn>(gOriginalCreateWindowSurface);
    if (!original) return EGL_NO_SURFACE;

    auto *window = reinterpret_cast<ANativeWindow *>(nativeWindow);
    const bool tracked = trackNativeWindowForSurface(window);
    const EGLSurface surface = original(display, config, nativeWindow, attributes);
    if (surface != EGL_NO_SURFACE && tracked) {
        std::lock_guard<std::mutex> lock(gWindowScaleMutex);
        gSurfaceWindows[surface] = window;
    } else if (tracked) {
        releaseNativeWindowForSurface(window);
    }
    return surface;
}

EGLBoolean destroySurfaceDetour(EGLDisplay display, EGLSurface surface) {
    const auto original = functionFrom<EglDestroySurfaceFn>(gOriginalDestroySurface);
    if (!original) return EGL_FALSE;
    const EGLBoolean result = original(display, surface);
    if (result == EGL_TRUE) {
        ANativeWindow *window = nullptr;
        {
            std::lock_guard<std::mutex> lock(gWindowScaleMutex);
            const auto it = gSurfaceWindows.find(surface);
            if (it != gSurfaceWindows.end()) {
                window = it->second;
                gSurfaceWindows.erase(it);
            }
        }
        if (window) releaseNativeWindowForSurface(window);
    }
    return result;
}

int32_t setBuffersGeometryDetour(ANativeWindow *window, int32_t width,
                                 int32_t height, int32_t format) {
    const auto original =
        functionFrom<NativeWindowSetBuffersGeometryFn>(gOriginalSetBuffersGeometry);
    if (!original) return -1;
    if (tApplyingWindowScale || !window ||
        !gRenderScaleReady.load(std::memory_order_acquire)) {
        return original(window, width, height, format);
    }

    NativeWindowScaleState state;
    {
        std::lock_guard<std::mutex> lock(gWindowScaleMutex);
        const auto it = gWindowScaleStates.find(window);
        if (it == gWindowScaleStates.end()) return original(window, width, height, format);
        state = it->second;
    }

    const int32_t baseWidth = width > 0 ? width : state.width;
    const int32_t baseHeight = height > 0 ? height : state.height;
    const int32_t baseFormat = format != 0 ? format : state.format;
    const int scale = renderCompanionPresent()
        ? 100 : gRenderScalePercent.load(std::memory_order_relaxed);
    const int32_t result = applyNativeWindowGeometry(
        window, baseWidth, baseHeight, baseFormat, scale);
    if (result == 0 && (width > 0 || height > 0 || format != 0)) {
        std::lock_guard<std::mutex> lock(gWindowScaleMutex);
        auto it = gWindowScaleStates.find(window);
        if (it != gWindowScaleStates.end()) {
            if (width > 0) it->second.width = width;
            if (height > 0) it->second.height = height;
            if (format != 0) it->second.format = format;
        }
    }
    return result;
}

void releaseAllTrackedWindows() noexcept {
    std::vector<std::pair<ANativeWindow *, NativeWindowScaleState>> windows;
    std::vector<ANativeWindow *> references;
    {
        std::lock_guard<std::mutex> lock(gWindowScaleMutex);
        windows.reserve(gWindowScaleStates.size());
        references.reserve(gSurfaceWindows.size());
        for (const auto &[window, state] : gWindowScaleStates) {
            windows.emplace_back(window, state);
        }
        for (const auto &[surface, window] : gSurfaceWindows) {
            (void)surface;
            references.push_back(window);
        }
        gWindowScaleStates.clear();
        gSurfaceWindows.clear();
    }
    for (const auto &[window, state] : windows) {
        applyNativeWindowGeometry(window, state.width, state.height, state.format, 100);
    }
    for (auto *window : references) ANativeWindow_release(window);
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
            bumpAllGlCacheEpochs();
            tProgramCache.valid = false;
            tCapabilityStateCache.context = context;
            tCapabilityStateCache.valid.fill(false);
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
        bumpAllGlCacheEpochs();
        if (tProgramCache.context == context) tProgramCache.valid = false;
        if (tCapabilityStateCache.context == context)
            tCapabilityStateCache.valid.fill(false);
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

EGLContext trackedCurrentContext() {
    if (tCurrentEglContext != EGL_NO_CONTEXT) return tCurrentEglContext;
    const EGLContext current = eglGetCurrentContext();
    if (current != EGL_NO_CONTEXT) tCurrentEglContext = current;
    return current;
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
    return glCacheEnabled(kTextureBindCacheMask);
}
void resetTextureCacheForCurrentContext() {
    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tTextureCache.contextValid = false;
        tTextureCache.activeUnitValid = false;
        return;
    }

    // One atomic epoch load covers both full context/settings invalidation and
    // texture-object deletion. Object-only changes occupy the low 32 bits.
    const std::uint64_t epoch = gTextureCacheEpoch.load(std::memory_order_acquire);
    const bool sameContext = tTextureCache.contextValid &&
                             tTextureCache.context == context;
    if (sameContext && tTextureCache.epoch == epoch) return;

    const bool objectOnlyInvalidation = sameContext &&
        ((tTextureCache.epoch >> 32) == (epoch >> 32));
    for (auto &unit : tTextureCache.valid) unit.fill(false);
    tTextureCache.context = context;
    tTextureCache.epoch = epoch;
    tTextureCache.contextValid = true;

    // Texture deletion unbinds deleted names, but does not change the active
    // unit or the device's unit limit. Keep that metadata for this fast path.
    if (objectOnlyInvalidation) return;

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

// Keep object-list scans strictly bounded. Large deletion batches invalidate
// only their cache category in O(1), while tiny batches preserve other bindings.
constexpr GLsizei kMaxScannedDeleteBatch = 4;
bool containsDeletedObject(GLsizei count, const GLuint *objects, GLuint object) noexcept {
    if (object == 0 || count <= 0 || count > kMaxScannedDeleteBatch || objects == nullptr)
        return false;
    return std::find(objects, objects + count, object) != objects + count;
}

void activeTextureDetour(GLenum texture) {
    const auto original = functionFrom<GlActiveTextureFn>(gOriginalActiveTexture);
    if (!original) return;
    if (!textureCacheRequested()) { original(texture); return; }
    resetTextureCacheForCurrentContext();
    if (!tTextureCache.contextValid || tTextureCache.maxUnits <= 0 || texture < GL_TEXTURE0) {
        tTextureCache.activeUnitValid = false; original(texture); return;
    }
    const auto unit = static_cast<unsigned int>(texture - GL_TEXTURE0);
    if (unit >= static_cast<unsigned int>(tTextureCache.maxUnits)) {
        tTextureCache.activeUnitValid = false; original(texture); return;
    }
    if (tTextureCache.activeUnitValid && tTextureCache.activeUnit == unit) {
        if (gTrackGlStats.load(std::memory_order_relaxed)) gSkippedTextureCalls.fetch_add(1, std::memory_order_relaxed); return;
    }
    original(texture);
    tTextureCache.activeUnit = unit;
    tTextureCache.activeUnitValid = true;
}
void bindTextureDetour(GLenum target, GLuint texture) {
    const auto original = functionFrom<GlBindTextureFn>(gOriginalBindTexture);
    if (!original) return;
    if (!textureCacheRequested()) { original(target, texture); return; }
    const int targetIndex = textureTargetIndex(target);
    if (targetIndex < 0) { original(target, texture); return; }
    resetTextureCacheForCurrentContext();
    if (!tTextureCache.contextValid || !tTextureCache.activeUnitValid ||
        tTextureCache.activeUnit >= kTextureUnitCacheSize) { original(target, texture); return; }
    const auto unit = static_cast<std::size_t>(tTextureCache.activeUnit);
    const auto targetSlot = static_cast<std::size_t>(targetIndex);
    if (tTextureCache.valid[unit][targetSlot] && tTextureCache.bindings[unit][targetSlot] == texture) {
        if (gTrackGlStats.load(std::memory_order_relaxed)) gSkippedTextureCalls.fetch_add(1, std::memory_order_relaxed); return;
    }
    original(target, texture);
    tTextureCache.bindings[unit][targetSlot] = texture;
    tTextureCache.valid[unit][targetSlot] = true;
}
void deleteTexturesDetour(GLsizei count, const GLuint *textures) {
    const auto original = functionFrom<GlDeleteTexturesFn>(gOriginalDeleteTextures);
    if (!original) return;
    original(count, textures);
    if (count <= 0 || textures == nullptr) return;

    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) return;
    const std::uint64_t epoch =
        gTextureCacheEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;

    // Invalidate texture bindings in O(cache-size), without searching each
    // entry against the deletion list. Other GL cache categories stay untouched.
    if (!tTextureCache.contextValid || tTextureCache.context != context) return;
    for (auto &unit : tTextureCache.valid) unit.fill(false);
    tTextureCache.epoch = epoch;
}

bool resetSimpleBindingCache(SimpleBindingCache &cache, GLenum bindingQuery,
                             const std::atomic<std::uint64_t> &cacheEpochSource) {
    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        cache.valid = false;
        return false;
    }
    const std::uint64_t epoch = cacheEpochSource.load(std::memory_order_acquire);
    if (cache.valid && cache.context == context && cache.epoch == epoch) return true;
    GLint binding = 0;
    glGetIntegerv(bindingQuery, &binding);
    cache.context = context;
    cache.value = static_cast<GLuint>(binding);
    cache.epoch = epoch;
    cache.valid = true;
    return true;
}

bool resetFramebufferCache() {
    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tFramebufferCache.valid = false;
        return false;
    }
    const std::uint64_t epoch = gFramebufferCacheEpoch.load(std::memory_order_acquire);
    if (tFramebufferCache.valid && tFramebufferCache.context == context &&
        tFramebufferCache.epoch == epoch) return true;
    GLint draw = 0;
    GLint read = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    tFramebufferCache.context = context;
    tFramebufferCache.draw = static_cast<GLuint>(draw);
    tFramebufferCache.read = static_cast<GLuint>(read);
    tFramebufferCache.epoch = epoch;
    tFramebufferCache.valid = true;
    return true;
}

void invalidateGlStateCaches() {
    bumpAllGlCacheEpochs();
    tProgramCache.valid = false;
    invalidateTextureCache();
    tArrayBufferCache.valid = false;
    tVertexArrayCache.valid = false;
    tFramebufferCache.valid = false;
    tCapabilityStateCache.valid.fill(false);
}

bool bufferCacheRequested() {
    return glCacheEnabled(kBufferBindCacheMask);
}
void bindBufferDetour(GLenum target, GLuint buffer) {
    const auto original = functionFrom<GlBindBufferFn>(gOriginalBindBuffer);
    if (!original) return;
    if (target != GL_ARRAY_BUFFER) { original(target, buffer); return; }
    if (!bufferCacheRequested()) {
        original(target, buffer);
        return;
    }
    if (!resetSimpleBindingCache(tArrayBufferCache, GL_ARRAY_BUFFER_BINDING,
                                 gArrayBufferCacheEpoch)) {
        original(target, buffer);
        return;
    }
    if (tArrayBufferCache.value == buffer) {
        if (gTrackGlStats.load(std::memory_order_relaxed)) gSkippedBufferCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(target, buffer);
    tArrayBufferCache.value = buffer;
    tArrayBufferCache.valid = true;
}
void deleteBuffersDetour(GLsizei count, const GLuint *buffers) {
    const auto original = functionFrom<GlDeleteBuffersFn>(gOriginalDeleteBuffers);
    if (!original) return;
    original(count, buffers);
    if (count <= 0 || buffers == nullptr) return;

    // Chunk cleanup can delete thousands of buffers at once. Scan only tiny
    // batches; larger batches invalidate this category without a linear walk.
    const EGLContext context = trackedCurrentContext();
    const std::uint64_t epoch =
        gArrayBufferCacheEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (context != EGL_NO_CONTEXT && tArrayBufferCache.context == context &&
        tArrayBufferCache.valid) {
        tArrayBufferCache.epoch = epoch;
        if (count <= kMaxScannedDeleteBatch) {
            if (containsDeletedObject(count, buffers, tArrayBufferCache.value))
                tArrayBufferCache.value = 0;
        } else {
            tArrayBufferCache.valid = false;
        }
    }
}

bool vertexArrayCacheRequested() {
    return glCacheEnabled(kVertexArrayBindCacheMask);
}
void bindVertexArrayDetour(GLuint array) {
    const auto original = functionFrom<GlBindVertexArrayFn>(gOriginalBindVertexArray);
    if (!original) return;
    if (!vertexArrayCacheRequested()) {
        original(array);
        return;
    }
    if (!resetSimpleBindingCache(tVertexArrayCache, GL_VERTEX_ARRAY_BINDING,
                                 gVertexArrayCacheEpoch)) {
        original(array);
        return;
    }
    if (tVertexArrayCache.value == array) {
        if (gTrackGlStats.load(std::memory_order_relaxed)) gSkippedVertexArrayCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(array);
    tVertexArrayCache.value = array;
    tVertexArrayCache.valid = true;
}
void deleteVertexArraysDetour(GLsizei count, const GLuint *arrays) {
    const auto original = functionFrom<GlDeleteVertexArraysFn>(gOriginalDeleteVertexArrays);
    if (!original) return;
    original(count, arrays);
    if (count <= 0 || arrays == nullptr) return;

    // VAO retirement may be batched with chunk-resource cleanup. Keep any
    // membership check bounded to a few names; large batches invalidate O(1).
    const EGLContext context = trackedCurrentContext();
    const std::uint64_t epoch =
        gVertexArrayCacheEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (context != EGL_NO_CONTEXT && tVertexArrayCache.context == context &&
        tVertexArrayCache.valid) {
        tVertexArrayCache.epoch = epoch;
        if (count <= kMaxScannedDeleteBatch) {
            if (containsDeletedObject(count, arrays, tVertexArrayCache.value))
                tVertexArrayCache.value = 0;
        } else {
            tVertexArrayCache.valid = false;
        }
    }
}

bool framebufferCacheRequested() {
    return glCacheEnabled(kFramebufferBindCacheMask);
}
void bindFramebufferDetour(GLenum target, GLuint framebuffer) {
    const auto original = functionFrom<GlBindFramebufferFn>(gOriginalBindFramebuffer);
    if (!original) return;
    if (target != GL_FRAMEBUFFER && target != GL_DRAW_FRAMEBUFFER &&
        target != GL_READ_FRAMEBUFFER) {
        original(target, framebuffer);
        return;
    }
    if (!framebufferCacheRequested()) {
        original(target, framebuffer);
        return;
    }
    if (!resetFramebufferCache()) {
        original(target, framebuffer);
        return;
    }
    bool redundant = false;
    if (target == GL_FRAMEBUFFER) {
        redundant = tFramebufferCache.draw == framebuffer &&
                    tFramebufferCache.read == framebuffer;
    } else if (target == GL_DRAW_FRAMEBUFFER) {
        redundant = tFramebufferCache.draw == framebuffer;
    } else {
        redundant = tFramebufferCache.read == framebuffer;
    }
    if (redundant) {
        if (gTrackGlStats.load(std::memory_order_relaxed)) gSkippedFramebufferCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(target, framebuffer);
    if (target == GL_FRAMEBUFFER) {
        tFramebufferCache.draw = framebuffer;
        tFramebufferCache.read = framebuffer;
    } else if (target == GL_DRAW_FRAMEBUFFER) {
        tFramebufferCache.draw = framebuffer;
    } else {
        tFramebufferCache.read = framebuffer;
    }
    tFramebufferCache.valid = true;
}
void deleteFramebuffersDetour(GLsizei count, const GLuint *framebuffers) {
    const auto original = functionFrom<GlDeleteFramebuffersFn>(gOriginalDeleteFramebuffers);
    if (!original) return;
    original(count, framebuffers);
    if (count <= 0 || framebuffers == nullptr) return;

    // Preserve the cache for tiny batches that do not contain its bindings.
    // A large batch invalidates the framebuffer cache without scanning names.
    const EGLContext context = trackedCurrentContext();
    const std::uint64_t epoch =
        gFramebufferCacheEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (context != EGL_NO_CONTEXT && tFramebufferCache.context == context &&
        tFramebufferCache.valid) {
        tFramebufferCache.epoch = epoch;
        if (count <= kMaxScannedDeleteBatch) {
            if (containsDeletedObject(count, framebuffers, tFramebufferCache.draw))
                tFramebufferCache.draw = 0;
            if (containsDeletedObject(count, framebuffers, tFramebufferCache.read))
                tFramebufferCache.read = 0;
        } else {
            tFramebufferCache.valid = false;
        }
    }
}

int capabilityStateIndex(GLenum capability) noexcept {
    switch (capability) {
        case GL_CULL_FACE: return 0;
        case GL_DEPTH_TEST: return 1;
        case GL_DITHER: return 2;
        case GL_POLYGON_OFFSET_FILL: return 3;
        case GL_SAMPLE_ALPHA_TO_COVERAGE: return 4;
        case GL_SAMPLE_COVERAGE: return 5;
        case GL_STENCIL_TEST: return 6;
        case GL_RASTERIZER_DISCARD: return 7;
        default: return -1;
    }
}

bool pipelineStateCacheRequested() noexcept {
    return glCacheEnabled(kPipelineStateCacheMask);
}

bool resetCapabilityStateCache() noexcept {
    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tCapabilityStateCache.context = EGL_NO_CONTEXT;
        tCapabilityStateCache.epoch = gCapabilityStateEpoch.load(std::memory_order_acquire);
        tCapabilityStateCache.valid.fill(false);
        return false;
    }
    const std::uint64_t epoch = gCapabilityStateEpoch.load(std::memory_order_acquire);
    if (tCapabilityStateCache.context != context || tCapabilityStateCache.epoch != epoch) {
        tCapabilityStateCache.context = context;
        tCapabilityStateCache.epoch = epoch;
        tCapabilityStateCache.valid.fill(false);
    }
    return true;
}

void enableDetour(GLenum capability) {
    const auto original = functionFrom<GlEnableFn>(gOriginalEnable);
    if (!original) return;
    const int index = capabilityStateIndex(capability);
    if (!pipelineStateCacheRequested() || index < 0 || !resetCapabilityStateCache()) {
        original(capability);
        return;
    }
    const auto slot = static_cast<std::size_t>(index);
    if (tCapabilityStateCache.valid[slot] && tCapabilityStateCache.enabled[slot]) return;
    original(capability);
    tCapabilityStateCache.enabled[slot] = true;
    tCapabilityStateCache.valid[slot] = true;
}

void disableDetour(GLenum capability) {
    const auto original = functionFrom<GlDisableFn>(gOriginalDisable);
    if (!original) return;
    const int index = capabilityStateIndex(capability);
    if (!pipelineStateCacheRequested() || index < 0 || !resetCapabilityStateCache()) {
        original(capability);
        return;
    }
    const auto slot = static_cast<std::size_t>(index);
    if (tCapabilityStateCache.valid[slot] && !tCapabilityStateCache.enabled[slot]) return;
    original(capability);
    tCapabilityStateCache.enabled[slot] = false;
    tCapabilityStateCache.valid[slot] = true;
}

void useProgramDetour(GLuint program) {
    const auto original = functionFrom<GlUseProgramFn>(gOriginalUseProgram);
    if (!original) return;

    const bool cacheEnabled = glCacheEnabled(kProgramBindCacheMask);
    if (!cacheEnabled) {
        original(program);
        return;
    }

    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tProgramCache.valid = false;
        original(program);
        return;
    }

    const std::uint64_t epoch = gProgramCacheEpoch.load(std::memory_order_relaxed);
    if (tProgramCache.valid && tProgramCache.context == context &&
        tProgramCache.epoch == epoch && tProgramCache.program == program) {
        if (gTrackGlStats.load(std::memory_order_relaxed)) gSkippedProgramBinds.fetch_add(1, std::memory_order_relaxed);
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

    // Linking/deleting affects program bindings across shared contexts, but
    // must not flush unrelated texture, buffer, VAO or framebuffer caches.
    gProgramCacheEpoch.fetch_add(1, std::memory_order_relaxed);
    tProgramCache.valid = false;
}

void linkProgramDetour(GLuint program) {
    const auto original = functionFrom<GlLinkProgramFn>(gOriginalLinkProgram);
    if (original) original(program);

    // Linking can change a program's executable in every shared context.
    // Invalidate only the program cache, not unrelated graphics-state caches.
    gProgramCacheEpoch.fetch_add(1, std::memory_order_relaxed);
    tProgramCache.valid = false;
}

void onModuleToggle(std::string_view, bool enabled) {
    gModuleEnabled.store(enabled, std::memory_order_relaxed);
    if (!enabled) {
        gAdaptiveResolution.store(false, std::memory_order_relaxed);
        setRenderScalePercent(100);
    }
    refreshActiveGlCacheMask();
    refreshTrackGlStats();
    invalidateGlStateCaches();
    if (!enabled) clearHudOverlay();
}

void refreshSettingsSchema();

void applyAutomaticProfile() {
    optimizer::DeviceProfile profile = optimizer::scanDevice();
    {
        std::lock_guard<std::mutex> lock(gDeviceProfileMutex);
        gDeviceProfile = profile;
    }

    if (gAutoOptimize.load(std::memory_order_relaxed)) {
        const bool rendererCompatible =
            glStateCachingAllowed() &&
            gStateCallCulling.load(std::memory_order_relaxed);
        const bool performanceCapable = rendererCompatible &&
            (profile.tier == optimizer::Tier::Balanced ||
             profile.tier == optimizer::Tier::High);
        const bool maximumFps = profile.tier == optimizer::Tier::High &&
            !renderCompanionPresent();
        if (!gManualCacheOverride.load(std::memory_order_relaxed)) {
            gProgramBindCache.store(performanceCapable && gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        if (!gManualTextureCacheOverride.load(std::memory_order_relaxed)) {
            gTextureBindCache.store(performanceCapable && gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        if (!gManualBufferCacheOverride.load(std::memory_order_relaxed)) {
            gBufferBindCache.store(performanceCapable && gBufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        if (!gManualVertexArrayCacheOverride.load(std::memory_order_relaxed)) {
            gVertexArrayBindCache.store(performanceCapable && gVertexArrayBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        if (!gManualFramebufferCacheOverride.load(std::memory_order_relaxed)) {
            gFramebufferBindCache.store(performanceCapable && gFramebufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        if (!gManualVsyncOverride.load(std::memory_order_relaxed)) {
            gDisableVsync.store(maximumFps, std::memory_order_relaxed);
        }
        gPipelineStateCache.store(performanceCapable &&
            gPipelineStateCacheReady.load(std::memory_order_acquire),
            std::memory_order_relaxed);
    }

    refreshActiveGlCacheMask();
    refreshTrackGlStats();
    invalidateGlStateCaches();
    // Schema refreshes during a live settings interaction reset toggle
    // presentation on some launcher versions. Runtime state is authoritative.
}

void onConfigChanged(std::string_view, std::string_view key,
                     std::string_view value) {
    const bool enabled = parseBool(value);
    if (key == "show_fps") {
        gShowFps.store(enabled, std::memory_order_relaxed);
        if (!enabled) clearHudOverlay();
    } else if (key == "show_gl_stats") {
        gShowGlStats.store(enabled, std::memory_order_relaxed);
    } else if (key == "hud_refresh_ms") {
        try {
            const int refreshMs = std::stoi(std::string(value));
            gHudRefreshMs.store(std::clamp(refreshMs, 250, 2000),
                                std::memory_order_relaxed);
        } catch (...) {
            // Ignore malformed UI values and keep the last valid interval.
        }
    } else if (key == "render_scale_percent") {
        try {
            const int percent = std::clamp(std::stoi(std::string(value)), 50, 100);
            gAdaptiveResolution.store(false, std::memory_order_relaxed);
            setRenderScalePercent(percent);
        } catch (...) {
            // Ignore malformed values and keep the last valid render scale.
        }
    } else if (key == "adaptive_resolution") {
        gAdaptiveResolution.store(enabled && gRenderScaleReady.load(std::memory_order_acquire) &&
            !renderCompanionPresent(), std::memory_order_relaxed);
    } else if (key == "thermal_aware_resolution") {
        gThermalAwareResolution.store(enabled, std::memory_order_relaxed);
        if (!enabled) gThermalStatus.store(-1, std::memory_order_relaxed);
    } else if (key == "resolution_target_fps") {
        try {
            gResolutionTargetFps.store(
                std::clamp(std::stoi(std::string(value)), 30, 60),
                std::memory_order_relaxed);
        } catch (...) {
            // Keep the last valid target.
        }
    } else if (key == "resolution_min_percent") {
        try {
            const int minimum = std::clamp(std::stoi(std::string(value)), 50, 90);
            gRenderScaleMinPercent.store(minimum, std::memory_order_relaxed);
            const int current = gRenderScalePercent.load(std::memory_order_relaxed);
            if (current < minimum) setRenderScalePercent(minimum);
        } catch (...) {
            // Keep the last valid minimum.
        }
    } else if (key == "state_call_culling") {
        gStateCallCulling.store(enabled, std::memory_order_relaxed);
        gManualCacheOverride.store(true, std::memory_order_relaxed);
        gManualTextureCacheOverride.store(true, std::memory_order_relaxed);
        gManualBufferCacheOverride.store(true, std::memory_order_relaxed);
        gManualVertexArrayCacheOverride.store(true, std::memory_order_relaxed);
        gManualFramebufferCacheOverride.store(true, std::memory_order_relaxed);
        const bool allowed = enabled && glStateCachingAllowed();
        gProgramBindCache.store(allowed && gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gTextureBindCache.store(allowed && gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gBufferBindCache.store(allowed && gBufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gVertexArrayBindCache.store(allowed && gVertexArrayBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gFramebufferBindCache.store(allowed && gFramebufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gPipelineStateCache.store(allowed && gPipelineStateCacheReady.load(std::memory_order_acquire),
                                  std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "disable_vsync") {
        gManualVsyncOverride.store(true, std::memory_order_relaxed);
        gDisableVsync.store(enabled && !renderCompanionPresent(),
                            std::memory_order_relaxed);
    } else if (key == "program_bind_cache") {
        gManualCacheOverride.store(true, std::memory_order_relaxed);
        gProgramBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            glStateCachingAllowed() &&
            gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "texture_bind_cache") {
        gManualTextureCacheOverride.store(true, std::memory_order_relaxed);
        gTextureBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            glStateCachingAllowed() &&
            gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "buffer_bind_cache") {
        gManualBufferCacheOverride.store(true, std::memory_order_relaxed);
        gBufferBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            glStateCachingAllowed() &&
            gBufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "vertex_array_bind_cache") {
        gManualVertexArrayCacheOverride.store(true, std::memory_order_relaxed);
        gVertexArrayBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            glStateCachingAllowed() &&
            gVertexArrayBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "framebuffer_bind_cache") {
        gManualFramebufferCacheOverride.store(true, std::memory_order_relaxed);
        gFramebufferBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            glStateCachingAllowed() &&
            gFramebufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "auto_optimize") {
        gAutoOptimize.store(enabled, std::memory_order_relaxed);
        if (enabled) applyAutomaticProfile();
        else {
            refreshActiveGlCacheMask();
            refreshTrackGlStats();
        }
        return;
    } else if (key == "scan_device") {
        applyAutomaticProfile();
        return;
    } else if (key == "reset_manual_overrides") {
        gManualVsyncOverride.store(false, std::memory_order_relaxed);
        gManualCacheOverride.store(false, std::memory_order_relaxed);
        gManualTextureCacheOverride.store(false, std::memory_order_relaxed);
        gManualBufferCacheOverride.store(false, std::memory_order_relaxed);
        gManualVertexArrayCacheOverride.store(false, std::memory_order_relaxed);
        gManualFramebufferCacheOverride.store(false, std::memory_order_relaxed);
        gAdaptiveResolution.store(false, std::memory_order_relaxed);
        gRenderScaleMinPercent.store(70, std::memory_order_relaxed);
        gResolutionTargetFps.store(55, std::memory_order_relaxed);
        setRenderScalePercent(100);
        gStateCallCulling.store(true, std::memory_order_relaxed);
        if (gAutoOptimize.load(std::memory_order_relaxed)) {
            applyAutomaticProfile();
        } else {
            gDisableVsync.store(false, std::memory_order_relaxed);
            gProgramBindCache.store(false, std::memory_order_relaxed);
            gTextureBindCache.store(false, std::memory_order_relaxed);
            gBufferBindCache.store(false, std::memory_order_relaxed);
            gVertexArrayBindCache.store(false, std::memory_order_relaxed);
            gFramebufferBindCache.store(false, std::memory_order_relaxed);
            gPipelineStateCache.store(false, std::memory_order_relaxed);
            refreshActiveGlCacheMask();
            invalidateGlStateCaches();
            refreshSettingsSchema();
        }
        return;
    }
    refreshActiveGlCacheMask();
    refreshTrackGlStats();
    // Do not rebuild the Mod Menu schema after ordinary toggle changes.
    // Replacing the schema while the screen is open resets the UI controls
    // to their defaults on some LeviLauncher versions, making enabled
    // modules appear to turn themselves off when navigating between screens.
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
          .category("graphics", "Graphics optimizations",
                    "Controls redundant graphics-state calls. Entity visibility culling is not exposed by the current safe hooks.")
          .category("hud", "HUD / UI optimizations",
                    "Shared GL state caching can reduce repeated state setup in HUD and menus as well as the rest of the renderer. It does not skip HUD widgets or redraws.")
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
        (gManualTextureCacheOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic") +
        " | Buffer cache: " +
        (gManualBufferCacheOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic") +
        " | VAO cache: " +
        (gManualVertexArrayCacheOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic") +
        " | FBO cache: " +
        (gManualFramebufferCacheOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic");
    addInfoNode(schema, "override_status", "automatic", "Control status",
                overrideStatus);

    pl::modmenu::ConfigNodeV2 fpsNode;
    fpsNode.id = "show_fps";
    fpsNode.key = "show_fps";
    fpsNode.category = "hud";
    fpsNode.title = "FPS / frame-time HUD";
    fpsNode.description = "Show the in-game performance overlay.";
    fpsNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    fpsNode.defaultValue = "false";
    fpsNode.currentValue = gShowFps.load(std::memory_order_relaxed) ? "true" : "false";
    fpsNode.hasCurrentValue = true;
    schema.node(std::move(fpsNode));

    pl::modmenu::ConfigNodeV2 hudStatsNode;
    hudStatsNode.id = "show_gl_stats";
    hudStatsNode.key = "show_gl_stats";
    hudStatsNode.category = "hud";
    hudStatsNode.title = "Show graphics-cache counters";
    hudStatsNode.description = "Adds skipped GL-call counters to the HUD. Disabled by default for a smaller, lighter overlay.";
    hudStatsNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    hudStatsNode.defaultValue = "false";
    hudStatsNode.currentValue = gShowGlStats.load(std::memory_order_relaxed) ? "true" : "false";
    hudStatsNode.hasCurrentValue = true;
    schema.node(std::move(hudStatsNode));

    pl::modmenu::ConfigNodeV2 hudRefreshNode;
    hudRefreshNode.id = "hud_refresh_ms";
    hudRefreshNode.key = "hud_refresh_ms";
    hudRefreshNode.category = "hud";
    hudRefreshNode.title = "HUD refresh interval";
    hudRefreshNode.description = "Refresh interval for Sodium+'s own FPS overlay only. Higher values reduce overlay update work; this does not change Minecraft's HUD refresh rate.";
    hudRefreshNode.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    hudRefreshNode.defaultValue = "500";
    hudRefreshNode.currentValue = std::to_string(gHudRefreshMs.load(std::memory_order_relaxed));
    hudRefreshNode.minValue = "250";
    hudRefreshNode.maxValue = "2000";
    hudRefreshNode.step = "250";
    hudRefreshNode.unit = "ms";
    hudRefreshNode.hasCurrentValue = true;
    schema.node(std::move(hudRefreshNode));

    pl::modmenu::ConfigNodeV2 vsyncNode;
    vsyncNode.id = "disable_vsync";
    vsyncNode.key = "disable_vsync";
    vsyncNode.category = "graphics";
    vsyncNode.title = "Disable VSync";
    vsyncNode.description = renderCompanionPresent()
        ? "Held off while Catalyst or Ampere Lite is detected so Sodium+ does not override the companion's frame-pacing policy."
        : "May raise uncapped FPS, but can increase battery use, heat and frame-time variance.";
    vsyncNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    vsyncNode.defaultValue = "false";
    vsyncNode.currentValue = gDisableVsync.load(std::memory_order_relaxed) ? "true" : "false";
    vsyncNode.hasCurrentValue = true;
    schema.node(std::move(vsyncNode));

    pl::modmenu::ConfigNodeV2 renderScaleNode;
    renderScaleNode.id = "render_scale_percent";
    renderScaleNode.key = "render_scale_percent";
    renderScaleNode.category = "graphics";
    renderScaleNode.title = "Render resolution scale";
    renderScaleNode.description = renderCompanionPresent()
        ? "Catalyst or Ampere Lite was detected. Sodium+ leaves render scaling to the companion to avoid applying two resolution scalers."
        : "Changes the Android game-surface buffer size. Lower values can reduce GPU pixel work, but may soften the whole screen, including menus. Default is 100%.";
    renderScaleNode.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    renderScaleNode.defaultValue = "100";
    renderScaleNode.currentValue = std::to_string(gRenderScalePercent.load(std::memory_order_relaxed));
    renderScaleNode.minValue = "50";
    renderScaleNode.maxValue = "100";
    renderScaleNode.step = "5";
    renderScaleNode.unit = "%";
    renderScaleNode.hasCurrentValue = true;
    schema.node(std::move(renderScaleNode));

    pl::modmenu::ConfigNodeV2 adaptiveResolutionNode;
    adaptiveResolutionNode.id = "adaptive_resolution";
    adaptiveResolutionNode.key = "adaptive_resolution";
    adaptiveResolutionNode.category = "graphics";
    adaptiveResolutionNode.title = "Adaptive render resolution";
    adaptiveResolutionNode.description = "Gradually lowers resolution after two low-FPS samples and raises it after four stable high-FPS samples. Requires all EGL/native-window hooks and is paused when Catalyst or Ampere Lite is detected.";
    adaptiveResolutionNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    adaptiveResolutionNode.defaultValue = "false";
    adaptiveResolutionNode.currentValue = gAdaptiveResolution.load(std::memory_order_relaxed) ? "true" : "false";
    adaptiveResolutionNode.hasCurrentValue = true;
    schema.node(std::move(adaptiveResolutionNode));

    pl::modmenu::ConfigNodeV2 thermalAwareNode;
    thermalAwareNode.id = "thermal_aware_resolution";
    thermalAwareNode.key = "thermal_aware_resolution";
    thermalAwareNode.category = "graphics";
    thermalAwareNode.title = "Thermal-aware resolution";
    thermalAwareNode.description = "When Android reports severe thermal throttling, reduce resolution more aggressively. Uses Android's API-30 thermal service when available; it never changes CPU/GPU clocks or bypasses system thermal controls.";
    thermalAwareNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    thermalAwareNode.defaultValue = "true";
    thermalAwareNode.currentValue = gThermalAwareResolution.load(std::memory_order_relaxed) ? "true" : "false";
    thermalAwareNode.hasCurrentValue = true;
    schema.node(std::move(thermalAwareNode));

    pl::modmenu::ConfigNodeV2 targetFpsNode;
    targetFpsNode.id = "resolution_target_fps";
    targetFpsNode.key = "resolution_target_fps";
    targetFpsNode.category = "graphics";
    targetFpsNode.title = "Adaptive resolution target";
    targetFpsNode.description = "Target FPS used by Sodium+'s automatic render-resolution controller.";
    targetFpsNode.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    targetFpsNode.defaultValue = "55";
    targetFpsNode.currentValue = std::to_string(gResolutionTargetFps.load(std::memory_order_relaxed));
    targetFpsNode.minValue = "30";
    targetFpsNode.maxValue = "60";
    targetFpsNode.step = "5";
    targetFpsNode.unit = "FPS";
    targetFpsNode.hasCurrentValue = true;
    schema.node(std::move(targetFpsNode));

    pl::modmenu::ConfigNodeV2 minimumScaleNode;
    minimumScaleNode.id = "resolution_min_percent";
    minimumScaleNode.key = "resolution_min_percent";
    minimumScaleNode.category = "graphics";
    minimumScaleNode.title = "Minimum adaptive resolution";
    minimumScaleNode.description = "Lower bound used only by Adaptive render resolution.";
    minimumScaleNode.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    minimumScaleNode.defaultValue = "70";
    minimumScaleNode.currentValue = std::to_string(gRenderScaleMinPercent.load(std::memory_order_relaxed));
    minimumScaleNode.minValue = "50";
    minimumScaleNode.maxValue = "90";
    minimumScaleNode.step = "5";
    minimumScaleNode.unit = "%";
    minimumScaleNode.hasCurrentValue = true;
    schema.node(std::move(minimumScaleNode));

    std::string renderScaleStatus = "Native-window hooks: ";
    renderScaleStatus += gRenderScaleReady.load(std::memory_order_relaxed) ? "ready" : "unavailable";
    renderScaleStatus += renderCompanionPresent()
        ? " | Catalyst/Ampere Lite detected; Sodium+ scaling paused."
        : " | No competing resolution controller detected.";
    addInfoNode(schema, "render_scale_status", "graphics", "Resolution-scaling status",
                renderScaleStatus);

    std::string companionStatus = "No Catalyst or Ampere Lite companion was detected.";
    if (gCatalystDetected.load(std::memory_order_relaxed) &&
        gAmpereDetected.load(std::memory_order_relaxed)) {
        companionStatus = "Catalyst and Ampere Lite detected. Compatibility safe mode is active: Sodium+ GL state caches, VSync override, and render-resolution scaling are disabled.";
    } else if (gCatalystDetected.load(std::memory_order_relaxed)) {
        companionStatus = "Catalyst detected. Compatibility safe mode is active: Sodium+ GL state caches, VSync override, and render-resolution scaling are disabled.";
    } else if (gAmpereDetected.load(std::memory_order_relaxed)) {
        companionStatus = "Ampere Lite detected. Compatibility safe mode is active: Sodium+ GL state caches, VSync override, and render-resolution scaling are disabled.";
    }
    addInfoNode(schema, "render_companion_compatibility", "automatic",
                "Catalyst / Ampere Lite compatibility", companionStatus);
    addInfoNode(schema, "thermal_status", "graphics", "Android thermal status",
                std::string("Thermal service: ") +
                (gThermalApiReady.load(std::memory_order_relaxed)
                    ? thermalStatusName(gThermalStatus.load(std::memory_order_relaxed))
                    : "not available on this Android/API build"));

    pl::modmenu::ConfigNodeV2 stateCullNode;
    stateCullNode.id = "state_call_culling";
    stateCullNode.key = "state_call_culling";
    stateCullNode.category = "hud";
    stateCullNode.title = "Optimize HUD / UI graphics state";
    stateCullNode.description = glStateCachingAllowed()
        ? "Skips redundant program, texture, array-buffer, vertex-array and framebuffer state changes across the renderer. This can also reduce setup overhead during HUD/menu draws; it does not skip draw calls, widgets or entity rendering."
        : "Held off for compatibility: Arke, Catalyst or Ampere Lite is present. Sodium+ will not install competing GL state-cache hooks.";
    stateCullNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    stateCullNode.defaultValue = "true";
    stateCullNode.currentValue = gStateCallCulling.load(std::memory_order_relaxed) ? "true" : "false";
    stateCullNode.hasCurrentValue = true;
    schema.node(std::move(stateCullNode));

    addInfoNode(schema, "hud_ui_optimization_scope", "hud", "HUD / UI optimization scope",
                "This uses shared renderer-state caches, not a HUD-only hook. HUD and menu passes can benefit when they repeat the same GL states, but vanilla widget redraw frequency and draw count are unchanged. Automatic profiles enable supported caches on Balanced / Maximum FPS devices; Arke, Catalyst or Ampere Lite forces them off.");

    addInfoNode(schema, "pipeline_state_cache_scope", "graphics",
                "Additional graphics-state caching",
                "Skips repeated enable/disable calls for selected non-indexed GLES capabilities (depth, cull, stencil and related states). Indexed scissor and blend state are deliberately excluded. It does not skip draw calls or hide entities.");

    addInfoNode(schema, "entity_culling_status", "graphics", "Entity / block-entity culling",
                "Not enabled: the current safe hook set does not expose Bedrock's entity visibility list. Sodium+ will not hide entities or block entities through generic GL calls.");

    addInfoNode(schema, "shader_compatibility", "graphics", "Shader / renderer compatibility",
                gArkeDetected.load(std::memory_order_relaxed)
                    ? "Arke detected. Redundant GL state-call caches are forced off."
                    : renderCompanionPresent()
                        ? "Catalyst or Ampere Lite detected. Sodium+ has skipped its EGL context and GL state-cache hooks to avoid overlapping renderer hooks."
                        : "When Arke, Catalyst or Ampere Lite is present, Sodium+ automatically avoids overlapping GL state-cache hooks.");

    pl::modmenu::ConfigNodeV2 cacheNode;
    cacheNode.id = "program_bind_cache";
    cacheNode.key = "program_bind_cache";
    cacheNode.category = "graphics";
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
    textureNode.category = "graphics";
    textureNode.title = "Skip redundant GL texture binds";
    textureNode.description = "Experimental. Skips duplicate active-texture and texture-binding calls; disable this first if you see texture glitches.";
    textureNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    textureNode.defaultValue = "false";
    textureNode.currentValue = gTextureBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    textureNode.hasCurrentValue = true;
    schema.node(std::move(textureNode));


    pl::modmenu::ConfigNodeV2 bufferNode;
    bufferNode.id = "buffer_bind_cache";
    bufferNode.key = "buffer_bind_cache";
    bufferNode.category = "graphics";
    bufferNode.title = "Skip redundant GL array-buffer binds";
    bufferNode.description = "Experimental. Skips duplicate glBindBuffer calls for GL_ARRAY_BUFFER only; other buffer targets always pass through.";
    bufferNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    bufferNode.defaultValue = "false";
    bufferNode.currentValue = gBufferBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    bufferNode.hasCurrentValue = true;
    schema.node(std::move(bufferNode));

    pl::modmenu::ConfigNodeV2 vertexArrayNode;
    vertexArrayNode.id = "vertex_array_bind_cache";
    vertexArrayNode.key = "vertex_array_bind_cache";
    vertexArrayNode.category = "graphics";
    vertexArrayNode.title = "Skip redundant GL vertex-array binds";
    vertexArrayNode.description = "Experimental. Skips duplicate glBindVertexArray calls with context and deletion invalidation.";
    vertexArrayNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    vertexArrayNode.defaultValue = "false";
    vertexArrayNode.currentValue = gVertexArrayBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    vertexArrayNode.hasCurrentValue = true;
    schema.node(std::move(vertexArrayNode));

    pl::modmenu::ConfigNodeV2 framebufferNode;
    framebufferNode.id = "framebuffer_bind_cache";
    framebufferNode.key = "framebuffer_bind_cache";
    framebufferNode.category = "graphics";
    framebufferNode.title = "Skip redundant GL framebuffer binds";
    framebufferNode.description = "Experimental. Tracks read and draw framebuffer bindings separately and invalidates on deletion/context changes.";
    framebufferNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    framebufferNode.defaultValue = "false";
    framebufferNode.currentValue = gFramebufferBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    framebufferNode.hasCurrentValue = true;
    schema.node(std::move(framebufferNode));

    addInfoNode(schema, "profile_policy", "automatic", "How the profile works",
                "Balanced and Maximum FPS profiles enable only supported graphics-state caches. Maximum FPS also disables VSync, which can raise heat and battery use. Arke compatibility mode forces these caches off. Manual cache toggles are also subject to those safety checks.");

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
    mSelf.getLogger().info("Sodium+ 3.1.0 loaded for Android ARM64 / Minecraft 1.26.70");
    return true;
}

bool BedrockSodiumMod::enable() {
    detail::gMod.store(this, std::memory_order_release);
    detail::gModuleEnabled.store(true, std::memory_order_relaxed);

    std::error_code filesystemError;
    const auto modsDirectory = mSelf.getModDir().parent_path();
    const bool arkeDetected =
        std::filesystem::exists(modsDirectory / "arke", filesystemError) &&
        !filesystemError;
    detail::gArkeDetected.store(arkeDetected, std::memory_order_relaxed);
    detail::detectRenderCompanions(modsDirectory, mSelf.getModDir());
    if (detail::gCatalystDetected.load(std::memory_order_relaxed) ||
        detail::gAmpereDetected.load(std::memory_order_relaxed)) {
        mSelf.getLogger().info(
            "Catalyst/Ampere Lite companion detected; Sodium+ will not apply a second render-resolution scaler");
    }
    if (arkeDetected) {
        mSelf.getLogger().warn(
            "Arke detected: Sodium+ will keep redundant GL state-call caches disabled for shader compatibility");
    }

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

    mSelf.getLogger().info("Sodium+ enabled; EGL present hook: {}; Arke compatibility: {}",
                           hooksReady ? "ready" : "unavailable",
                           arkeDetected ? "active" : "not needed");
    return true;
}

bool BedrockSodiumMod::disable() {
    detail::gModuleEnabled.store(false, std::memory_order_relaxed);
    detail::gActiveGlCacheMask.store(0, std::memory_order_release);
    detail::gTrackGlStats.store(false, std::memory_order_relaxed);
    detail::gProgramBindCache.store(false, std::memory_order_relaxed);
    detail::gProgramBindCacheReady.store(false, std::memory_order_relaxed);
    detail::gTextureBindCache.store(false, std::memory_order_relaxed);
    detail::gTextureBindCacheReady.store(false, std::memory_order_relaxed);
    detail::gBufferBindCache.store(false, std::memory_order_relaxed);
    detail::gBufferBindCacheReady.store(false, std::memory_order_relaxed);
    detail::gVertexArrayBindCache.store(false, std::memory_order_relaxed);
    detail::gVertexArrayBindCacheReady.store(false, std::memory_order_relaxed);
    detail::gFramebufferBindCache.store(false, std::memory_order_relaxed);
    detail::gFramebufferBindCacheReady.store(false, std::memory_order_relaxed);
    detail::gPipelineStateCache.store(false, std::memory_order_relaxed);
    detail::gPipelineStateCacheReady.store(false, std::memory_order_relaxed);
    detail::invalidateGlStateCaches();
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
    if (!mAndroidLibrary) {
        mAndroidLibrary = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    }
    detail::initializeThermalApi(mAndroidLibrary);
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

    if (!detail::renderCompanionPresent()) {
        void *swapInterval = dlsym(mEglLibrary, "eglSwapInterval");
        if (swapInterval) {
            mSwapIntervalHook = pl::memory::HookHandle(
                swapInterval, reinterpret_cast<void *>(&detail::swapIntervalDetour),
                &detail::gOriginalSwapInterval);
        }
    }

    if (!detail::renderCompanionPresent()) {
        void *createWindowSurface = dlsym(mEglLibrary, "eglCreateWindowSurface");
        if (createWindowSurface) {
            mCreateWindowSurfaceHook = pl::memory::HookHandle(
                createWindowSurface, reinterpret_cast<void *>(&detail::createWindowSurfaceDetour),
                &detail::gOriginalCreateWindowSurface);
        }
        void *destroySurface = dlsym(mEglLibrary, "eglDestroySurface");
        if (destroySurface) {
            mDestroySurfaceHook = pl::memory::HookHandle(
                destroySurface, reinterpret_cast<void *>(&detail::destroySurfaceDetour),
                &detail::gOriginalDestroySurface);
        }
        void *setBuffersGeometry = detail::findSymbol(
            mAndroidLibrary, nullptr, "ANativeWindow_setBuffersGeometry");
        if (setBuffersGeometry) {
            mSetBuffersGeometryHook = pl::memory::HookHandle(
                setBuffersGeometry, reinterpret_cast<void *>(&detail::setBuffersGeometryDetour),
                &detail::gOriginalSetBuffersGeometry);
        }
    }
    const bool renderScaleHooksReady =
        !detail::renderCompanionPresent() &&
        mCreateWindowSurfaceHook.installed() &&
        mDestroySurfaceHook.installed() &&
        mSetBuffersGeometryHook.installed();
    detail::gRenderScaleReady.store(renderScaleHooksReady, std::memory_order_release);
    if (!renderScaleHooksReady) {
        detail::gAdaptiveResolution.store(false, std::memory_order_relaxed);
        detail::gRenderScalePercent.store(100, std::memory_order_relaxed);
        if (detail::renderCompanionPresent()) {
            mSelf.getLogger().info(
                "Catalyst/Ampere Lite compatibility mode: native-window resolution hooks were not installed");
        } else {
            mSelf.getLogger().warn(
                "Adaptive resolution unavailable: EGL surface and native-window hooks did not all install");
        }
    } else {
        detail::applyRenderScaleToTrackedWindows();
    }

    // When Catalyst or Ampere Lite is installed, leave EGL context and GL state
    // functions to those renderer mods instead of competing for the same hook points.
    if (!detail::renderCompanionPresent()) {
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

    void *bindBuffer = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glBindBuffer");
    if (bindBuffer) {
        mBindBufferHook = pl::memory::HookHandle(
            bindBuffer, reinterpret_cast<void *>(&detail::bindBufferDetour),
            &detail::gOriginalBindBuffer);
    }
    void *deleteBuffers = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glDeleteBuffers");
    if (deleteBuffers) {
        mDeleteBuffersHook = pl::memory::HookHandle(
            deleteBuffers, reinterpret_cast<void *>(&detail::deleteBuffersDetour),
            &detail::gOriginalDeleteBuffers);
    }
    void *bindVertexArray = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glBindVertexArray");
    if (bindVertexArray) {
        mBindVertexArrayHook = pl::memory::HookHandle(
            bindVertexArray, reinterpret_cast<void *>(&detail::bindVertexArrayDetour),
            &detail::gOriginalBindVertexArray);
    }
    void *deleteVertexArrays = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glDeleteVertexArrays");
    if (deleteVertexArrays) {
        mDeleteVertexArraysHook = pl::memory::HookHandle(
            deleteVertexArrays, reinterpret_cast<void *>(&detail::deleteVertexArraysDetour),
            &detail::gOriginalDeleteVertexArrays);
    }
    void *bindFramebuffer = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glBindFramebuffer");
    if (bindFramebuffer) {
        mBindFramebufferHook = pl::memory::HookHandle(
            bindFramebuffer, reinterpret_cast<void *>(&detail::bindFramebufferDetour),
            &detail::gOriginalBindFramebuffer);
    }
    void *deleteFramebuffers = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glDeleteFramebuffers");
    if (deleteFramebuffers) {
        mDeleteFramebuffersHook = pl::memory::HookHandle(
            deleteFramebuffers, reinterpret_cast<void *>(&detail::deleteFramebuffersDetour),
            &detail::gOriginalDeleteFramebuffers);
    }
    void *enable = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glEnable");
    if (enable) mEnableHook = pl::memory::HookHandle(enable,
        reinterpret_cast<void *>(&detail::enableDetour), &detail::gOriginalEnable);
    void *disable = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glDisable");
    if (disable) mDisableHook = pl::memory::HookHandle(disable,
        reinterpret_cast<void *>(&detail::disableDetour), &detail::gOriginalDisable);
    }
    const bool contextHooksReady = !detail::renderCompanionPresent() &&
        mMakeCurrentHook.installed() && mDestroyContextHook.installed();
    const bool programCacheHooksReady = contextHooksReady && mUseProgramHook.installed() &&
        mDeleteProgramHook.installed() && mLinkProgramHook.installed();
    const bool textureCacheHooksReady = contextHooksReady && mActiveTextureHook.installed() &&
        mBindTextureHook.installed() && mDeleteTexturesHook.installed();
    const bool bufferCacheHooksReady = contextHooksReady && mBindBufferHook.installed() &&
        mDeleteBuffersHook.installed();
    const bool vertexArrayCacheHooksReady = contextHooksReady && mBindVertexArrayHook.installed() &&
        mDeleteVertexArraysHook.installed();
    const bool framebufferCacheHooksReady = contextHooksReady && mBindFramebufferHook.installed() &&
        mDeleteFramebuffersHook.installed();
    detail::gProgramBindCacheReady.store(programCacheHooksReady, std::memory_order_release);
    detail::gTextureBindCacheReady.store(textureCacheHooksReady, std::memory_order_release);
    detail::gBufferBindCacheReady.store(bufferCacheHooksReady, std::memory_order_release);
    detail::gVertexArrayBindCacheReady.store(vertexArrayCacheHooksReady, std::memory_order_release);
    detail::gFramebufferBindCacheReady.store(framebufferCacheHooksReady, std::memory_order_release);
    detail::gPipelineStateCacheReady.store(contextHooksReady && mEnableHook.installed() &&
        mDisableHook.installed(), std::memory_order_release);
    detail::refreshActiveGlCacheMask();
    if (detail::renderCompanionPresent()) {
        mSelf.getLogger().info(
            "Catalyst/Ampere Lite detected: Sodium+ skipped its GL state-cache hooks and VSync/resolution controllers");
    } else {
        if (!programCacheHooksReady) mSelf.getLogger().warn("Program-bind cache unavailable: required hooks did not all install");
        if (!textureCacheHooksReady) mSelf.getLogger().warn("Texture-bind cache unavailable: required hooks did not all install");
        if (!bufferCacheHooksReady) mSelf.getLogger().warn("Array-buffer cache unavailable: required hooks did not all install");
        if (!vertexArrayCacheHooksReady) mSelf.getLogger().warn("Vertex-array cache unavailable: required hooks did not all install");
        if (!framebufferCacheHooksReady) mSelf.getLogger().warn("Framebuffer cache unavailable: required hooks did not all install");
    }
    return mSwapBuffersHook.installed();
}

void BedrockSodiumMod::removeHooks() {
    detail::releaseAllTrackedWindows();
    detail::gRenderScaleReady.store(false, std::memory_order_release);
    detail::gAdaptiveResolution.store(false, std::memory_order_relaxed);
    detail::gRenderScalePercent.store(100, std::memory_order_relaxed);
    mCreateWindowSurfaceHook.reset();
    mDestroySurfaceHook.reset();
    mSetBuffersGeometryHook.reset();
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
    mBindBufferHook.reset();
    mDeleteBuffersHook.reset();
    mBindVertexArrayHook.reset();
    mDeleteVertexArraysHook.reset();
    mBindFramebufferHook.reset();
    mDeleteFramebuffersHook.reset();
    mEnableHook.reset();
    mDisableHook.reset();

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
    detail::gOriginalBindBuffer = nullptr;
    detail::gOriginalDeleteBuffers = nullptr;
    detail::gOriginalBindVertexArray = nullptr;
    detail::gOriginalDeleteVertexArrays = nullptr;
    detail::gOriginalBindFramebuffer = nullptr;
    detail::gOriginalDeleteFramebuffers = nullptr;
    detail::gOriginalEnable = nullptr;
    detail::gOriginalDisable = nullptr;
    detail::gOriginalCreateWindowSurface = nullptr;
    detail::gOriginalDestroySurface = nullptr;
    detail::gOriginalSetBuffersGeometry = nullptr;
    detail::gPipelineStateCache.store(false, std::memory_order_relaxed);
    detail::gPipelineStateCacheReady.store(false, std::memory_order_release);
    detail::gProgramBindCacheReady.store(false, std::memory_order_release);
    detail::gTextureBindCacheReady.store(false, std::memory_order_release);
    detail::gBufferBindCacheReady.store(false, std::memory_order_release);
    detail::gVertexArrayBindCacheReady.store(false, std::memory_order_release);
    detail::gFramebufferBindCacheReady.store(false, std::memory_order_release);
    detail::refreshActiveGlCacheMask();
    detail::invalidateGlStateCaches();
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
    detail::releaseThermalManager();
    detail::gThermalApiReady.store(false, std::memory_order_release);
    detail::gThermalAcquireManager = nullptr;
    detail::gThermalReleaseManager = nullptr;
    detail::gThermalGetCurrentStatus = nullptr;
    if (mAndroidLibrary) {
        dlclose(mAndroidLibrary);
        mAndroidLibrary = nullptr;
    }
}

void BedrockSodiumMod::onPresent() {
    if (!mModuleRegistered.load(std::memory_order_acquire) ||
        !detail::gModuleEnabled.load(std::memory_order_relaxed)) return;
    const bool showOverlay = detail::gShowFps.load(std::memory_order_relaxed);
    const bool adaptiveResolution =
        detail::gAdaptiveResolution.load(std::memory_order_relaxed);
    if (!showOverlay && !adaptiveResolution) return;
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
        detail::updateAdaptiveResolution(fps);
        sampleStart = now;
        frameCount = 0;
    }

    if (!showOverlay) return;
    const int refreshMs = std::clamp(
        detail::gHudRefreshMs.load(std::memory_order_relaxed), 250, 2000);
    if (lastOverlay.time_since_epoch().count() != 0 &&
        now - lastOverlay < std::chrono::milliseconds(refreshMs)) {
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
    const std::uint64_t bufferSkips = detail::gSkippedBufferCalls.load(std::memory_order_relaxed);
    const std::uint64_t vertexArraySkips = detail::gSkippedVertexArrayCalls.load(std::memory_order_relaxed);
    const std::uint64_t framebufferSkips = detail::gSkippedFramebufferCalls.load(std::memory_order_relaxed);
    const bool programCacheEnabled = detail::gProgramBindCache.load(std::memory_order_relaxed) &&
        detail::gProgramBindCacheReady.load(std::memory_order_relaxed);
    const bool textureCacheEnabled = detail::gTextureBindCache.load(std::memory_order_relaxed) &&
        detail::gTextureBindCacheReady.load(std::memory_order_relaxed);
    const bool bufferCacheEnabled = detail::gBufferBindCache.load(std::memory_order_relaxed) &&
        detail::gBufferBindCacheReady.load(std::memory_order_relaxed);
    const bool vertexArrayCacheEnabled = detail::gVertexArrayBindCache.load(std::memory_order_relaxed) &&
        detail::gVertexArrayBindCacheReady.load(std::memory_order_relaxed);
    const bool framebufferCacheEnabled = detail::gFramebufferBindCache.load(std::memory_order_relaxed) &&
        detail::gFramebufferBindCacheReady.load(std::memory_order_relaxed);
    char overlayText[256]{};
    if (fps > 0.0f && detail::gShowGlStats.load(std::memory_order_relaxed)) {
        std::snprintf(overlayText, sizeof(overlayText),
                      "Sodium+ | %.0f FPS | %.2f ms | GL skips P/T/B/V/F: %llu/%llu/%llu/%llu/%llu | %s",
                      fps, frameMs, static_cast<unsigned long long>(programSkips),
                      static_cast<unsigned long long>(textureSkips),
                      static_cast<unsigned long long>(bufferSkips),
                      static_cast<unsigned long long>(vertexArraySkips),
                      static_cast<unsigned long long>(framebufferSkips),
                      (programCacheEnabled || textureCacheEnabled || bufferCacheEnabled ||
                       vertexArrayCacheEnabled || framebufferCacheEnabled) ? "cache:on" : "cache:off");
    } else if (fps > 0.0f) {
        std::snprintf(overlayText, sizeof(overlayText),
                      "Sodium+ | %.0f FPS | %.2f ms", fps, frameMs);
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
