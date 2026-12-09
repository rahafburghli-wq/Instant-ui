#include "mod/BedrockSodium.h"
#include "optimizer/DeviceProfile.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <charconv>
#include <cstddef>
#include <cstring>
#include <cstdint>
#include <dlfcn.h>
#include <limits>
#include <sys/types.h>
#include <unistd.h>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include <pl/ModMenu.hpp>
#include <pl/memory/Hook.hpp>
#include <pl/memory/Vtable.hpp>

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
using LevelRendererPlayerSetupFogFn = void (*)(void *, void *, float);
using LevelRendererPlayerRecalculateRenderDistanceFn = void (*)(void *, float);

struct FogDistanceSettingLayout {
    std::byte color[16];
    float start;
    float end;
    std::int32_t type;
};
static_assert(offsetof(FogDistanceSettingLayout, start) == 0x10);
static_assert(offsetof(FogDistanceSettingLayout, end) == 0x14);
static_assert(offsetof(FogDistanceSettingLayout, type) == 0x18);
static_assert(sizeof(FogDistanceSettingLayout) == 0x1C);

// Bedrock 1.26.6X LeviLamina SDK: LevelRendererCamera.h and
// FogDistanceSetting.h (LeviLamina commit 9a5a19c926acf78118e0bb93c5e02276d64f114b).
// LevelRendererPlayer inherits LevelRendererCamera at offset zero. Offsets below
// follow the SDK TypedStorage field layout, not the old Volt binary.
constexpr std::size_t kCameraCurrentDistanceFogOffset = 0x424;
constexpr std::size_t kCameraUnderwaterOffset = 0x4D0;
constexpr std::size_t kCameraUnderLavaOffset = 0x4D1;
constexpr std::size_t kCameraUnderPowderSnowOffset = 0x4D2;
constexpr std::size_t kCameraFarChunksDistanceOffset = 0x5D4;
constexpr std::size_t kCameraRenderDistanceOffset = 0x5D8;
constexpr std::size_t kLevelRendererPlayerSetupFogVtableSlot = 20;
constexpr std::size_t kLevelRendererPlayerRecalculateRenderDistanceVtableSlot = 22;
constexpr std::int32_t kFogDistanceTypeRender = 1;
constexpr float kBlocksPerChunk = 16.0f;
constexpr float kTightFogFadeChunks = 2.0f;



constexpr std::string_view ModuleId = "bedrock_sodium.main";

std::atomic<BedrockSodiumMod *> gMod{nullptr};
std::atomic<bool> gModuleEnabled{true};
std::atomic<bool> gShowFps{false};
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
std::atomic<bool> gChunkLodEnabled{true};
std::atomic<int> gChunkLodStartChunks{4};
std::atomic<bool> gTightFogEnabled{false};
std::atomic<int> gTightFogStartChunks{6};
std::atomic<bool> gTerrainLodHookReady{false};
std::atomic<bool> gTerrainFogHookReady{false};
std::atomic<bool> gAutoOptimize{true};
std::atomic<bool> gManualVsyncOverride{false};
std::atomic<bool> gManualCacheOverride{false};
std::atomic<bool> gManualTextureCacheOverride{false};
std::atomic<bool> gManualBufferCacheOverride{false};
std::atomic<bool> gManualVertexArrayCacheOverride{false};
std::atomic<bool> gManualFramebufferCacheOverride{false};
std::mutex gDeviceProfileMutex;
optimizer::DeviceProfile gDeviceProfile;
std::atomic<std::uint64_t> gContextEpoch{1};
std::atomic<std::uint64_t> gSkippedProgramBinds{0};
std::atomic<std::uint64_t> gSkippedTextureCalls{0};
std::atomic<std::uint64_t> gSkippedBufferCalls{0};
std::atomic<std::uint64_t> gSkippedVertexArrayCalls{0};
std::atomic<std::uint64_t> gSkippedFramebufferCalls{0};
std::atomic<float> gFps{0.0f};
std::atomic<float> gFrameMilliseconds{0.0f};
std::atomic<bool> gAdaptiveGuardEnabled{true};
std::atomic<bool> gMemoryPressure{false};
std::atomic<bool> gMemoryMonitorReady{false};
std::atomic<int> gMemoryAvailableMb{-1};
std::atomic<bool> gFrameSpikeGuard{false};
std::atomic<bool> gPerformanceHintEnabled{true};
std::atomic<bool> gPerformanceHintApiReady{false};
std::atomic<bool> gPerformanceHintReady{false};
std::atomic<std::int32_t> gPerformanceHintThreadId{0};
std::atomic<bool> gFrameGenEnabled{true};
std::atomic<int> gFrameGenBlendPercent{50};
std::atomic<bool> gFrameGenActive{false};
std::atomic<bool> gFrameGenPresentationApiReady{false};
std::atomic<float> gFrameGenOutputFps{0.0f};
std::atomic<std::int64_t> gGameFrameIntervalNs{16'666'667};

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
void *gOriginalSetupFog{};
void *gOriginalRecalculateRenderDistance{};

struct APerformanceHintManager;
struct APerformanceHintSession;
using PerformanceHintGetManagerFn = APerformanceHintManager *(*)();
using PerformanceHintCreateSessionFn = APerformanceHintSession *(*)
    (APerformanceHintManager *, const std::int32_t *, std::size_t, std::int64_t);
using PerformanceHintCloseSessionFn = void (*)(APerformanceHintSession *);
using PerformanceHintReportDurationFn = int (*)(APerformanceHintSession *, std::int64_t);

struct PerformanceHintApi {
    void *library{};
    PerformanceHintGetManagerFn getManager{};
    PerformanceHintCreateSessionFn createSession{};
    PerformanceHintCloseSessionFn closeSession{};
    PerformanceHintReportDurationFn reportDuration{};
};
PerformanceHintApi gPerformanceHintApi;
std::once_flag gPerformanceHintApiOnce;
thread_local APerformanceHintSession *tPerformanceHintSession{};
thread_local bool tPerformanceHintAttempted{};
constexpr std::int64_t kPerformanceHintTargetNs = 8'333'333; // 120 Hz target.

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
thread_local SimpleBindingCache tArrayBufferCache;
thread_local SimpleBindingCache tVertexArrayCache;
thread_local FramebufferCache tFramebufferCache;

thread_local EGLContext tCurrentEglContext{EGL_NO_CONTEXT};
thread_local EGLDisplay tCurrentDisplay{EGL_NO_DISPLAY};
thread_local EGLSurface tCurrentDrawSurface{EGL_NO_SURFACE};
thread_local EGLDisplay tIntervalDisplay{EGL_NO_DISPLAY};
thread_local EGLSurface tIntervalSurface{EGL_NO_SURFACE};

struct FrameGenPipeline {
    EGLContext context{EGL_NO_CONTEXT};
    EGLint width{};
    EGLint height{};
    GLuint program{};
    GLuint vertexArray{};
    GLuint previousTexture{};
    GLuint currentTexture{};
    GLint previousSampler{-1};
    GLint currentSampler{-1};
    GLint blendUniform{-1};
    bool ready{};
    bool unavailable{};
    bool hasPrevious{};
    std::int64_t lastNativePresentationNs{};
};
thread_local FrameGenPipeline tFrameGen;

thread_local EGLint tRequestedSwapInterval{1};
thread_local EGLint tAppliedSwapInterval{std::numeric_limits<EGLint>::min()};
thread_local bool tHasRequestedSwapInterval{false};

void resolvePerformanceHintApi() {
    std::call_once(gPerformanceHintApiOnce, [] {
        auto &api = gPerformanceHintApi;
        api.library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!api.library) return;
        api.getManager = reinterpret_cast<PerformanceHintGetManagerFn>(
            dlsym(api.library, "APerformanceHint_getManager"));
        api.createSession = reinterpret_cast<PerformanceHintCreateSessionFn>(
            dlsym(api.library, "APerformanceHint_createSession"));
        api.closeSession = reinterpret_cast<PerformanceHintCloseSessionFn>(
            dlsym(api.library, "APerformanceHint_closeSession"));
        api.reportDuration = reinterpret_cast<PerformanceHintReportDurationFn>(
            dlsym(api.library, "APerformanceHint_reportActualWorkDuration"));
        const bool ready = api.getManager && api.createSession &&
                           api.closeSession && api.reportDuration;
        gPerformanceHintApiReady.store(ready, std::memory_order_release);
    });
}

