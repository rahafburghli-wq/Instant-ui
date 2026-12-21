#include "mod/BedrockSodium.h"
#include "mod/SodiumPlusConfig.h"
#include "optimizer/DeviceProfile.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <limits>
#include <mutex>
#include <optional>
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
using GlBindBufferFn = void (*)(GLenum, GLuint);
using GlDeleteBuffersFn = void (*)(GLsizei, const GLuint *);
using GlBindVertexArrayFn = void (*)(GLuint);
using GlDeleteVertexArraysFn = void (*)(GLsizei, const GLuint *);
using GlBindFramebufferFn = void (*)(GLenum, GLuint);
using GlDeleteFramebuffersFn = void (*)(GLsizei, const GLuint *);
using GlBindRenderbufferFn = void (*)(GLenum, GLuint);
using GlDeleteRenderbuffersFn = void (*)(GLsizei, const GLuint *);
using GlEnableFn = void (*)(GLenum);
using GlDisableFn = void (*)(GLenum);

constexpr std::string_view ModuleId = "bedrock_sodium.main";

std::atomic<BedrockSodiumMod *> gMod{nullptr};
std::optional<pl::config::ConfigFile<SodiumPlusConfig>> gConfigFile;
std::mutex gConfigFileMutex;
std::atomic<bool> gModuleEnabled{true};
std::atomic<bool> gShowFps{false};
std::atomic<bool> gShowGlStats{false};
std::atomic<int> gHudRefreshMs{500};
std::atomic<bool> gArkeDetected{false};
std::atomic<bool> gCatalystDetected{false};
std::atomic<bool> gAmpereLiteDetected{false};
std::atomic<bool> gFastLeaves{true};
constexpr int kFastLeavesStatusPending = 0;
constexpr int kFastLeavesStatusApplied = 1;
constexpr int kFastLeavesStatusMissing = 2;
constexpr int kFastLeavesStatusFailed = 3;
std::atomic<int> gFastLeavesStatus{kFastLeavesStatusPending};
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
std::atomic<bool> gRenderbufferBindCache{false};
std::atomic<bool> gRenderbufferBindCacheReady{false};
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
// Small texture deletions are journaled so every thread using a shared EGL
// context can invalidate only the bindings that refer to deleted objects.
// A missing/overwritten journal entry safely falls back to a full texture reset.
constexpr GLsizei kMaxScannedDeleteBatch = 4;
constexpr std::size_t kTextureDeletionHistorySize = 64;
struct TextureDeletionEvent {
    std::uint64_t epoch{};
    std::array<GLuint, static_cast<std::size_t>(kMaxScannedDeleteBatch)> objects{};
    std::uint8_t count{}; // zero means a conservative full-cache invalidation
};
std::mutex gTextureDeletionHistoryMutex;
std::array<TextureDeletionEvent, kTextureDeletionHistorySize> gTextureDeletionHistory{};

std::string normalizeModFingerprint(std::string_view text) {
    std::string normalized;
    normalized.reserve(text.size());
    for (unsigned char ch : text) {
        if (std::isalnum(ch)) normalized.push_back(static_cast<char>(std::tolower(ch)));
    }
    return normalized;
}

struct ExternalPerformanceMods {
    bool catalyst{};
    bool ampereLite{};
};

ExternalPerformanceMods detectExternalPerformanceMods(
    const std::filesystem::path &modsDirectory) {
    ExternalPerformanceMods detected;
    std::error_code directoryError;
    std::filesystem::directory_iterator it(modsDirectory, directoryError);
    const std::filesystem::directory_iterator end;
    while (!directoryError && it != end) {
        const auto entry = *it;
        std::error_code entryError;
        if (entry.is_directory(entryError) && !entryError) {
            std::string fingerprint =
                normalizeModFingerprint(entry.path().filename().string());

            // Read only a small manifest header. This works even when a
            // package folder uses a generated ID instead of its display name.
            std::error_code sizeError;
            const auto manifestPath = entry.path() / "manifest.json";
            const auto manifestSize = std::filesystem::file_size(manifestPath, sizeError);
            if (!sizeError && manifestSize > 0 && manifestSize <= 32768) {
                std::ifstream manifest(manifestPath, std::ios::binary);
                if (manifest) {
                    std::string contents;
                    contents.reserve(static_cast<std::size_t>(manifestSize));
                    std::string line;
                    while (contents.size() < 32768 && std::getline(manifest, line)) {
                        contents.append(line);
                        contents.push_back(' ');
                    }
                    fingerprint += normalizeModFingerprint(contents);
                }
            }

            detected.catalyst = detected.catalyst ||
                fingerprint.find("catalyst") != std::string::npos;
            detected.ampereLite = detected.ampereLite ||
                fingerprint.find("amperelite") != std::string::npos ||
                (fingerprint.find("ampere") != std::string::npos &&
                 fingerprint.find("lite") != std::string::npos);
        }
        it.increment(directoryError);
    }
    return detected;
}


bool profileUsesVersionIsolation(const std::filesystem::path &profileRoot) {
    const bool fallback = profileRoot.filename() != "com.mojang";
    const auto metadataPath = profileRoot / "metadata" / "profile.json";
    std::error_code ec;
    const auto size = std::filesystem::file_size(metadataPath, ec);
    if (ec || size == 0 || size > 32768) return fallback;

    std::ifstream metadataFile(metadataPath, std::ios::binary);
    if (!metadataFile) return fallback;
    std::string metadata(static_cast<std::size_t>(size), '\0');
    metadataFile.read(metadata.data(), static_cast<std::streamsize>(metadata.size()));
    if (!metadataFile && !metadataFile.eof()) return fallback;

    const auto key = metadata.find("\"versionIsolation\"");
    if (key == std::string::npos) return fallback;
    const auto colon = metadata.find(':', key);
    if (colon == std::string::npos) return fallback;
    const auto valueStart = metadata.find_first_not_of(" \t\r\n", colon + 1);
    if (valueStart == std::string::npos) return fallback;
    if (metadata.compare(valueStart, 4, "true") == 0) return true;
    if (metadata.compare(valueStart, 5, "false") == 0) return false;
    return fallback;
}

std::string fastLeavesStatusText() {
    switch (gFastLeavesStatus.load(std::memory_order_relaxed)) {
    case kFastLeavesStatusApplied:
        return gFastLeaves.load(std::memory_order_relaxed)
            ? "Fast Leaves is ON for this launch. Opaque leaves are selected."
            : "Fast Leaves is OFF for this launch. Transparent leaves are selected.";
    case kFastLeavesStatusMissing:
        return "Fast Leaves was not applied: options.txt for this instance was not found.";
    case kFastLeavesStatusFailed:
        return "Fast Leaves could not update options.txt. The original file was left intact.";
    default:
        return "Fast Leaves setting saved. Restart Minecraft to apply the change.";
    }
}