void closePerformanceHintForCurrentThread() {
    if (tPerformanceHintSession && gPerformanceHintApi.closeSession) {
        gPerformanceHintApi.closeSession(tPerformanceHintSession);
    }
    tPerformanceHintSession = nullptr;
    tPerformanceHintAttempted = false;
    gPerformanceHintReady.store(false, std::memory_order_release);
    gPerformanceHintThreadId.store(0, std::memory_order_relaxed);
}

void updateAndroidPerformanceHint(std::int64_t actualFrameDurationNs) {
    if (!gPerformanceHintEnabled.load(std::memory_order_relaxed) ||
        !gModuleEnabled.load(std::memory_order_relaxed)) {
        closePerformanceHintForCurrentThread();
        return;
    }
    if (!gPerformanceHintApiReady.load(std::memory_order_acquire)) return;

    if (!tPerformanceHintAttempted) {
        tPerformanceHintAttempted = true;
        APerformanceHintManager *manager = gPerformanceHintApi.getManager
            ? gPerformanceHintApi.getManager() : nullptr;
        const std::int32_t tid = static_cast<std::int32_t>(gettid());
        if (manager && tid > 0 && gPerformanceHintApi.createSession) {
            tPerformanceHintSession = gPerformanceHintApi.createSession(
                manager, &tid, 1, kPerformanceHintTargetNs);
            if (tPerformanceHintSession) {
                gPerformanceHintThreadId.store(tid, std::memory_order_relaxed);
                gPerformanceHintReady.store(true, std::memory_order_release);
            }
        }
    }

    if (tPerformanceHintSession && actualFrameDurationNs > 0 &&
        gPerformanceHintApi.reportDuration) {
        const int result = gPerformanceHintApi.reportDuration(
            tPerformanceHintSession, actualFrameDurationNs);
        if (result != 0) {
            closePerformanceHintForCurrentThread();
            // Avoid retrying a broken service session every frame.
            tPerformanceHintAttempted = true;
        }
    }
}

struct MemoryPressureSample {
    bool valid{};
    bool pressure{};
    bool psiAvailable{};
    int availableMb{-1};
};

MemoryPressureSample sampleMemoryPressure() {
    MemoryPressureSample sample;
    char line[256]{};
    bool hasSome = false;
    double someAvg10 = 0.0;
    double fullAvg10 = 0.0;

    if (FILE *file = std::fopen("/proc/pressure/memory", "r")) {
        while (std::fgets(line, sizeof(line), file)) {
            if (std::strncmp(line, "some ", 5) == 0) {
                const char *field = std::strstr(line, "avg10=");
                if (field && std::sscanf(field, "avg10=%lf", &someAvg10) == 1) {
                    hasSome = true;
                }
            } else if (std::strncmp(line, "full ", 5) == 0) {
                const char *field = std::strstr(line, "avg10=");
                if (field) std::sscanf(field, "avg10=%lf", &fullAvg10);
            }
        }
        std::fclose(file);
    }

    if (hasSome) {
        const bool wasPressured = gMemoryPressure.load(std::memory_order_relaxed);
        sample.valid = true;
        sample.psiAvailable = true;
        sample.pressure = wasPressured
            ? (someAvg10 >= 0.75 || fullAvg10 >= 0.10)
            : (someAvg10 >= 2.00 || fullAvg10 >= 0.50);
        return sample;
    }

    std::uint64_t availableKb = 0;
    if (FILE *file = std::fopen("/proc/meminfo", "r")) {
        while (std::fgets(line, sizeof(line), file)) {
            if (std::strncmp(line, "MemAvailable:", 13) == 0) {
                unsigned long long value = 0;
                if (std::sscanf(line + 13, "%llu", &value) == 1) {
                    availableKb = static_cast<std::uint64_t>(value);
                }
                break;
            }
        }
        std::fclose(file);
    }
    if (availableKb > 0) {
        sample.valid = true;
        sample.availableMb = static_cast<int>(availableKb / 1024ULL);
        const bool wasPressured = gMemoryPressure.load(std::memory_order_relaxed);
        sample.pressure = wasPressured
            ? (sample.availableMb < 1024)
            : (sample.availableMb < 512);
    }
    return sample;
}

bool parseBool(std::string_view value) {
    return value == "true" || value == "1" || value == "on" || value == "yes" ||
           value == "enabled";
}

int parseChunkDistance(std::string_view value, int fallback) {
    int parsed = fallback;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) return fallback;
    return std::clamp(parsed, 1, 92);
}

int parseIntegerSetting(std::string_view value, int fallback) {
    int parsed = fallback;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) return fallback;
    return parsed;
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

struct TerrainOverrideRestore {
    void *camera{};
    float farChunksDistance{};
    float fogStart{};
    float fogEnd{};
    bool restoreFarChunksDistance{};
    bool restoreFog{};
};
thread_local TerrainOverrideRestore tTerrainOverrideRestore;

bool cameraPointerValid(void *camera) {
    return camera && reinterpret_cast<std::uintptr_t>(camera) >= 0x10000U;
}
bool readCameraFloat(void *camera, std::size_t offset, float &value) {
    if (!cameraPointerValid(camera)) return false;
    const auto *bytes = static_cast<const std::byte *>(camera);
    std::memcpy(&value, bytes + offset, sizeof(value));
    return std::isfinite(value);
}
bool writeCameraFloat(void *camera, std::size_t offset, float value) {
    if (!cameraPointerValid(camera) || !std::isfinite(value)) return false;
    auto *bytes = static_cast<std::byte *>(camera);
    std::memcpy(bytes + offset, &value, sizeof(value));
    return true;
}
bool readCameraByte(void *camera, std::size_t offset, std::uint8_t &value) {
    if (!cameraPointerValid(camera)) return false;
    const auto *bytes = static_cast<const std::byte *>(camera);
    std::memcpy(&value, bytes + offset, sizeof(value));
    return true;
}
bool readCameraInt32(void *camera, std::size_t offset, std::int32_t &value) {
    if (!cameraPointerValid(camera)) return false;
    const auto *bytes = static_cast<const std::byte *>(camera);
    std::memcpy(&value, bytes + offset, sizeof(value));
    return true;
}
void restoreTerrainOverrides(void *camera) {
    if (!tTerrainOverrideRestore.camera) return;
    if (tTerrainOverrideRestore.camera != camera || !cameraPointerValid(camera)) {
        // A replaced/detached world camera must never be dereferenced.
        tTerrainOverrideRestore = {};
        return;
    }
    if (tTerrainOverrideRestore.restoreFarChunksDistance) {
        writeCameraFloat(camera, kCameraFarChunksDistanceOffset,
                         tTerrainOverrideRestore.farChunksDistance);
    }
    if (tTerrainOverrideRestore.restoreFog) {
        const std::size_t fog = kCameraCurrentDistanceFogOffset;
        writeCameraFloat(camera, fog + offsetof(FogDistanceSettingLayout, start),
                         tTerrainOverrideRestore.fogStart);
        writeCameraFloat(camera, fog + offsetof(FogDistanceSettingLayout, end),
                         tTerrainOverrideRestore.fogEnd);
    }
    tTerrainOverrideRestore = {};
}
bool beginTerrainOverride(void *camera) {
    if (!cameraPointerValid(camera)) return false;
    if (!tTerrainOverrideRestore.camera) {
        tTerrainOverrideRestore.camera = camera;
        return true;
    }
    return tTerrainOverrideRestore.camera == camera;
}
void applyChunkLod(void *camera) {
    if (!gTerrainLodHookReady.load(std::memory_order_acquire) ||
        !gChunkLodEnabled.load(std::memory_order_relaxed) ||
        !beginTerrainOverride(camera)) return;

    float nativeDistance = 0.0f;
    if (!readCameraFloat(camera, kCameraFarChunksDistanceOffset, nativeDistance) ||
        nativeDistance < 0.0f) return;

    if (!tTerrainOverrideRestore.restoreFarChunksDistance) {
        tTerrainOverrideRestore.farChunksDistance = nativeDistance;
        tTerrainOverrideRestore.restoreFarChunksDistance = true;
    }
    int chunks = std::clamp(
        gChunkLodStartChunks.load(std::memory_order_relaxed), 1, 22);
    if (gAdaptiveGuardEnabled.load(std::memory_order_relaxed) &&
        (gMemoryPressure.load(std::memory_order_relaxed) ||
         gFrameSpikeGuard.load(std::memory_order_relaxed))) {
        // Use Bedrock's native Low terrain LOD sooner while the device is under
        // memory pressure or the render loop has repeated long frames.
        chunks = std::min(chunks, 2);
    }
    writeCameraFloat(camera, kCameraFarChunksDistanceOffset,
                     static_cast<float>(chunks) * kBlocksPerChunk);
}
void applyTightFog(void *camera) {
    if (!gTerrainFogHookReady.load(std::memory_order_acquire) ||
        !gChunkLodEnabled.load(std::memory_order_relaxed) ||
        !gTightFogEnabled.load(std::memory_order_relaxed) ||
        !beginTerrainOverride(camera)) return;

    std::uint8_t underwater = 0, underLava = 0, underPowderSnow = 0;
    if (!readCameraByte(camera, kCameraUnderwaterOffset, underwater) ||
        !readCameraByte(camera, kCameraUnderLavaOffset, underLava) ||
        !readCameraByte(camera, kCameraUnderPowderSnowOffset, underPowderSnow) ||
        underwater || underLava || underPowderSnow) return;

    const std::size_t fog = kCameraCurrentDistanceFogOffset;
    float nativeStart = 0.0f, nativeEnd = 0.0f;
    std::int32_t fogType = 0;
    if (!readCameraFloat(camera, fog + offsetof(FogDistanceSettingLayout, start), nativeStart) ||
        !readCameraFloat(camera, fog + offsetof(FogDistanceSettingLayout, end), nativeEnd) ||
        !readCameraInt32(camera, fog + offsetof(FogDistanceSettingLayout, type), fogType)) return;

    const int startChunks = std::clamp(
        gTightFogStartChunks.load(std::memory_order_relaxed), 1, 22);
    const float startBlocks = static_cast<float>(startChunks) * kBlocksPerChunk;
    const float endBlocks = startBlocks + kTightFogFadeChunks * kBlocksPerChunk;
    float desiredStart = startBlocks;
    float desiredEnd = endBlocks;

    if (fogType == kFogDistanceTypeRender) {
        float renderDistance = 0.0f;
        if (!readCameraFloat(camera, kCameraRenderDistanceOffset, renderDistance) ||
            renderDistance <= 0.0f) return;
        desiredStart /= renderDistance;
        desiredEnd /= renderDistance;
    } else if (fogType != 0) {
        return; // Unknown future fog distance mode: preserve vanilla.
    }

    if (!std::isfinite(desiredStart) || !std::isfinite(desiredEnd) ||
        desiredEnd <= desiredStart) return;

    if (!tTerrainOverrideRestore.restoreFog) {
        tTerrainOverrideRestore.fogStart = nativeStart;
        tTerrainOverrideRestore.fogEnd = nativeEnd;
        tTerrainOverrideRestore.restoreFog = true;
    }
    writeCameraFloat(camera, fog + offsetof(FogDistanceSettingLayout, start), desiredStart);
    writeCameraFloat(camera, fog + offsetof(FogDistanceSettingLayout, end), desiredEnd);
}
void levelRendererPlayerSetupFogDetour(void *camera, void *screenContext,
                                       float skyIntensityOverride) {
    const auto original = functionFrom<LevelRendererPlayerSetupFogFn>(gOriginalSetupFog);
    if (!original) return;
    restoreTerrainOverrides(camera);
    original(camera, screenContext, skyIntensityOverride);
    if (!gModuleEnabled.load(std::memory_order_relaxed)) return;
    applyChunkLod(camera);
    applyTightFog(camera);
}
void levelRendererPlayerRecalculateRenderDistanceDetour(void *camera,
                                                        float renderDistanceScalar) {
    const auto original = functionFrom<LevelRendererPlayerRecalculateRenderDistanceFn>(
        gOriginalRecalculateRenderDistance);
    if (!original) return;
    restoreTerrainOverrides(camera);
    original(camera, renderDistanceScalar);
    if (!gModuleEnabled.load(std::memory_order_relaxed)) return;
    applyChunkLod(camera);
}


struct FrameGenGlState {
    GLint program{};
    GLint vertexArray{};
    GLint activeTexture{};
    GLint texture0{};
    GLint texture1{};
    GLint drawFramebuffer{};
    GLint readFramebuffer{};
    GLint viewport[4]{};
    GLint scissorBox[4]{};
    GLboolean blend{};
    GLboolean depthTest{};
    GLboolean scissorTest{};
    GLboolean cullFace{};
    GLboolean stencilTest{};
    GLboolean colorMask[4]{};
    GLboolean depthMask{};
};

void captureFrameGenGlState(FrameGenGlState &state) {
    glGetIntegerv(GL_CURRENT_PROGRAM, &state.program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &state.vertexArray);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &state.activeTexture);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &state.drawFramebuffer);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &state.readFramebuffer);
    glGetIntegerv(GL_VIEWPORT, state.viewport);
    glGetIntegerv(GL_SCISSOR_BOX, state.scissorBox);
    glGetBooleanv(GL_COLOR_WRITEMASK, state.colorMask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &state.depthMask);
    state.blend = glIsEnabled(GL_BLEND);
    state.depthTest = glIsEnabled(GL_DEPTH_TEST);
    state.scissorTest = glIsEnabled(GL_SCISSOR_TEST);
    state.cullFace = glIsEnabled(GL_CULL_FACE);
    state.stencilTest = glIsEnabled(GL_STENCIL_TEST);

    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &state.texture0);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &state.texture1);
    glActiveTexture(static_cast<GLenum>(state.activeTexture));
}

void restoreFrameGenGlState(const FrameGenGlState &state) {
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(state.drawFramebuffer));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(state.readFramebuffer));
    glViewport(state.viewport[0], state.viewport[1], state.viewport[2], state.viewport[3]);
    glScissor(state.scissorBox[0], state.scissorBox[1],
              state.scissorBox[2], state.scissorBox[3]);
    glColorMask(state.colorMask[0], state.colorMask[1],
                state.colorMask[2], state.colorMask[3]);
    glDepthMask(state.depthMask);
    if (state.blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (state.depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (state.scissorTest) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    if (state.cullFace) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (state.stencilTest) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(state.texture0));
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(state.texture1));
    glActiveTexture(static_cast<GLenum>(state.activeTexture));
    glBindVertexArray(static_cast<GLuint>(state.vertexArray));
    glUseProgram(static_cast<GLuint>(state.program));
}