int applyFastLeavesToOptions(const std::filesystem::path &modDirectory, bool enabled) {
    // LeviLauncher stores this mod in <app-root>/minecraft/<profile>/mods/<mod>.
    // Follow that profile's own metadata so isolated and shared instances do
    // not write settings into one another.
    const auto profileRoot = modDirectory.parent_path().parent_path();
    const auto minecraftRoot = profileRoot.parent_path();
    const auto appRoot = minecraftRoot.parent_path();
    if (profileRoot.empty() || minecraftRoot.empty() || appRoot.empty()) {
        return kFastLeavesStatusMissing;
    }

    const auto gameRelative =
        std::filesystem::path("games") / "com.mojang" / "minecraftpe" / "options.txt";
    std::array<std::filesystem::path, 5> candidates{};
    std::size_t candidateCount = 0;

    if (profileUsesVersionIsolation(profileRoot)) {
        candidates[candidateCount++] = profileRoot / "internal" / gameRelative;
        candidates[candidateCount++] = profileRoot / "external" / gameRelative;
    } else {
        const auto sharedRoot = minecraftRoot / "_shared";
        candidates[candidateCount++] = sharedRoot / "internal" / gameRelative;
        candidates[candidateCount++] = sharedRoot / "external" / gameRelative;

        // Older LeviLauncher storage layouts used Android/data and the
        // launcher-private data directory instead of the _shared folders.
        const auto androidDirectory = appRoot.parent_path().parent_path();
        const auto packageName = appRoot.filename();
        candidates[candidateCount++] =
            androidDirectory / "data" / packageName / "files" / gameRelative;
        candidates[candidateCount++] =
            std::filesystem::path("/data/user/0") / packageName / gameRelative;
        candidates[candidateCount++] =
            std::filesystem::path("/data/data") / packageName / gameRelative;
    }

    std::filesystem::path optionsPath;
    std::filesystem::file_time_type newestTime{};
    bool haveOptions = false;
    for (std::size_t i = 0; i < candidateCount; ++i) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(candidates[i], ec) || ec) continue;
        const auto size = std::filesystem::file_size(candidates[i], ec);
        if (ec || size == 0 || size > 1024 * 1024) continue;
        const auto modified = std::filesystem::last_write_time(candidates[i], ec);
        if (ec) continue;
        if (!haveOptions || modified > newestTime) {
            optionsPath = candidates[i];
            newestTime = modified;
            haveOptions = true;
        }
    }
    if (!haveOptions) return kFastLeavesStatusMissing;

    std::error_code ec;
    const auto originalSize = std::filesystem::file_size(optionsPath, ec);
    if (ec || originalSize == 0 || originalSize > 1024 * 1024) {
        return kFastLeavesStatusFailed;
    }

    std::ifstream input(optionsPath, std::ios::binary);
    if (!input) return kFastLeavesStatusFailed;
    std::string contents(static_cast<std::size_t>(originalSize), '\0');
    input.read(contents.data(), static_cast<std::streamsize>(contents.size()));
    if (input.gcount() != static_cast<std::streamsize>(contents.size())) {
        return kFastLeavesStatusFailed;
    }
    input.close();

    constexpr std::string_view setting = "gfx_transparentleaves:";
    const std::string desiredValue = enabled ? "0" : "1";
    const auto settingPosition = contents.find(setting);
    if (settingPosition != std::string::npos) {
        const auto valueStart = settingPosition + setting.size();
        const auto valueEnd = contents.find_first_of("\r\n", valueStart);
        const auto replaceEnd = valueEnd == std::string::npos ? contents.size() : valueEnd;
        contents.replace(valueStart, replaceEnd - valueStart, desiredValue);
    } else {
        if (!contents.empty() && contents.back() != '\n' && contents.back() != '\r') {
            contents.push_back('\n');
        }
        contents.append(setting);
        contents.append(desiredValue);
        contents.push_back('\n');
    }

    auto temporaryPath = optionsPath;
    temporaryPath += ".sodiumplus.tmp";
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (!output) return kFastLeavesStatusFailed;
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        output.flush();
        if (!output.good()) {
            output.close();
            std::filesystem::remove(temporaryPath, ec);
            return kFastLeavesStatusFailed;
        }
    }

    // Preserve the original permissions and atomically replace only options.txt.
    ec.clear();
    const auto originalPermissions = std::filesystem::status(optionsPath, ec).permissions();
    if (!ec) {
        std::error_code permissionError;
        std::filesystem::permissions(temporaryPath, originalPermissions, permissionError);
    }
    if (std::rename(temporaryPath.c_str(), optionsPath.c_str()) != 0) {
        std::filesystem::remove(temporaryPath, ec);
        return kFastLeavesStatusFailed;
    }
    return kFastLeavesStatusApplied;
}

SodiumPlusConfig configSnapshotFromRuntime() {
    SodiumPlusConfig config;
    config.auto_optimize = gAutoOptimize.load(std::memory_order_relaxed);
    config.show_fps = gShowFps.load(std::memory_order_relaxed);
    config.show_gl_stats = gShowGlStats.load(std::memory_order_relaxed);
    config.hud_refresh_ms = std::clamp(gHudRefreshMs.load(std::memory_order_relaxed), 250, 2000);
    config.state_call_culling = gStateCallCulling.load(std::memory_order_relaxed);
    config.disable_vsync = gDisableVsync.load(std::memory_order_relaxed);
    config.manual_vsync_override = gManualVsyncOverride.load(std::memory_order_relaxed);
    config.manual_program_cache_override = gManualCacheOverride.load(std::memory_order_relaxed);
    config.program_bind_cache = gProgramBindCache.load(std::memory_order_relaxed);
    config.manual_texture_cache_override = gManualTextureCacheOverride.load(std::memory_order_relaxed);
    config.texture_bind_cache = gTextureBindCache.load(std::memory_order_relaxed);
    config.manual_buffer_cache_override = gManualBufferCacheOverride.load(std::memory_order_relaxed);
    config.buffer_bind_cache = gBufferBindCache.load(std::memory_order_relaxed);
    config.manual_vertex_array_cache_override = gManualVertexArrayCacheOverride.load(std::memory_order_relaxed);
    config.vertex_array_bind_cache = gVertexArrayBindCache.load(std::memory_order_relaxed);
    config.manual_framebuffer_cache_override = gManualFramebufferCacheOverride.load(std::memory_order_relaxed);
    config.framebuffer_bind_cache = gFramebufferBindCache.load(std::memory_order_relaxed);
    config.renderbuffer_bind_cache = gRenderbufferBindCache.load(std::memory_order_relaxed);
    config.fast_leaves = gFastLeaves.load(std::memory_order_relaxed);
    return config;
}