GLuint compileFrameGenShader(GLenum type, const char *source) {
    const GLuint shader = glCreateShader(type);
    if (!shader) return 0;
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled != GL_TRUE) {
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

void deleteFrameGenObjects() {
    if (tFrameGen.program) glDeleteProgram(tFrameGen.program);
    if (tFrameGen.vertexArray) glDeleteVertexArrays(1, &tFrameGen.vertexArray);
    const GLuint textures[] = {tFrameGen.previousTexture, tFrameGen.currentTexture};
    if (textures[0] || textures[1]) glDeleteTextures(2, textures);
}

bool ensureFrameGenPipeline(EGLContext context, EGLint width, EGLint height) {
    if (tFrameGen.context != EGL_NO_CONTEXT &&
        (tFrameGen.context != context || tFrameGen.width != width ||
         tFrameGen.height != height)) {
        if (tFrameGen.context == context) deleteFrameGenObjects();
        tFrameGen = {};
    }
    if (tFrameGen.ready) return true;
    if (tFrameGen.unavailable) return false;

    tFrameGen.context = context;
    tFrameGen.width = width;
    tFrameGen.height = height;

    static constexpr char vertexSource[] = R"GLSL(#version 300 es
out vec2 vUv;
void main() {
    vec2 p = gl_VertexID == 0 ? vec2(-1.0, -1.0) :
             (gl_VertexID == 1 ? vec2(3.0, -1.0) : vec2(-1.0, 3.0));
    vUv = p * 0.5 + 0.5;
    gl_Position = vec4(p, 0.0, 1.0);
}
)GLSL";
    static constexpr char fragmentSource[] = R"GLSL(#version 300 es
precision mediump float;
in vec2 vUv;
uniform sampler2D uPrevious;
uniform sampler2D uCurrent;
uniform float uBlend;
out vec4 outColor;
void main() {
    outColor = mix(texture(uPrevious, vUv), texture(uCurrent, vUv), uBlend);
}
)GLSL";

    const GLuint vertexShader = compileFrameGenShader(GL_VERTEX_SHADER, vertexSource);
    const GLuint fragmentShader = compileFrameGenShader(GL_FRAGMENT_SHADER, fragmentSource);
    if (!vertexShader || !fragmentShader) {
        if (vertexShader) glDeleteShader(vertexShader);
        if (fragmentShader) glDeleteShader(fragmentShader);
        tFrameGen.unavailable = true;
        return false;
    }

    tFrameGen.program = glCreateProgram();
    if (tFrameGen.program) {
        glAttachShader(tFrameGen.program, vertexShader);
        glAttachShader(tFrameGen.program, fragmentShader);
        glLinkProgram(tFrameGen.program);
    }
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);

    GLint linked = GL_FALSE;
    if (tFrameGen.program) glGetProgramiv(tFrameGen.program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        if (tFrameGen.program) glDeleteProgram(tFrameGen.program);
        tFrameGen.program = 0;
        tFrameGen.unavailable = true;
        return false;
    }

    tFrameGen.previousSampler = glGetUniformLocation(tFrameGen.program, "uPrevious");
    tFrameGen.currentSampler = glGetUniformLocation(tFrameGen.program, "uCurrent");
    tFrameGen.blendUniform = glGetUniformLocation(tFrameGen.program, "uBlend");
    if (tFrameGen.previousSampler < 0 || tFrameGen.currentSampler < 0 ||
        tFrameGen.blendUniform < 0) {
        deleteFrameGenObjects();
        tFrameGen.unavailable = true;
        return false;
    }

    glGenVertexArrays(1, &tFrameGen.vertexArray);
    GLuint textures[2]{};
    glGenTextures(2, textures);
    tFrameGen.previousTexture = textures[0];
    tFrameGen.currentTexture = textures[1];
    if (!tFrameGen.vertexArray || !tFrameGen.previousTexture ||
        !tFrameGen.currentTexture) {
        deleteFrameGenObjects();
        tFrameGen = {};
        tFrameGen.context = context;
        tFrameGen.width = width;
        tFrameGen.height = height;
        tFrameGen.unavailable = true;
        return false;
    }

    glActiveTexture(GL_TEXTURE0);
    for (GLuint texture : textures) {
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    }
    tFrameGen.ready = true;
    return true;
}

bool drawFrameGenMix(float blend) {
    if (!tFrameGen.ready) return false;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glViewport(0, 0, tFrameGen.width, tFrameGen.height);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);

    glUseProgram(tFrameGen.program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tFrameGen.previousTexture);
    glUniform1i(tFrameGen.previousSampler, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, tFrameGen.currentTexture);
    glUniform1i(tFrameGen.currentSampler, 1);
    glUniform1f(tFrameGen.blendUniform, std::clamp(blend, 0.0f, 1.0f));
    glBindVertexArray(tFrameGen.vertexArray);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
}


using EglPresentationTimeAndroidFn =
    EGLBoolean (*)(EGLDisplay, EGLSurface, std::int64_t);

EglPresentationTimeAndroidFn eglPresentationTimeAndroid() {
    static auto function = reinterpret_cast<EglPresentationTimeAndroidFn>(
        eglGetProcAddress("eglPresentationTimeANDROID"));
    gFrameGenPresentationApiReady.store(function != nullptr, std::memory_order_release);
    return function;
}

bool setFrameGenPresentationTime(EGLDisplay display, EGLSurface surface,
                                 std::int64_t presentationTimeNs) {
    const auto function = eglPresentationTimeAndroid();
    return function && function(display, surface, presentationTimeNs) == EGL_TRUE;
}

std::int64_t gameFrameIntervalNs() {
    return std::clamp<std::int64_t>(
        gGameFrameIntervalNs.load(std::memory_order_relaxed),
        2'000'000, 100'000'000);
}

void recordOutputPresent(EGLBoolean result) {
    if (result != EGL_TRUE) return;
    using Clock = std::chrono::steady_clock;
    static thread_local auto sampleStart = Clock::now();
    static thread_local std::uint32_t count = 0;
    ++count;
    const auto now = Clock::now();
    const auto elapsed = now - sampleStart;
    if (elapsed >= std::chrono::seconds(1)) {
        const double elapsedMs =
            std::chrono::duration<double, std::milli>(elapsed).count();
        const float fps = elapsedMs > 0.0
            ? static_cast<float>(static_cast<double>(count) * 1000.0 / elapsedMs)
            : 0.0f;
        gFrameGenOutputFps.store(fps, std::memory_order_relaxed);
        count = 0;
        sampleStart = now;
    }
}

// Every source frame after the first produces exactly one blended intermediate
// present followed by the original native frame. The game loop is never throttled.
// Android presentation timestamps are used when supported so BufferQueue can place
// the two submitted buffers half a source-frame apart without sleeping the render thread.
bool tryFrameGenPresent(EGLDisplay display, EGLSurface surface,
                        EglSwapBuffersFn original, EGLBoolean &result) {
    if (!gFrameGenEnabled.load(std::memory_order_relaxed) ||
        !gModuleEnabled.load(std::memory_order_relaxed)) {
        tFrameGen.hasPrevious = false;
        tFrameGen.lastNativePresentationNs = 0;
        return false;
    }

    const EGLContext context = eglGetCurrentContext();
    EGLint width = 0;
    EGLint height = 0;
    if (context == EGL_NO_CONTEXT ||
        eglQuerySurface(display, surface, EGL_WIDTH, &width) != EGL_TRUE ||
        eglQuerySurface(display, surface, EGL_HEIGHT, &height) != EGL_TRUE ||
        width <= 0 || height <= 0) {
        tFrameGen.hasPrevious = false;
        tFrameGen.lastNativePresentationNs = 0;
        return false;
    }

    FrameGenGlState state;
    captureFrameGenGlState(state);
    if (state.drawFramebuffer != 0 || state.readFramebuffer != 0) {
        tFrameGen.hasPrevious = false;
        tFrameGen.lastNativePresentationNs = 0;
        return false;
    }

    if (!ensureFrameGenPipeline(context, width, height)) {
        restoreFrameGenGlState(state);
        tFrameGen.hasPrevious = false;
        tFrameGen.lastNativePresentationNs = 0;
        return false;
    }

    // Save this real game frame before touching the default framebuffer.
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tFrameGen.currentTexture);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, width, height);

    const auto nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const std::int64_t intervalNs = gameFrameIntervalNs();
    const bool presentationTimeAvailable =
        eglPresentationTimeAndroid() != nullptr;

    // The first native frame seeds history; every later native frame gets one
    // generated midpoint and then its own unmodified presentation.
    if (!tFrameGen.hasPrevious) {
        tFrameGen.hasPrevious = true;
        std::swap(tFrameGen.previousTexture, tFrameGen.currentTexture);
        const std::int64_t nativeTimeNs = nowNs + intervalNs;
        if (presentationTimeAvailable &&
            setFrameGenPresentationTime(display, surface, nativeTimeNs)) {
            tFrameGen.lastNativePresentationNs = nativeTimeNs;
        } else {
            tFrameGen.lastNativePresentationNs = 0;
        }
        restoreFrameGenGlState(state);
        return false; // Caller submits the first native frame once.
    }

    const std::int64_t halfIntervalNs = std::max<std::int64_t>(
        intervalNs / 2, 1'000'000);
    std::int64_t generatedTimeNs = nowNs + halfIntervalNs;
    std::int64_t nativeTimeNs = generatedTimeNs + halfIntervalNs;

    if (presentationTimeAvailable && tFrameGen.lastNativePresentationNs > 0) {
        const std::int64_t plannedGenerated =
            tFrameGen.lastNativePresentationNs + halfIntervalNs;
        const std::int64_t plannedNative =
            tFrameGen.lastNativePresentationNs + intervalNs;
        // Keep timestamps in the future after a hitch; don't submit stale PTS values.
        if (plannedGenerated > nowNs + 250'000) {
            generatedTimeNs = plannedGenerated;
            nativeTimeNs = std::max(plannedNative, generatedTimeNs + 1'000'000);
        }
    }

    const float blend = static_cast<float>(
        gFrameGenBlendPercent.load(std::memory_order_relaxed)) / 100.0f;

    // Present one intermediate frame between the previous and current native frames.
    if (!drawFrameGenMix(blend)) {
        restoreFrameGenGlState(state);
        tFrameGen.hasPrevious = false;
        tFrameGen.lastNativePresentationNs = 0;
        return false;
    }

    bool generatedTimestampSet = false;
    if (presentationTimeAvailable) {
        generatedTimestampSet = setFrameGenPresentationTime(
            display, surface, generatedTimeNs);
    }
    const EGLBoolean generatedResult = original(display, surface);
    recordOutputPresent(generatedResult);
    if (generatedResult != EGL_TRUE) {
        // Recover by submitting the actual game frame instead of dropping it.
        if (drawFrameGenMix(1.0f)) {
            restoreFrameGenGlState(state);
            result = original(display, surface);
            recordOutputPresent(result);
        } else {
            restoreFrameGenGlState(state);
            result = generatedResult;
        }
        tFrameGen.hasPrevious = false;
        tFrameGen.lastNativePresentationNs = 0;
        return true;
    }

    // Repaint the exact current game frame into the new back buffer and queue it
    // after the generated midpoint. No frame-rate threshold is used here.
    if (!drawFrameGenMix(1.0f)) {
        restoreFrameGenGlState(state);
        result = original(display, surface);
        recordOutputPresent(result);
        tFrameGen.hasPrevious = false;
        tFrameGen.lastNativePresentationNs = 0;
        return true;
    }

    if (presentationTimeAvailable && generatedTimestampSet) {
        if (!setFrameGenPresentationTime(display, surface, nativeTimeNs)) {
            tFrameGen.lastNativePresentationNs = 0;
        }
    }
    restoreFrameGenGlState(state);
    result = original(display, surface);
    recordOutputPresent(result);

    if (result == EGL_TRUE) {
        std::swap(tFrameGen.previousTexture, tFrameGen.currentTexture);
        tFrameGen.lastNativePresentationNs =
            (presentationTimeAvailable && generatedTimestampSet) ? nativeTimeNs : 0;
        gFrameGenActive.store(true, std::memory_order_relaxed);
    } else {
        tFrameGen.hasPrevious = false;
        tFrameGen.lastNativePresentationNs = 0;
    }
    return true;
}
EGLBoolean swapBuffersDetour(EGLDisplay display, EGLSurface surface) {
    const auto original = functionFrom<EglSwapBuffersFn>(gOriginalSwapBuffers);
    if (!original) return EGL_FALSE;

    const bool moduleActive = gModuleEnabled.load(std::memory_order_relaxed);
    const bool disableVsync = moduleActive &&
        (gDisableVsync.load(std::memory_order_relaxed) ||
         gFrameGenEnabled.load(std::memory_order_relaxed));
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
    gFrameGenActive.store(false, std::memory_order_relaxed);
    EGLBoolean frameGenResult = EGL_FALSE;
    if (moduleActive && tryFrameGenPresent(
            display, surface, original, frameGenResult)) {
        return frameGenResult;
    }
    const EGLBoolean passthroughResult = original(display, surface);
    detail::recordOutputPresent(passthroughResult);
    return passthroughResult;
}

EGLBoolean swapIntervalDetour(EGLDisplay display, EGLint interval) {
    const auto original = functionFrom<EglSwapIntervalFn>(gOriginalSwapInterval);
    if (!original) return EGL_FALSE;

    tIntervalDisplay = display;
    tIntervalSurface = tCurrentDisplay == display ? tCurrentDrawSurface : EGL_NO_SURFACE;
    tRequestedSwapInterval = interval;
    tHasRequestedSwapInterval = tIntervalSurface != EGL_NO_SURFACE;

    const bool moduleActive = gModuleEnabled.load(std::memory_order_relaxed);
    const bool disableVsync = moduleActive &&
        (gDisableVsync.load(std::memory_order_relaxed) ||
         gFrameGenEnabled.load(std::memory_order_relaxed));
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

bool resetSimpleBindingCache(SimpleBindingCache &cache, GLenum bindingQuery) {
    const EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        cache.valid = false;
        return false;
    }
    const std::uint64_t epoch = gContextEpoch.load(std::memory_order_acquire);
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
    const EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tFramebufferCache.valid = false;
        return false;
    }
    const std::uint64_t epoch = gContextEpoch.load(std::memory_order_acquire);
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
    gContextEpoch.fetch_add(1, std::memory_order_acq_rel);
    tProgramCache.valid = false;
    invalidateTextureCache();
    tArrayBufferCache.valid = false;
    tVertexArrayCache.valid = false;
    tFramebufferCache.valid = false;
}