void persistCurrentConfig() {
    std::lock_guard<std::mutex> lock(gConfigFileMutex);
    if (!gConfigFile) return;
    gConfigFile->value() = configSnapshotFromRuntime();
    if (!gConfigFile->save()) {
        if (const auto mod = pl::mod::NativeMod::current()) {
            mod->getLogger().warn(
                "Could not save Sodium+ settings to {}",
                gConfigFile->configPath().string());
        }
    }
}

void applyPersistedConfig() {
    SodiumPlusConfig config;
    {
        std::lock_guard<std::mutex> lock(gConfigFileMutex);
        if (!gConfigFile) return;
        config = gConfigFile->value();
    }

    // Maximum supported optimizations are always requested in this build.
    // The runtime mask below still prevents unsupported or incompatible hooks.
    gAutoOptimize.store(true, std::memory_order_relaxed);
    gShowFps.store(config.show_fps, std::memory_order_relaxed);
    gShowGlStats.store(config.show_gl_stats, std::memory_order_relaxed);
    gHudRefreshMs.store(std::clamp(config.hud_refresh_ms, 250, 2000), std::memory_order_relaxed);
    gStateCallCulling.store(true, std::memory_order_relaxed);
    gDisableVsync.store(config.disable_vsync, std::memory_order_relaxed);
    gManualVsyncOverride.store(config.manual_vsync_override, std::memory_order_relaxed);

    // Retire old manual overrides: all supported skip preferences now remain ON.
    gManualCacheOverride.store(false, std::memory_order_relaxed);
    gManualTextureCacheOverride.store(false, std::memory_order_relaxed);
    gManualBufferCacheOverride.store(false, std::memory_order_relaxed);
    gManualVertexArrayCacheOverride.store(false, std::memory_order_relaxed);
    gManualFramebufferCacheOverride.store(false, std::memory_order_relaxed);

    // Requested ON state is independent from actual runtime activation.
    // refreshActiveGlCacheMask() gates every cache on full hooks and Arke.
    gProgramBindCache.store(true, std::memory_order_relaxed);
    gTextureBindCache.store(true, std::memory_order_relaxed);
    gBufferBindCache.store(true, std::memory_order_relaxed);
    gVertexArrayBindCache.store(true, std::memory_order_relaxed);
    gFramebufferBindCache.store(true, std::memory_order_relaxed);
    gRenderbufferBindCache.store(true, std::memory_order_relaxed);
    gFastLeaves.store(config.fast_leaves, std::memory_order_relaxed);
}

std::atomic<std::uint64_t> gArrayBufferCacheEpoch{1};
std::atomic<std::uint64_t> gVertexArrayCacheEpoch{1};
std::atomic<std::uint64_t> gFramebufferCacheEpoch{1};
std::atomic<std::uint64_t> gRenderbufferCacheEpoch{1};
std::atomic<std::uint64_t> gCapabilityStateEpoch{1};
std::atomic<std::uint64_t> gSkippedProgramBinds{0};
std::atomic<std::uint64_t> gSkippedTextureCalls{0};
std::atomic<std::uint64_t> gSkippedBufferCalls{0};
std::atomic<std::uint64_t> gSkippedVertexArrayCalls{0};
std::atomic<std::uint64_t> gSkippedFramebufferCalls{0};
std::atomic<std::uint64_t> gSkippedRenderbufferCalls{0};
std::atomic<float> gFps{0.0f};
std::atomic<float> gFrameMilliseconds{0.0f};
std::atomic<bool> gTrackGlStats{false};

void bumpAllGlCacheEpochs() noexcept {
    gProgramCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    {
        // Serialize full context/settings resets with deletion-event publication.
        std::lock_guard<std::mutex> lock(gTextureDeletionHistoryMutex);
        gTextureCacheEpoch.fetch_add(kFullTextureCacheEpochStep, std::memory_order_acq_rel);
    }
    gArrayBufferCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    gVertexArrayCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    gFramebufferCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    gRenderbufferCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    gCapabilityStateEpoch.fetch_add(1, std::memory_order_acq_rel);
}

constexpr std::uint32_t kProgramBindCacheMask = 1u << 0;
constexpr std::uint32_t kTextureBindCacheMask = 1u << 1;
constexpr std::uint32_t kBufferBindCacheMask = 1u << 2;
constexpr std::uint32_t kVertexArrayBindCacheMask = 1u << 3;
constexpr std::uint32_t kFramebufferBindCacheMask = 1u << 4;
constexpr std::uint32_t kRenderbufferBindCacheMask = 1u << 5;
constexpr std::uint32_t kPipelineStateCacheMask = 1u << 6;
std::atomic<std::uint32_t> gActiveGlCacheMask{0};