bool bufferCacheRequested() {
    return gModuleEnabled.load(std::memory_order_relaxed) &&
           gBufferBindCache.load(std::memory_order_relaxed) &&
           gBufferBindCacheReady.load(std::memory_order_acquire);
}
void bindBufferDetour(GLenum target, GLuint buffer) {
    const auto original = functionFrom<GlBindBufferFn>(gOriginalBindBuffer);
    if (!original) return;
    if (target != GL_ARRAY_BUFFER) { original(target, buffer); return; }
    if (!bufferCacheRequested()) {
        tArrayBufferCache.valid = false;
        original(target, buffer);
        return;
    }
    if (!resetSimpleBindingCache(tArrayBufferCache, GL_ARRAY_BUFFER_BINDING)) {
        original(target, buffer);
        return;
    }
    if (tArrayBufferCache.value == buffer) {
        gSkippedBufferCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(target, buffer);
    tArrayBufferCache.value = buffer;
    tArrayBufferCache.valid = true;
}
void deleteBuffersDetour(GLsizei count, const GLuint *buffers) {
    const auto original = functionFrom<GlDeleteBuffersFn>(gOriginalDeleteBuffers);
    if (original) original(count, buffers);
    invalidateGlStateCaches();
}

bool vertexArrayCacheRequested() {
    return gModuleEnabled.load(std::memory_order_relaxed) &&
           gVertexArrayBindCache.load(std::memory_order_relaxed) &&
           gVertexArrayBindCacheReady.load(std::memory_order_acquire);
}
void bindVertexArrayDetour(GLuint array) {
    const auto original = functionFrom<GlBindVertexArrayFn>(gOriginalBindVertexArray);
    if (!original) return;
    if (!vertexArrayCacheRequested()) {
        tVertexArrayCache.valid = false;
        original(array);
        return;
    }
    if (!resetSimpleBindingCache(tVertexArrayCache, GL_VERTEX_ARRAY_BINDING)) {
        original(array);
        return;
    }
    if (tVertexArrayCache.value == array) {
        gSkippedVertexArrayCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(array);
    tVertexArrayCache.value = array;
    tVertexArrayCache.valid = true;
}
void deleteVertexArraysDetour(GLsizei count, const GLuint *arrays) {
    const auto original = functionFrom<GlDeleteVertexArraysFn>(gOriginalDeleteVertexArrays);
    if (original) original(count, arrays);
    invalidateGlStateCaches();
}

bool framebufferCacheRequested() {
    return gModuleEnabled.load(std::memory_order_relaxed) &&
           gFramebufferBindCache.load(std::memory_order_relaxed) &&
           gFramebufferBindCacheReady.load(std::memory_order_acquire);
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
        tFramebufferCache.valid = false;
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
        gSkippedFramebufferCalls.fetch_add(1, std::memory_order_relaxed);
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
    if (original) original(count, framebuffers);
    invalidateGlStateCaches();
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
        const bool maximumFps = performanceCapable;
        if (!gManualCacheOverride.load(std::memory_order_relaxed)) {
            gProgramBindCache.store(performanceCapable && gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        if (!gManualTextureCacheOverride.load(std::memory_order_relaxed)) {
            gTextureBindCache.store(performanceCapable && gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        }
        // Avoid buffer/VAO/FBO detours in the hot render path.
        gBufferBindCache.store(false, std::memory_order_relaxed);
        gVertexArrayBindCache.store(false, std::memory_order_relaxed);
        gFramebufferBindCache.store(false, std::memory_order_relaxed);
        if (!gManualVsyncOverride.load(std::memory_order_relaxed)) {
            gDisableVsync.store(maximumFps, std::memory_order_relaxed);
        }
    }

    invalidateGlStateCaches();
    refreshSettingsSchema();
}

void onConfigChanged(std::string_view, std::string_view key,
                     std::string_view value) {
    const bool enabled = parseBool(value);
    if (key == "show_fps") {
        gShowFps.store(enabled, std::memory_order_relaxed);
    } else if (key == "framegen_enabled") {
        gFrameGenEnabled.store(enabled, std::memory_order_relaxed);
        gFrameGenActive.store(false, std::memory_order_relaxed);
    } else if (key == "framegen_blend_percent") {
        gFrameGenBlendPercent.store(
            std::clamp(parseIntegerSetting(value, 50), 5, 95),
            std::memory_order_relaxed);
    } else if (key == "disable_vsync") {
        gManualVsyncOverride.store(true, std::memory_order_relaxed);
        gDisableVsync.store(enabled, std::memory_order_relaxed);
    } else if (key == "program_bind_cache") {
        gManualCacheOverride.store(true, std::memory_order_relaxed);
        gProgramBindCache.store(enabled && gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
    } else if (key == "texture_bind_cache") {
        gManualTextureCacheOverride.store(true, std::memory_order_relaxed);
        gTextureBindCache.store(enabled && gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "buffer_bind_cache") {
        gManualBufferCacheOverride.store(true, std::memory_order_relaxed);
        gBufferBindCache.store(enabled && gBufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "vertex_array_bind_cache") {
        gManualVertexArrayCacheOverride.store(true, std::memory_order_relaxed);
        gVertexArrayBindCache.store(enabled && gVertexArrayBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "framebuffer_bind_cache") {
        gManualFramebufferCacheOverride.store(true, std::memory_order_relaxed);
        gFramebufferBindCache.store(enabled && gFramebufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "chunk_lod_enabled") {
        gChunkLodEnabled.store(enabled, std::memory_order_relaxed);
    } else if (key == "chunk_lod_start_chunks") {
        gChunkLodStartChunks.store(std::clamp(parseChunkDistance(value, 6), 1, 22), std::memory_order_relaxed);
    } else if (key == "tight_fog_enabled") {
        gTightFogEnabled.store(enabled, std::memory_order_relaxed);
    } else if (key == "tight_fog_start_chunks") {
        gTightFogStartChunks.store(std::clamp(parseChunkDistance(value, 6), 1, 22), std::memory_order_relaxed);
    } else if (key == "adaptive_guard") {
        gAdaptiveGuardEnabled.store(enabled, std::memory_order_relaxed);
        if (!enabled) gFrameSpikeGuard.store(false, std::memory_order_relaxed);
    } else if (key == "android_performance_hints") {
        gPerformanceHintEnabled.store(enabled, std::memory_order_relaxed);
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
        gManualBufferCacheOverride.store(false, std::memory_order_relaxed);
        gManualVertexArrayCacheOverride.store(false, std::memory_order_relaxed);
        gManualFramebufferCacheOverride.store(false, std::memory_order_relaxed);
        if (gAutoOptimize.load(std::memory_order_relaxed)) {
            applyAutomaticProfile();
        } else {
            gDisableVsync.store(false, std::memory_order_relaxed);
            gProgramBindCache.store(false, std::memory_order_relaxed);
            gTextureBindCache.store(false, std::memory_order_relaxed);
            gBufferBindCache.store(false, std::memory_order_relaxed);
            gVertexArrayBindCache.store(false, std::memory_order_relaxed);
            gFramebufferBindCache.store(false, std::memory_order_relaxed);
            invalidateGlStateCaches();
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
    schema.category("framegen", "FrameGen",
                    "2× frame generation: one blended intermediate frame between every pair of native game frames.")
          .category("automatic", "Automatic optimization",
                    "Detects your Android device and selects a safe performance profile.")
          .category("manual", "Manual settings",
                    "Manual changes override the matching automatic setting until reset.")
          .category("terrain", "Terrain optimization",
                    "Native terrain LOD and distance-fog controls, without replacing shader or material assets.")
          .defaultCategory("framegen");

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

    const bool memoryMonitorReady = gMemoryMonitorReady.load(std::memory_order_acquire);
    const bool memoryPressure = gMemoryPressure.load(std::memory_order_relaxed);
    const int availableMemoryMb = gMemoryAvailableMb.load(std::memory_order_relaxed);
    std::string resourceStatus = std::string("Memory monitor: ") +
        (memoryMonitorReady ? (memoryPressure ? "pressure detected" : "no pressure") :
                              "checking / unavailable");
    if (availableMemoryMb >= 0) {
        resourceStatus += " | MemAvailable: " + std::to_string(availableMemoryMb) + " MB";
    } else if (memoryMonitorReady) {
        resourceStatus += " | Source: PSI";
    }
    resourceStatus += " | Android performance hints: ";
    resourceStatus += gPerformanceHintReady.load(std::memory_order_acquire)
        ? "active on render thread"
        : (gPerformanceHintApiReady.load(std::memory_order_acquire)
            ? "API available; waiting for render thread"
            : "not exposed by OS");
    addInfoNode(schema, "resource_status", "automatic", "Runtime status",
                resourceStatus);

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

    pl::modmenu::ConfigNodeV2 adaptiveGuardNode;
    adaptiveGuardNode.id = "adaptive_guard";
    adaptiveGuardNode.key = "adaptive_guard";
    adaptiveGuardNode.category = "automatic";
    adaptiveGuardNode.title = "Adaptive stutter & memory guard";
    adaptiveGuardNode.description = "Monitors Android memory-pressure PSI (or available RAM fallback) and repeated long frames. Temporarily switches terrain to Low LOD at 2 chunks, then restores your setting when stable.";
    adaptiveGuardNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    adaptiveGuardNode.defaultValue = "true";
    adaptiveGuardNode.currentValue = gAdaptiveGuardEnabled.load(std::memory_order_relaxed) ? "true" : "false";
    adaptiveGuardNode.hasCurrentValue = true;
    schema.node(std::move(adaptiveGuardNode));

    pl::modmenu::ConfigNodeV2 performanceHintNode;
    performanceHintNode.id = "android_performance_hints";
    performanceHintNode.key = "android_performance_hints";
    performanceHintNode.category = "automatic";
    performanceHintNode.title = "Android render-thread performance hints";
    performanceHintNode.description = "Uses Android PerformanceHintManager when available to target 120 Hz for the EGL present thread. Android chooses scheduling and cores; no CPU affinity or frequency lock is forced.";
    performanceHintNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    performanceHintNode.defaultValue = "true";
    performanceHintNode.currentValue = gPerformanceHintEnabled.load(std::memory_order_relaxed) ? "true" : "false";
    performanceHintNode.hasCurrentValue = true;
    schema.node(std::move(performanceHintNode));

    addInfoNode(schema, "resource_guard_info", "automatic", "Resource guard",
                "The RAM guard detects memory pressure and reduces terrain detail temporarily; it does not forcibly free Minecraft-owned allocations. Android performance hints are optional and are ignored safely when the OS API is unavailable.");

    const std::string overrideStatus =
        std::string("VSync: ") +
        (gManualVsyncOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic") +
        " | Program cache: " +
        (gManualCacheOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic") +
        " | Texture cache: " +
        (gManualTextureCacheOverride.load(std::memory_order_relaxed) ? "Manual" : "Automatic");
    addInfoNode(schema, "override_status", "automatic", "Control status",
                overrideStatus);

    addInfoNode(schema, "framegen_multiplier", "framegen",
                "Frame generation mode",
                "2× — one generated intermediate frame between every pair of native game frames. The first native frame seeds history; every later native frame submits a blended midpoint plus the real frame. No 60 FPS threshold and no source-FPS cap.");

    pl::modmenu::ConfigNodeV2 frameGenNode;
    frameGenNode.id = "framegen_enabled";
    frameGenNode.key = "framegen_enabled";
    frameGenNode.category = "framegen";
    frameGenNode.title = "Enable FrameGen 2×";
    frameGenNode.description = "Generate one blended intermediate frame between every pair of real game frames, regardless of native FPS.";
    frameGenNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    frameGenNode.defaultValue = "true";
    frameGenNode.currentValue = gFrameGenEnabled.load(std::memory_order_relaxed) ? "true" : "false";
    frameGenNode.hasCurrentValue = true;
    schema.node(std::move(frameGenNode));

    pl::modmenu::ConfigNodeV2 frameGenBlend;
    frameGenBlend.id = "framegen_blend_percent";
    frameGenBlend.key = "framegen_blend_percent";
    frameGenBlend.category = "framegen";
    frameGenBlend.title = "Interpolation blend";
    frameGenBlend.description = "Controls the mix toward the next game frame. Higher values favor the current frame; cross-fade ghosting is possible.";
    frameGenBlend.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    frameGenBlend.defaultValue = "50";
    frameGenBlend.currentValue = std::to_string(gFrameGenBlendPercent.load(std::memory_order_relaxed));
    frameGenBlend.hasCurrentValue = true;
    frameGenBlend.minValue = "5";
    frameGenBlend.maxValue = "95";
    frameGenBlend.step = "5";
    frameGenBlend.unit = "%";
    schema.node(std::move(frameGenBlend));

    addInfoNode(schema, "framegen_status", "framegen", "FrameGen status",
                std::string("Mode: 2× one midpoint per native frame | Presentation timestamps: ") +
                (gFrameGenPresentationApiReady.load(std::memory_order_acquire)
                    ? "available" : "checking / fallback") +
                " | The interpolation is a temporal cross-fade, not motion-vector optical flow.");

    pl::modmenu::ConfigNodeV2 fpsNode;
    fpsNode.id = "show_fps";
    fpsNode.key = "show_fps";
    fpsNode.category = "framegen";
    fpsNode.title = "Game FPS / submitted presents HUD";
    fpsNode.description = "Show real game-rendered FPS separately from successful EGL buffer submissions. With FrameGen active, submissions should approach 2× game FPS.";
    fpsNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    fpsNode.defaultValue = "false";
    fpsNode.currentValue = gShowFps.load(std::memory_order_relaxed) ? "true" : "false";
    fpsNode.hasCurrentValue = true;
    schema.node(std::move(fpsNode));

    addInfoNode(schema, "framegen_timing", "framegen",
                "Frame presentation",
                "Uses Android presentation timestamps when the EGL extension is available to queue the midpoint at half a source-frame interval and the native frame at the next interval. No sleep or explicit frame-rate cap is inserted into the game loop.");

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


    const bool terrainLodReady = gTerrainLodHookReady.load(std::memory_order_acquire);
    const bool terrainFogReady = gTerrainFogHookReady.load(std::memory_order_acquire);
    const bool chunkLodEnabled = gChunkLodEnabled.load(std::memory_order_relaxed);

    pl::modmenu::ConfigNodeV2 chunkLodToggle;
    chunkLodToggle.id = "chunk_lod_enabled";
    chunkLodToggle.key = "chunk_lod_enabled";
    chunkLodToggle.category = "terrain";
    chunkLodToggle.title = "Chunk LOD";
    chunkLodToggle.description = "Use Bedrock's native low-detail terrain LOD beyond the selected horizontal distance.";
    chunkLodToggle.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    chunkLodToggle.defaultValue = "true";
    chunkLodToggle.currentValue = chunkLodEnabled ? "true" : "false";
    chunkLodToggle.hasCurrentValue = true;
    chunkLodToggle.disabled = !terrainLodReady;
    schema.node(std::move(chunkLodToggle));

    pl::modmenu::ConfigNodeV2 chunkLodStart;
    chunkLodStart.id = "chunk_lod_start_chunks";
    chunkLodStart.key = "chunk_lod_start_chunks";
    chunkLodStart.category = "terrain";
    chunkLodStart.title = "Chunk LOD start";
    chunkLodStart.description = "Switch to the engine's Low terrain LOD after this camera distance.";
    chunkLodStart.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    chunkLodStart.defaultValue = "4";
    chunkLodStart.currentValue = std::to_string(gChunkLodStartChunks.load(std::memory_order_relaxed));
    chunkLodStart.hasCurrentValue = true;
    chunkLodStart.minValue = "1";
    chunkLodStart.maxValue = "22";
    chunkLodStart.step = "1";
    chunkLodStart.unit = "chunks";
    chunkLodStart.disabled = !terrainLodReady;
    schema.node(std::move(chunkLodStart));

    pl::modmenu::ConfigNodeV2 tightFogToggle;
    tightFogToggle.id = "tight_fog_enabled";
    tightFogToggle.key = "tight_fog_enabled";
    tightFogToggle.category = "terrain";
    tightFogToggle.title = "Tight Fog";
    tightFogToggle.description = "Terrain distance fog only; fixed two-chunk fade. Requires Chunk LOD and leaves water, lava and powder-snow fog native.";
    tightFogToggle.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    tightFogToggle.defaultValue = "false";
    tightFogToggle.currentValue = gTightFogEnabled.load(std::memory_order_relaxed) ? "true" : "false";
    tightFogToggle.hasCurrentValue = true;
    tightFogToggle.disabled = !terrainFogReady || !chunkLodEnabled;
    schema.node(std::move(tightFogToggle));

    pl::modmenu::ConfigNodeV2 tightFogStart;
    tightFogStart.id = "tight_fog_start_chunks";
    tightFogStart.key = "tight_fog_start_chunks";
    tightFogStart.category = "terrain";
    tightFogStart.title = "Tight Fog start";
    tightFogStart.description = "Start terrain fog at this camera distance. The fade always spans two chunks.";
    tightFogStart.type = pl::modmenu::ConfigControlTypeV2::SliderInt;
    tightFogStart.defaultValue = "6";
    tightFogStart.currentValue = std::to_string(gTightFogStartChunks.load(std::memory_order_relaxed));
    tightFogStart.hasCurrentValue = true;
    tightFogStart.minValue = "1";
    tightFogStart.maxValue = "22";
    tightFogStart.step = "1";
    tightFogStart.unit = "chunks";
    tightFogStart.disabled = !terrainFogReady || !chunkLodEnabled;
    schema.node(std::move(tightFogStart));

    addInfoNode(schema, "terrain_hook_status", "terrain", "Native terrain hook status",
                std::string("Chunk LOD: ") + (terrainLodReady ? "ready" : "unavailable") +
                " | Tight Fog: " + (terrainFogReady ? "ready" : "unavailable") +
                " | Legacy custom material/shader injection: not used");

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
                "Balanced and Maximum FPS profiles enable program and texture caches when available and disable VSync. Buffer, vertex-array and framebuffer detours are not installed in this low-overhead profile. The FPS HUD is off by default. Manual controls above always take priority.");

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
    mSelf.getLogger().info("Sodium+ 1.5.2 loaded for arm64-v8a / Minecraft 1.26.66");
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
    detail::resolvePerformanceHintApi();
    if (!mMemoryMonitorThread.joinable()) {
        mMemoryMonitorRunning.store(true, std::memory_order_release);
        mMemoryMonitorThread = std::thread([this] {
            while (mMemoryMonitorRunning.load(std::memory_order_acquire)) {
                if (detail::gModuleEnabled.load(std::memory_order_relaxed) &&
                    detail::gAdaptiveGuardEnabled.load(std::memory_order_relaxed)) {
                    const auto sample = detail::sampleMemoryPressure();
                    if (sample.valid) {
                        detail::gMemoryPressure.store(sample.pressure, std::memory_order_relaxed);
                        detail::gMemoryMonitorReady.store(true, std::memory_order_release);
                        detail::gMemoryAvailableMb.store(sample.availableMb, std::memory_order_relaxed);
                    } else {
                        detail::gMemoryMonitorReady.store(false, std::memory_order_release);
                    }
                }
                for (int i = 0; i < 10 &&
                     mMemoryMonitorRunning.load(std::memory_order_acquire); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                }
            }
        });
    } else {
        mMemoryMonitorRunning.store(true, std::memory_order_release);
    }
    detail::applyAutomaticProfile();
    if (!hooksReady) {
        mSelf.getLogger().warn("EGL swap hook unavailable; FPS HUD and frame sampling will be unavailable");
    }
    if (!detail::gProgramBindCacheReady.load(std::memory_order_acquire)) {
        mSelf.getLogger().warn("GL program-bind cache unavailable; it remains safely disabled");
    }

    mSelf.getLogger().info("Sodium+ enabled; EGL present hook: {}",
                           hooksReady ? "ready" : "unavailable");
    detail::refreshSettingsSchema();
    return true;
}

bool BedrockSodiumMod::disable() {
    detail::gModuleEnabled.store(false, std::memory_order_relaxed);
    mMemoryMonitorRunning.store(false, std::memory_order_release);
    if (mMemoryMonitorThread.joinable()) mMemoryMonitorThread.join();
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
    detail::gTerrainLodHookReady.store(false, std::memory_order_relaxed);
    detail::gTerrainFogHookReady.store(false, std::memory_order_relaxed);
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

    // Do not detour high-frequency buffer, VAO or framebuffer binds in the
    // low-overhead profile: bookkeeping can outweigh duplicate-call savings
    // on mobile drivers. Program and texture caches remain available.
    // Do not inject Volt's old RenderChunk material or shader assets. Resolve
    // native LevelRendererPlayer methods via RTTI-backed primary-vtable entries.
    const auto setupFogAddress = pl::memory::resolveVtableFunction(
        "19LevelRendererPlayer",
        detail::kLevelRendererPlayerSetupFogVtableSlot,
        "libminecraftpe.so");
    if (setupFogAddress != 0) {
        mSetupFogHook = pl::memory::HookHandle(
            reinterpret_cast<void *>(setupFogAddress),
            reinterpret_cast<void *>(&detail::levelRendererPlayerSetupFogDetour),
            &detail::gOriginalSetupFog);
    }

    const auto recalculateDistanceAddress = pl::memory::resolveVtableFunction(
        "19LevelRendererPlayer",
        detail::kLevelRendererPlayerRecalculateRenderDistanceVtableSlot,
        "libminecraftpe.so");
    if (recalculateDistanceAddress != 0) {
        mRecalculateRenderDistanceHook = pl::memory::HookHandle(
            reinterpret_cast<void *>(recalculateDistanceAddress),
            reinterpret_cast<void *>(&detail::levelRendererPlayerRecalculateRenderDistanceDetour),
            &detail::gOriginalRecalculateRenderDistance);
    }

    const bool setupFogReady = mSetupFogHook.installed();
    const bool recalculateDistanceReady = mRecalculateRenderDistanceHook.installed();
    const bool terrainLodReady = setupFogReady || recalculateDistanceReady;
    detail::gTerrainFogHookReady.store(setupFogReady, std::memory_order_release);
    detail::gTerrainLodHookReady.store(terrainLodReady, std::memory_order_release);

    if (setupFogReady) {
        mSelf.getLogger().info(
            "Tight Fog ready: LevelRendererPlayer::setupFog (RTTI primary-vtable slot {})",
            detail::kLevelRendererPlayerSetupFogVtableSlot);
    } else {
        mSelf.getLogger().warn(
            "Tight Fog unavailable: LevelRendererPlayer::setupFog did not resolve/install");
    }
    if (terrainLodReady) {
        mSelf.getLogger().info(
            "Chunk LOD ready: native mFarChunksDistance override (setupFog={}, recalculateRenderDistance={})",
            setupFogReady, recalculateDistanceReady);
    } else {
        mSelf.getLogger().warn(
            "Chunk LOD unavailable: neither native camera hook resolved/installed");
    }


    const bool contextHooksReady = mMakeCurrentHook.installed() && mDestroyContextHook.installed();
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
    if (!programCacheHooksReady) mSelf.getLogger().warn("Program-bind cache unavailable: required hooks did not all install");
    if (!textureCacheHooksReady) mSelf.getLogger().warn("Texture-bind cache unavailable: required hooks did not all install");
    if (!bufferCacheHooksReady) mSelf.getLogger().warn("Array-buffer cache unavailable: required hooks did not all install");
    if (!vertexArrayCacheHooksReady) mSelf.getLogger().warn("Vertex-array cache unavailable: required hooks did not all install");
    if (!framebufferCacheHooksReady) mSelf.getLogger().warn("Framebuffer cache unavailable: required hooks did not all install");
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
    mBindBufferHook.reset();
    mDeleteBuffersHook.reset();
    mBindVertexArrayHook.reset();
    mDeleteVertexArraysHook.reset();
    mBindFramebufferHook.reset();
    mDeleteFramebuffersHook.reset();
    mRecalculateRenderDistanceHook.reset();
    mSetupFogHook.reset();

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
    detail::gOriginalSetupFog = nullptr;
    detail::gOriginalRecalculateRenderDistance = nullptr;
    detail::gTerrainLodHookReady.store(false, std::memory_order_release);
    detail::gTerrainFogHookReady.store(false, std::memory_order_release);
    detail::gProgramBindCacheReady.store(false, std::memory_order_release);
    detail::gTextureBindCacheReady.store(false, std::memory_order_release);
    detail::gBufferBindCacheReady.store(false, std::memory_order_release);
    detail::gVertexArrayBindCacheReady.store(false, std::memory_order_release);
    detail::gFramebufferBindCacheReady.store(false, std::memory_order_release);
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
}

void BedrockSodiumMod::onPresent() {
    if (!mModuleRegistered.load(std::memory_order_acquire)) return;
    using Clock = std::chrono::steady_clock;
    const auto now = Clock::now();
    if (!detail::gModuleEnabled.load(std::memory_order_relaxed)) {
        detail::updateAndroidPerformanceHint(0);
        detail::gFrameSpikeGuard.store(false, std::memory_order_relaxed);
        return;
    }
    static thread_local auto sampleStart = now;
    static thread_local auto lastOverlay = Clock::time_point{};
    static thread_local auto lastPresent = Clock::time_point{};
    static thread_local auto spikeWindowStart = Clock::time_point{};
    static thread_local auto spikeGuardUntil = Clock::time_point{};
    static thread_local std::uint32_t frameCount = 0;
    static thread_local unsigned int spikeCount = 0;
    static thread_local unsigned int frameGenBaselineSamples = 0;
    static thread_local double frameGenBaselineSum = 0.0;
    static thread_local unsigned int frameGenRegressionWindows = 0;
    std::int64_t frameDurationNs = 0;
    if (lastPresent.time_since_epoch().count() != 0) {
        frameDurationNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
            now - lastPresent).count();
        if (frameDurationNs > 30'000'000) {
            if (spikeWindowStart.time_since_epoch().count() == 0 ||
                now - spikeWindowStart > std::chrono::seconds(2)) {
                spikeWindowStart = now;
                spikeCount = 0;
            }
            ++spikeCount;
            if (spikeCount >= 2) {
                spikeGuardUntil = now + std::chrono::seconds(5);
                spikeCount = 0;
                spikeWindowStart = Clock::time_point{};
            }
        } else if (spikeWindowStart.time_since_epoch().count() != 0 &&
                   now - spikeWindowStart > std::chrono::seconds(2)) {
            spikeCount = 0;
            spikeWindowStart = Clock::time_point{};
        }
    }
    lastPresent = now;
    const bool spikeGuardActive =
        spikeGuardUntil.time_since_epoch().count() != 0 && now < spikeGuardUntil;
    detail::gFrameSpikeGuard.store(
        detail::gAdaptiveGuardEnabled.load(std::memory_order_relaxed) && spikeGuardActive,
        std::memory_order_relaxed);
    detail::updateAndroidPerformanceHint(frameDurationNs);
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

        // Track the source game's frame period for optional Android presentation
        // timestamps. Frame generation itself does not wait for these samples.
        if (frameDurationNs >= 2'000'000 && frameDurationNs <= 100'000'000) {
            const auto previous =
                detail::gGameFrameIntervalNs.load(std::memory_order_relaxed);
            const auto smoothed =
                (previous * 3 + frameDurationNs) / 4;
            detail::gGameFrameIntervalNs.store(smoothed, std::memory_order_relaxed);
        }

        sampleStart = now;
        frameCount = 0;
    }

    if (!detail::gShowFps.load(std::memory_order_relaxed)) return;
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
    if (fps > 0.0f) {
        const bool generated = detail::gFrameGenActive.load(std::memory_order_relaxed);
        const float submittedRate =
            detail::gFrameGenOutputFps.load(std::memory_order_relaxed);
        std::snprintf(overlayText, sizeof(overlayText),
                      "Sodium+ | Game %.0f FPS | EGL submissions %.0f/s%s | %.2f ms | GL skips P/T/B/V/F: %llu/%llu/%llu/%llu/%llu | %s",
                      fps, submittedRate, generated ? " (FrameGen 2x)" : "",
                      frameMs, static_cast<unsigned long long>(programSkips),
                      static_cast<unsigned long long>(textureSkips),
                      static_cast<unsigned long long>(bufferSkips),
                      static_cast<unsigned long long>(vertexArraySkips),
                      static_cast<unsigned long long>(framebufferSkips),
                      (programCacheEnabled || textureCacheEnabled || bufferCacheEnabled ||
                       vertexArrayCacheEnabled || framebufferCacheEnabled) ? "cache:on" : "cache:off");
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