void refreshActiveGlCacheMask() noexcept {
    std::uint32_t mask = 0;
    // Keep the user's requested toggle values independent from runtime hook
    // availability. The active mask is the safety boundary: incomplete hook
    // sets and shader-renderer conflicts must never enable a cache.
    const bool cacheAllowed =
        gStateCallCulling.load(std::memory_order_relaxed) &&
        !gArkeDetected.load(std::memory_order_relaxed);
    if (gModuleEnabled.load(std::memory_order_relaxed)) {
        if (cacheAllowed &&
            gProgramBindCache.load(std::memory_order_relaxed) &&
            gProgramBindCacheReady.load(std::memory_order_acquire))
            mask |= kProgramBindCacheMask;
        if (cacheAllowed &&
            gTextureBindCache.load(std::memory_order_relaxed) &&
            gTextureBindCacheReady.load(std::memory_order_acquire))
            mask |= kTextureBindCacheMask;
        if (cacheAllowed &&
            gBufferBindCache.load(std::memory_order_relaxed) &&
            gBufferBindCacheReady.load(std::memory_order_acquire))
            mask |= kBufferBindCacheMask;
        if (cacheAllowed &&
            gVertexArrayBindCache.load(std::memory_order_relaxed) &&
            gVertexArrayBindCacheReady.load(std::memory_order_acquire))
            mask |= kVertexArrayBindCacheMask;
        if (cacheAllowed &&
            gFramebufferBindCache.load(std::memory_order_relaxed) &&
            gFramebufferBindCacheReady.load(std::memory_order_acquire))
            mask |= kFramebufferBindCacheMask;
        if (cacheAllowed &&
            gRenderbufferBindCache.load(std::memory_order_relaxed) &&
            gRenderbufferBindCacheReady.load(std::memory_order_acquire))
            mask |= kRenderbufferBindCacheMask;
        if (cacheAllowed &&
            gPipelineStateCache.load(std::memory_order_relaxed) &&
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
void *gOriginalBindRenderbuffer{};
void *gOriginalDeleteRenderbuffers{};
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
thread_local SimpleBindingCache tRenderbufferCache;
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

EGLBoolean swapBuffersDetour(EGLDisplay display, EGLSurface surface) {
    const auto original = functionFrom<EglSwapBuffersFn>(gOriginalSwapBuffers);
    if (!original) return EGL_FALSE;

    const bool moduleActive = gModuleEnabled.load(std::memory_order_relaxed);
    const bool disableVsync = moduleActive &&
        gDisableVsync.load(std::memory_order_relaxed) &&
        !gCatalystDetected.load(std::memory_order_relaxed);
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

    // FPS sampling and overlay drawing are optional. Avoid the atomic module
    // pointer acquire and callback on every rendered frame while the HUD is off.
    if (moduleActive && gShowFps.load(std::memory_order_relaxed)) {
        if (auto *mod = gMod.load(std::memory_order_acquire)) {
            mod->onPresent();
        }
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
        gDisableVsync.load(std::memory_order_relaxed) &&
        !gCatalystDetected.load(std::memory_order_relaxed);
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
        const bool contextChanged =
            tCurrentEglContext != context || tCurrentDisplay != display;
        const bool surfaceChanged = tCurrentDrawSurface != draw;

        // Program, texture, buffer, VAO, framebuffer and capability state are
        // owned by the EGL context, not by its draw surface. Switching a
        // surface while keeping the same context must not flush every cache:
        // menu/UI transitions can reuse the same context on another surface.
        if (contextChanged) {
            bumpAllGlCacheEpochs();
            tProgramCache.valid = false;
            tCapabilityStateCache.context = context;
            tCapabilityStateCache.valid.fill(false);
        }

        // EGL swap intervals are surface-specific even though GL state is
        // context-specific, so refresh interval tracking on either change.
        if (contextChanged || surfaceChanged) {
            tHasRequestedSwapInterval = false;
            tAppliedSwapInterval = std::numeric_limits<EGLint>::min();
        }

        tCurrentEglContext = context;
        tCurrentDisplay = display;
        tCurrentDrawSurface = draw;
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

    // The high 32 bits mark full context/settings resets; the low bits are
    // sequence numbers for small texture-deletion events.
    std::uint64_t epoch = gTextureCacheEpoch.load(std::memory_order_acquire);
    const bool sameContext = tTextureCache.contextValid &&
                             tTextureCache.context == context;
    if (sameContext && tTextureCache.epoch == epoch) return;

    if (sameContext && ((tTextureCache.epoch >> 32) == (epoch >> 32))) {
        // Deletions can happen on a loader/render worker that shares this EGL
        // context. Copy the bounded journal while holding the publisher lock,
        // then replay it after releasing the lock. This keeps cache repair from
        // holding up worker threads while the render thread scans its bindings.
        std::array<TextureDeletionEvent, kTextureDeletionHistorySize> replayEvents{};
        std::size_t replayCount = 0;
        bool fullInvalidation = false;
        bool replayReady = false;
        {
            std::lock_guard<std::mutex> lock(gTextureDeletionHistoryMutex);
            epoch = gTextureCacheEpoch.load(std::memory_order_acquire);
            if ((tTextureCache.epoch >> 32) == (epoch >> 32)) {
                const std::uint64_t missed = epoch - tTextureCache.epoch;
                fullInvalidation = missed > kTextureDeletionHistorySize;
                for (std::uint64_t next = tTextureCache.epoch + 1;
                     !fullInvalidation && next <= epoch; ++next) {
                    const auto &event =
                        gTextureDeletionHistory[next % kTextureDeletionHistorySize];
                    if (event.epoch != next || event.count == 0 ||
                        event.count > kMaxScannedDeleteBatch) {
                        fullInvalidation = true;
                        break;
                    }
                    replayEvents[replayCount++] = event;
                }
                replayReady = true;
            }
        }

        if (replayReady) {
            if (fullInvalidation) {
                for (auto &unit : tTextureCache.valid) unit.fill(false);
            } else {
                constexpr std::size_t kDeletedTextureSetCapacity = 512;
                constexpr std::size_t kDeletedTextureSetMask =
                    kDeletedTextureSetCapacity - 1;
                std::array<GLuint, kDeletedTextureSetCapacity> deletedTextures{};
                const auto hashTexture = [](GLuint object) noexcept {
                    return static_cast<std::size_t>(
                        (static_cast<std::uint64_t>(object) * 11400714819323198485ull) >> 55);
                };
                const auto addDeletedTexture = [&](GLuint object) noexcept {
                    if (object == 0) return;
                    std::size_t slot = hashTexture(object) & kDeletedTextureSetMask;
                    while (deletedTextures[slot] != 0 && deletedTextures[slot] != object)
                        slot = (slot + 1) & kDeletedTextureSetMask;
                    deletedTextures[slot] = object;
                };
                for (std::size_t eventIndex = 0; eventIndex < replayCount; ++eventIndex) {
                    const auto &event = replayEvents[eventIndex];
                    for (std::uint8_t i = 0; i < event.count; ++i)
                        addDeletedTexture(event.objects[i]);
                }
                const auto isDeletedTexture = [&](GLuint object) noexcept {
                    if (object == 0) return false;
                    std::size_t slot = hashTexture(object) & kDeletedTextureSetMask;
                    for (std::size_t probe = 0; probe < kDeletedTextureSetCapacity; ++probe) {
                        if (deletedTextures[slot] == 0) return false;
                        if (deletedTextures[slot] == object) return true;
                        slot = (slot + 1) & kDeletedTextureSetMask;
                    }
                    return false;
                };

                // Scan each cached binding once, regardless of how many
                // deletion events arrived during the resource burst.
                const auto unitCount = static_cast<std::size_t>(std::clamp(
                    tTextureCache.maxUnits, 0, static_cast<GLint>(kTextureUnitCacheSize)));
                for (std::size_t unit = 0; unit < unitCount; ++unit) {
                    for (std::size_t target = 0; target < kTextureTargetCacheCount; ++target) {
                        if (tTextureCache.valid[unit][target] &&
                            isDeletedTexture(tTextureCache.bindings[unit][target])) {
                            tTextureCache.valid[unit][target] = false;
                        }
                    }
                }
            }
            tTextureCache.epoch = epoch;
            return;
        }
    }

    // A new context or full settings reset requires rebuilding the cache's
    // context metadata. Deletion-only events never re-query this state.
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

// Keep object-list scans strictly bounded for the non-texture binding caches.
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
    if (count <= 0 || textures == nullptr ||
        trackedCurrentContext() == EGL_NO_CONTEXT) return;

    // Publish a compact deletion record. Each thread sharing this EGL context
    // replays the same record against its own texture-unit cache on next use.
    // Large batches use a zero-count marker and safely trigger a full reset.
    std::lock_guard<std::mutex> lock(gTextureDeletionHistoryMutex);
    const std::uint64_t epoch =
        gTextureCacheEpoch.fetch_add(1, std::memory_order_acq_rel) + 1;
    auto &event = gTextureDeletionHistory[epoch % kTextureDeletionHistorySize];
    event.epoch = epoch;
    event.objects.fill(0);
    event.count = count <= kMaxScannedDeleteBatch
        ? static_cast<std::uint8_t>(count) : 0;
    for (std::uint8_t i = 0; i < event.count; ++i)
        event.objects[i] = textures[i];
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
    tRenderbufferCache.valid = false;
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

bool renderbufferCacheRequested() {
    return glCacheEnabled(kRenderbufferBindCacheMask);
}
void bindRenderbufferDetour(GLenum target, GLuint renderbuffer) {
    const auto original = functionFrom<GlBindRenderbufferFn>(gOriginalBindRenderbuffer);
    if (!original) return;
    if (target != GL_RENDERBUFFER || !renderbufferCacheRequested()) {
        original(target, renderbuffer);
        return;
    }
    if (!resetSimpleBindingCache(tRenderbufferCache, GL_RENDERBUFFER_BINDING,
                                 gRenderbufferCacheEpoch)) {
        original(target, renderbuffer);
        return;
    }
    if (tRenderbufferCache.value == renderbuffer) {
        if (gTrackGlStats.load(std::memory_order_relaxed))
            gSkippedRenderbufferCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(target, renderbuffer);
    tRenderbufferCache.value = renderbuffer;
    tRenderbufferCache.valid = true;
}
void deleteRenderbuffersDetour(GLsizei count, const GLuint *renderbuffers) {
    const auto original = functionFrom<GlDeleteRenderbuffersFn>(gOriginalDeleteRenderbuffers);
    if (!original) return;
    original(count, renderbuffers);
    if (count <= 0 || renderbuffers == nullptr) return;

    // Renderbuffer names may be deleted by a resource worker while another
    // thread holds a TLS binding cache for a shared EGL context. Advancing the
    // shared epoch makes every thread re-query the real binding before a skip.
    gRenderbufferCacheEpoch.fetch_add(1, std::memory_order_acq_rel);
    tRenderbufferCache.valid = false;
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
        // Request every implemented GL skip on every device tier. Actual
        // activation is separately guarded by complete hook readiness and
        // the Arke renderer-compatibility check in refreshActiveGlCacheMask().
        gStateCallCulling.store(true, std::memory_order_relaxed);
        gProgramBindCache.store(true, std::memory_order_relaxed);
        gTextureBindCache.store(true, std::memory_order_relaxed);
        gBufferBindCache.store(true, std::memory_order_relaxed);
        gVertexArrayBindCache.store(true, std::memory_order_relaxed);
        gFramebufferBindCache.store(true, std::memory_order_relaxed);
        gRenderbufferBindCache.store(true, std::memory_order_relaxed);
        const bool maximumFps = profile.tier == optimizer::Tier::High;
        if (!gManualVsyncOverride.load(std::memory_order_relaxed) &&
            !gCatalystDetected.load(std::memory_order_relaxed)) {
            // Preserve the Maximum FPS profile's uncapped presentation.
            // Users who prefer steadier display pacing can enable VSync
            // manually; avoid reducing the peak FPS by default.
            gDisableVsync.store(maximumFps, std::memory_order_relaxed);
        }
        // Pipeline-state caching is deliberately unavailable in the Android
        // GLES build; leave it disabled rather than forcing an unsupported path.
        gPipelineStateCache.store(false, std::memory_order_relaxed);
    }

    refreshActiveGlCacheMask();
    refreshTrackGlStats();
    invalidateGlStateCaches();
    refreshSettingsSchema();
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
    } else if (key == "state_call_culling") {
        // Always-on master preference. Unsupported hooks remain inactive in
        // refreshActiveGlCacheMask(); disabling this switch is intentionally ignored.
        gStateCallCulling.store(true, std::memory_order_relaxed);
        gPipelineStateCache.store(false, std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "fast_leaves") {
        gFastLeaves.store(enabled, std::memory_order_relaxed);
        // Bedrock reads options.txt during startup and may rewrite it on exit.
        // Save the choice now, but apply it safely at the next native-mod enable.
        gFastLeavesStatus.store(kFastLeavesStatusPending, std::memory_order_relaxed);
    } else if (key == "disable_vsync") {
        gManualVsyncOverride.store(true, std::memory_order_relaxed);
        gDisableVsync.store(enabled, std::memory_order_relaxed);
    } else if (key == "program_bind_cache") {
        // This implemented skip preference is locked ON; runtime safety gates
        // still decide whether the corresponding hook may execute.
        gProgramBindCache.store(true, std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "texture_bind_cache") {
        // This implemented skip preference is locked ON; runtime safety gates
        // still decide whether the corresponding hook may execute.
        gTextureBindCache.store(true, std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "buffer_bind_cache") {
        // This implemented skip preference is locked ON; runtime safety gates
        // still decide whether the corresponding hook may execute.
        gBufferBindCache.store(true, std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "vertex_array_bind_cache") {
        // This implemented skip preference is locked ON; runtime safety gates
        // still decide whether the corresponding hook may execute.
        gVertexArrayBindCache.store(true, std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "framebuffer_bind_cache") {
        // This implemented skip preference is locked ON; runtime safety gates
        // still decide whether the corresponding hook may execute.
        gFramebufferBindCache.store(true, std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "renderbuffer_bind_cache") {
        // This implemented skip preference is locked ON; activation still
        // requires both bind/delete hooks and a tracked EGL context.
        gRenderbufferBindCache.store(true, std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "auto_optimize") {
        gAutoOptimize.store(true, std::memory_order_relaxed);
        applyAutomaticProfile();
        persistCurrentConfig();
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
        gAutoOptimize.store(true, std::memory_order_relaxed);
        gStateCallCulling.store(true, std::memory_order_relaxed);
        if (gAutoOptimize.load(std::memory_order_relaxed)) {
            applyAutomaticProfile();
        } else {
            gDisableVsync.store(false, std::memory_order_relaxed);
            gProgramBindCache.store(true, std::memory_order_relaxed);
            gTextureBindCache.store(true, std::memory_order_relaxed);
            gBufferBindCache.store(true, std::memory_order_relaxed);
            gVertexArrayBindCache.store(true, std::memory_order_relaxed);
            gFramebufferBindCache.store(true, std::memory_order_relaxed);
            gPipelineStateCache.store(false, std::memory_order_relaxed);
            refreshActiveGlCacheMask();
            invalidateGlStateCaches();
            refreshSettingsSchema();
        }
        persistCurrentConfig();
        return;
    }
    refreshActiveGlCacheMask();
    refreshTrackGlStats();
    refreshSettingsSchema();
    persistCurrentConfig();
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

void addToggleNode(pl::modmenu::ConfigSchemaBuilder &schema,
                   std::string id, std::string category,
                   std::string title, std::string description, bool value) {
    pl::modmenu::ConfigNodeV2 node;
    node.id = std::move(id);
    node.key = node.id;
    node.category = std::move(category);
    node.title = std::move(title);
    node.description = std::move(description);
    node.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    node.defaultValue = value ? "true" : "false";
    node.currentValue = value ? "true" : "false";
    node.hasCurrentValue = true;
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
                    "Reduces duplicate graphics-state calls and exposes build-verified chunk, beacon and optional terrain-atlas optimizations.")
          .category("hud", "HUD / UI optimizations",
                    "Shared GL state caching can reduce repeated state setup in HUD and menus as well as the rest of the renderer. It does not skip HUD widgets or redraws.")
          .defaultCategory("automatic");

    pl::modmenu::ConfigNodeV2 autoNode;
    autoNode.id = "auto_optimize";
    autoNode.key = "auto_optimize";
    autoNode.category = "automatic";
    autoNode.title = "Always-on optimization";
    autoNode.description = "Keep all implemented skip preferences ON. Sodium+ still checks hook availability and renderer compatibility before running them.";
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
    resetButton.title = "Reset VSync override";
    resetButton.description = "Return VSync to device-profile control. The supported GL skip preferences stay locked ON.";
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

    std::string compatibilityStatus;
    if (gCatalystDetected.load(std::memory_order_relaxed)) {
        compatibilityStatus +=
            "Catalyst detected: it owns FPS unlock/VSync and render-distance controls; "
            "Sodium+ yields those controls and does not replace Bedrock's chunk selector. ";
    }
    if (gAmpereLiteDetected.load(std::memory_order_relaxed)) {
        compatibilityStatus +=
            "Ampere Lite detected: Sodium+ leaves its undocumented controls untouched.";
    }
    if (compatibilityStatus.empty()) {
        compatibilityStatus = "No Catalyst or Ampere Lite package was detected in the active mods folder.";
    }
    addInfoNode(schema, "external_mod_compatibility", "automatic",
                "Other performance mods", compatibilityStatus);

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
    vsyncNode.description = gCatalystDetected.load(std::memory_order_relaxed)
        ? "Catalyst is detected and owns FPS unlock/VSync control. This Sodium+ override is temporarily yielded to avoid competing swap-interval changes."
        : "May raise uncapped FPS, but can increase battery use, heat and frame-time variance.";
    vsyncNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    vsyncNode.defaultValue = "false";
    vsyncNode.currentValue = gDisableVsync.load(std::memory_order_relaxed) ? "true" : "false";
    vsyncNode.hasCurrentValue = true;
    schema.node(std::move(vsyncNode));

    pl::modmenu::ConfigNodeV2 stateCullNode;
    stateCullNode.id = "state_call_culling";
    stateCullNode.key = "state_call_culling";
    stateCullNode.category = "hud";
    stateCullNode.title = "Optimize HUD / UI graphics state";
    stateCullNode.description = "Always ON. Requests all five implemented GL state skips across the renderer; each one only runs when its full hook set is ready and Arke is not detected.";
    stateCullNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    stateCullNode.defaultValue = "true";
    stateCullNode.currentValue = gStateCallCulling.load(std::memory_order_relaxed) ? "true" : "false";
    stateCullNode.hasCurrentValue = true;
    schema.node(std::move(stateCullNode));

    addInfoNode(schema, "hud_ui_optimization_scope", "hud", "HUD / UI optimization scope",
                "Always-on preferences request all five implemented GL state skips on every device tier. HUD/menu passes may benefit when they repeat states. Actual activation still requires complete hooks; Arke keeps the GL caches inactive for shader compatibility. This does not reduce widget redraws or draw counts.");

    addInfoNode(schema, "pipeline_state_cache_scope", "graphics",
                "Additional graphics-state caching",
                "Skips repeated enable/disable calls for selected non-indexed GLES capabilities (depth, cull, stencil and related states). Indexed scissor and blend state are deliberately excluded. It does not skip draw calls or hide entities.");

    addInfoNode(schema, "entity_culling_status", "graphics", "Entity / block-entity culling",
                "Entity and block-entity visibility culling are not included; Sodium+ leaves Bedrock's native visibility and chunk-selection paths unchanged.");

    addToggleNode(schema, "fast_leaves", "graphics", "Fast Leaves",
        "Use opaque leaves to reduce transparent-leaf rendering work. The setting is applied to this LeviLauncher instance before Bedrock starts; restart Minecraft after changing it.",
        gFastLeaves.load(std::memory_order_relaxed));
    addInfoNode(schema, "fast_leaves_status", "graphics", "Fast Leaves status",
                fastLeavesStatusText());

    addInfoNode(schema, "shader_compatibility", "graphics", "Shader-mod compatibility",
                gArkeDetected.load(std::memory_order_relaxed)
                    ? "Arke detected: all five skip preferences remain ON, but their OpenGL ES hooks are kept inactive to protect Arke's shader renderer. Vulkan rendering uses a different API; these GL skips do not optimize Vulkan."
                    : "If Arke is installed, Sodium+ keeps its OpenGL ES state caches inactive for shader compatibility. The five preferences remain ON; Vulkan rendering needs a separate Vulkan-specific optimization path.");

    const auto availability = [](bool ready) {
        return ready ? "available" : "unavailable";
    };
    const std::string cacheHookStatus =
        std::string("Program: ") + availability(gProgramBindCacheReady.load(std::memory_order_acquire)) +
        " | Texture: " + availability(gTextureBindCacheReady.load(std::memory_order_acquire)) +
        " | Buffer: " + availability(gBufferBindCacheReady.load(std::memory_order_acquire)) +
        " | Vertex array: " + availability(gVertexArrayBindCacheReady.load(std::memory_order_acquire)) +
        " | Framebuffer: " + availability(gFramebufferBindCacheReady.load(std::memory_order_acquire)) +
        " | Renderbuffer: " + availability(gRenderbufferBindCacheReady.load(std::memory_order_acquire)) +
        ". All six supported skip preferences are locked ON. A skip runs only when its complete hook set is available, GL State-Call Culling is on, and Arke is not detected.";
    addInfoNode(schema, "cache_hook_availability", "graphics", "Cache hook availability",
                cacheHookStatus);

    pl::modmenu::ConfigNodeV2 cacheNode;
    cacheNode.id = "program_bind_cache";
    cacheNode.key = "program_bind_cache";
    cacheNode.category = "graphics";
    cacheNode.title = "Skip redundant GL program binds";
    cacheNode.description = "Always ON preference. Skips duplicate glUseProgram calls only when the complete program hook set is available and Arke is not detected.";
    cacheNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    cacheNode.defaultValue = "true";
    cacheNode.currentValue = gProgramBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    cacheNode.hasCurrentValue = true;
    schema.node(std::move(cacheNode));

    pl::modmenu::ConfigNodeV2 textureNode;
    textureNode.id = "texture_bind_cache";
    textureNode.key = "texture_bind_cache";
    textureNode.category = "graphics";
    textureNode.title = "Skip redundant GL texture binds";
    textureNode.description = "Always ON preference. Skips duplicate active-texture and texture-binding calls only when the complete texture hook set is available and Arke is not detected.";
    textureNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    textureNode.defaultValue = "true";
    textureNode.currentValue = gTextureBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    textureNode.hasCurrentValue = true;
    schema.node(std::move(textureNode));


    pl::modmenu::ConfigNodeV2 bufferNode;
    bufferNode.id = "buffer_bind_cache";
    bufferNode.key = "buffer_bind_cache";
    bufferNode.category = "graphics";
    bufferNode.title = "Skip redundant GL array-buffer binds";
    bufferNode.description = "Always ON preference. Skips duplicate glBindBuffer calls for GL_ARRAY_BUFFER only when its complete hook set is available and Arke is not detected; other buffer targets always pass through.";
    bufferNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    bufferNode.defaultValue = "true";
    bufferNode.currentValue = gBufferBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    bufferNode.hasCurrentValue = true;
    schema.node(std::move(bufferNode));

    pl::modmenu::ConfigNodeV2 vertexArrayNode;
    vertexArrayNode.id = "vertex_array_bind_cache";
    vertexArrayNode.key = "vertex_array_bind_cache";
    vertexArrayNode.category = "graphics";
    vertexArrayNode.title = "Skip redundant GL vertex-array binds";
    vertexArrayNode.description = "Always ON preference. Skips duplicate glBindVertexArray calls only when the complete vertex-array hook set is available and Arke is not detected.";
    vertexArrayNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    vertexArrayNode.defaultValue = "true";
    vertexArrayNode.currentValue = gVertexArrayBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    vertexArrayNode.hasCurrentValue = true;
    schema.node(std::move(vertexArrayNode));

    pl::modmenu::ConfigNodeV2 framebufferNode;
    framebufferNode.id = "framebuffer_bind_cache";
    framebufferNode.key = "framebuffer_bind_cache";
    framebufferNode.category = "graphics";
    framebufferNode.title = "Skip redundant GL framebuffer binds";
    framebufferNode.description = "Always ON preference. Skips duplicate read/draw framebuffer binds only when the complete framebuffer hook set is available and Arke is not detected.";
    framebufferNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    framebufferNode.defaultValue = "true";
    framebufferNode.currentValue = gFramebufferBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    framebufferNode.hasCurrentValue = true;
    schema.node(std::move(framebufferNode));

    pl::modmenu::ConfigNodeV2 renderbufferNode;
    renderbufferNode.id = "renderbuffer_bind_cache";
    renderbufferNode.key = "renderbuffer_bind_cache";
    renderbufferNode.category = "graphics";
    renderbufferNode.title = "Skip redundant GL renderbuffer binds";
    renderbufferNode.description = "Always ON preference. Skips repeated glBindRenderbuffer calls only when both bind/delete hooks and EGL context tracking are ready, and Arke is not detected.";
    renderbufferNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    renderbufferNode.defaultValue = "true";
    renderbufferNode.currentValue = gRenderbufferBindCache.load(std::memory_order_relaxed) ? "true" : "false";
    renderbufferNode.hasCurrentValue = true;
    schema.node(std::move(renderbufferNode));

    addInfoNode(schema, "profile_policy", "automatic", "How the profile works",
                "The six implemented GL skip preferences remain ON. Native chunk and beacon optimizations require the exact verified game build and compatible renderer. Terrain atlas downscaling is optional and OFF by default; VSync remains separately controlled.");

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
    mSelf.getLogger().info("Sodium+ v1 loaded for Android ARM64 / Minecraft 1.26.70 and 1.26.71");
    {
        std::lock_guard<std::mutex> lock(detail::gConfigFileMutex);
        detail::gConfigFile.emplace();
        if (!detail::gConfigFile->load()) {
            mSelf.getLogger().warn("Could not load or create the editable Sodium+ config.json; in-game settings remain available.");
            detail::gConfigFile.reset();
        } else {
            mSelf.getLogger().info("Editable Sodium+ config: {}", detail::gConfigFile->configPath().string());
        }
    }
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

    const auto externalMods = detail::detectExternalPerformanceMods(modsDirectory);
    detail::gCatalystDetected.store(externalMods.catalyst, std::memory_order_relaxed);
    detail::gAmpereLiteDetected.store(externalMods.ampereLite, std::memory_order_relaxed);

    // LeviLauncher enables native mods before Minecraft's activity initializes
    // Bedrock, so its options file can be updated before Bedrock reads it.
    detail::applyPersistedConfig();
    const int fastLeavesStatus = detail::applyFastLeavesToOptions(
        mSelf.getModDir(), detail::gFastLeaves.load(std::memory_order_relaxed));
    detail::gFastLeavesStatus.store(fastLeavesStatus, std::memory_order_relaxed);
    if (fastLeavesStatus == detail::kFastLeavesStatusMissing) {
        mSelf.getLogger().warn("Fast Leaves was not applied: current instance options.txt was not found.");
    } else if (fastLeavesStatus == detail::kFastLeavesStatusFailed) {
        mSelf.getLogger().warn("Fast Leaves could not update current instance options.txt; original file was left intact.");
    } else {
        mSelf.getLogger().info("Fast Leaves applied to current instance options.txt: {}",
            detail::gFastLeaves.load(std::memory_order_relaxed) ? "opaque" : "transparent");
    }

    if (arkeDetected) {
        mSelf.getLogger().warn(
            "Arke detected: always-on skip preferences remain ON, but OpenGL ES state-cache execution is paused for shader compatibility");
    }
    if (externalMods.catalyst) {
        mSelf.getLogger().info(
            "Catalyst detected: Sodium+ yields VSync and native chunk-selector control to Catalyst; OpenGL state caches remain available");
    }
    if (externalMods.ampereLite) {
        mSelf.getLogger().info(
            "Ampere Lite detected: Sodium+ keeps its verified OpenGL state caches and does not override undocumented Ampere Lite settings");
    }

    const bool registered = pl::modmenu::ModuleBuilder(
        std::string(detail::ModuleId), "Sodium+")
        .modId(mSelf.getId())
        .description("Android performance optimization with verified native rendering controls and graphics-state skips.")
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
    detail::refreshSettingsSchema();
    if (!hooksReady) {
        mSelf.getLogger().warn("EGL swap hook unavailable; FPS HUD and frame sampling will be unavailable");
    }
    if (!detail::gProgramBindCacheReady.load(std::memory_order_acquire)) {
        mSelf.getLogger().warn("GL program-bind cache unavailable; it remains safely disabled");
    }

    mSelf.getLogger().info(
        "Sodium+ enabled; EGL present hook: {}; Arke compatibility: {}; Catalyst: {}; Ampere Lite: {}",
        hooksReady ? "ready" : "unavailable",
        arkeDetected ? "active" : "not needed",
        externalMods.catalyst ? "detected (yielding controls)" : "not detected",
        externalMods.ampereLite ? "detected" : "not detected");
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

    // Catalyst owns its own FPS unlock/VSync control. Do not install a
    // competing eglSwapInterval detour when Catalyst is active.
    if (!detail::gCatalystDetected.load(std::memory_order_relaxed)) {
        void *swapInterval = dlsym(mEglLibrary, "eglSwapInterval");
        if (swapInterval) {
            mSwapIntervalHook = pl::memory::HookHandle(
                swapInterval, reinterpret_cast<void *>(&detail::swapIntervalDetour),
                &detail::gOriginalSwapInterval);
        }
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
    void *bindRenderbuffer = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glBindRenderbuffer");
    if (bindRenderbuffer) {
        mBindRenderbufferHook = pl::memory::HookHandle(
            bindRenderbuffer, reinterpret_cast<void *>(&detail::bindRenderbufferDetour),
            &detail::gOriginalBindRenderbuffer);
    }
    void *deleteRenderbuffers = detail::findSymbol(mGlesLibrary, mGlesFallbackLibrary, "glDeleteRenderbuffers");
    if (deleteRenderbuffers) {
        mDeleteRenderbuffersHook = pl::memory::HookHandle(
            deleteRenderbuffers, reinterpret_cast<void *>(&detail::deleteRenderbuffersDetour),
            &detail::gOriginalDeleteRenderbuffers);
    }
    // Deliberately leave glEnable/glDisable unhooked on Android. UI/menu
    // screens issue many capability toggles; routing every one through a
    // detour can cost more CPU than the redundant-call cache saves. Other
    // renderer-state caches stay enabled when their complete hook sets exist.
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
    const bool renderbufferCacheHooksReady = contextHooksReady && mBindRenderbufferHook.installed() &&
        mDeleteRenderbuffersHook.installed();
    detail::gProgramBindCacheReady.store(programCacheHooksReady, std::memory_order_release);
    detail::gTextureBindCacheReady.store(textureCacheHooksReady, std::memory_order_release);
    detail::gBufferBindCacheReady.store(bufferCacheHooksReady, std::memory_order_release);
    detail::gVertexArrayBindCacheReady.store(vertexArrayCacheHooksReady, std::memory_order_release);
    detail::gFramebufferBindCacheReady.store(framebufferCacheHooksReady, std::memory_order_release);
    detail::gRenderbufferBindCacheReady.store(renderbufferCacheHooksReady, std::memory_order_release);
    detail::gPipelineStateCache.store(false, std::memory_order_relaxed);
    detail::gPipelineStateCacheReady.store(false, std::memory_order_release);
    detail::refreshActiveGlCacheMask();
    if (!programCacheHooksReady) mSelf.getLogger().warn("Program-bind cache unavailable: required hooks did not all install");
    if (!textureCacheHooksReady) mSelf.getLogger().warn("Texture-bind cache unavailable: required hooks did not all install");
    if (!bufferCacheHooksReady) mSelf.getLogger().warn("Array-buffer cache unavailable: required hooks did not all install");
    if (!vertexArrayCacheHooksReady) mSelf.getLogger().warn("Vertex-array cache unavailable: required hooks did not all install");
    if (!framebufferCacheHooksReady) mSelf.getLogger().warn("Framebuffer cache unavailable: required hooks did not all install");
    if (!renderbufferCacheHooksReady) mSelf.getLogger().warn("Renderbuffer cache unavailable: required hooks did not all install");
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
    mBindRenderbufferHook.reset();
    mDeleteRenderbuffersHook.reset();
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
    detail::gOriginalBindRenderbuffer = nullptr;
    detail::gOriginalDeleteRenderbuffers = nullptr;
    detail::gOriginalEnable = nullptr;
    detail::gOriginalDisable = nullptr;
    detail::gPipelineStateCache.store(false, std::memory_order_relaxed);
    detail::gPipelineStateCacheReady.store(false, std::memory_order_release);
    detail::gProgramBindCacheReady.store(false, std::memory_order_release);
    detail::gTextureBindCacheReady.store(false, std::memory_order_release);
    detail::gBufferBindCacheReady.store(false, std::memory_order_release);
    detail::gVertexArrayBindCacheReady.store(false, std::memory_order_release);
    detail::gFramebufferBindCacheReady.store(false, std::memory_order_release);
    detail::gRenderbufferBindCacheReady.store(false, std::memory_order_release);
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
    const std::uint64_t renderbufferSkips = detail::gSkippedRenderbufferCalls.load(std::memory_order_relaxed);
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
    const bool renderbufferCacheEnabled = detail::gRenderbufferBindCache.load(std::memory_order_relaxed) &&
        detail::gRenderbufferBindCacheReady.load(std::memory_order_relaxed);
    char overlayText[320]{};
    if (fps > 0.0f && detail::gShowGlStats.load(std::memory_order_relaxed)) {
        std::snprintf(overlayText, sizeof(overlayText),
                      "Sodium+ | %.0f FPS | %.2f ms | GL skips P/T/B/V/F/R: %llu/%llu/%llu/%llu/%llu/%llu | %s",
                      fps, frameMs, static_cast<unsigned long long>(programSkips),
                      static_cast<unsigned long long>(textureSkips),
                      static_cast<unsigned long long>(bufferSkips),
                      static_cast<unsigned long long>(vertexArraySkips),
                      static_cast<unsigned long long>(framebufferSkips),
                      static_cast<unsigned long long>(renderbufferSkips),
                      (programCacheEnabled || textureCacheEnabled || bufferCacheEnabled ||
                       vertexArrayCacheEnabled || framebufferCacheEnabled ||
                       renderbufferCacheEnabled) ? "cache:on" : "cache:off");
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
