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
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>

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

using CameraRenderFn = void (*)(void*, void*, const void*, void*);
using ActorRenderBasicFn = void (*)(void*, void*, void*, bool);
using ActorRenderCameraFn = void (*)(void*, void*, void*, const void*, const void*, const void*, bool);
using ActorGetAabbFn = const void* (*)(const void*);
using CameraIsAabbVisibleFn = bool (*)(const void*, const void*, bool);
using CameraGetTypeFn = std::uint8_t (*)(const void*);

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
// Resource generations keep object deletion from flushing unrelated GL-state caches.
std::atomic<std::uint64_t> gProgramResourceEpoch{1};
std::atomic<std::uint64_t> gTextureResourceEpoch{1};
std::atomic<std::uint64_t> gBufferResourceEpoch{1};
std::atomic<std::uint64_t> gVertexArrayResourceEpoch{1};
std::atomic<std::uint64_t> gFramebufferResourceEpoch{1};
std::atomic<bool> gTrackGlStats{false};
std::atomic<std::uint64_t> gSkippedProgramBinds{0};
std::atomic<std::uint64_t> gSkippedTextureCalls{0};
std::atomic<std::uint64_t> gSkippedBufferCalls{0};
std::atomic<std::uint64_t> gSkippedVertexArrayCalls{0};
std::atomic<std::uint64_t> gSkippedFramebufferCalls{0};
std::atomic<float> gFps{0.0f};
std::atomic<float> gFrameMilliseconds{0.0f};

std::atomic<bool> gEntityFrustumCullingEnabled{false};
std::atomic<bool> gEntityCullingReady{false};
std::atomic<std::uint64_t> gEntityCulledDrawCalls{0};
thread_local std::uint64_t tEntityCulledDrawCallsThisPass{};
thread_local void* tActivePlayerCamera{};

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

void *gOriginalCameraRender{};
void *gOriginalActorRenderBasic{};
void *gOriginalActorRenderCamera{};
void *gOriginalActorGetAabb{};
void *gOriginalCameraIsAabbVisible{};
void *gOriginalCameraGetType{};

struct ProgramCache {
    EGLContext context{EGL_NO_CONTEXT};
    GLuint program{};
    std::uint64_t contextEpoch{};
    std::uint64_t resourceEpoch{};
    bool valid{};
};

thread_local ProgramCache tProgramCache;

constexpr std::size_t kTextureUnitCacheSize = 64;
constexpr std::size_t kTextureTargetCacheCount = 4;
struct TextureCache {
    EGLContext context{EGL_NO_CONTEXT};
    std::uint64_t contextEpoch{};
    std::uint64_t resourceEpoch{};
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
    std::uint64_t contextEpoch{};
    std::uint64_t resourceEpoch{};
    bool valid{};
};
struct FramebufferCache {
    EGLContext context{EGL_NO_CONTEXT};
    GLuint draw{};
    GLuint read{};
    std::uint64_t contextEpoch{};
    std::uint64_t resourceEpoch{};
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


void* findGameSymbol(void* gameLibrary, const char* name) {
    void* symbol = dlsym(RTLD_DEFAULT, name);
    if (!symbol && gameLibrary) symbol = dlsym(gameLibrary, name);
    return symbol;
}

bool shouldCullEntity(void* actor) {
    if (!gModuleEnabled.load(std::memory_order_relaxed) ||
        !gEntityFrustumCullingEnabled.load(std::memory_order_relaxed) ||
        !gEntityCullingReady.load(std::memory_order_acquire) ||
        !tActivePlayerCamera || !actor) return false;

    const auto getAabb = functionFrom<ActorGetAabbFn>(gOriginalActorGetAabb);
    const auto isVisible = functionFrom<CameraIsAabbVisibleFn>(gOriginalCameraIsAabbVisible);
    if (!getAabb || !isVisible) return false;

    const void* bounds = getAabb(actor);
    if (!bounds) return false;
    // Let Bedrock perform its own AABB/frustum test. Never modify actor state.
    const bool visible = isVisible(tActivePlayerCamera, bounds, true);
    if (!visible) ++tEntityCulledDrawCallsThisPass;
    return !visible;
}

struct PlayerCameraScope {
    void* previous{};
    std::uint64_t previousCulledCount{};
    bool flushCulledCount{};

    explicit PlayerCameraScope(void* camera) noexcept
        : previous(tActivePlayerCamera),
          previousCulledCount(tEntityCulledDrawCallsThisPass),
          flushCulledCount(previous == nullptr) {
        if (flushCulledCount) tEntityCulledDrawCallsThisPass = 0;
        tActivePlayerCamera = camera;
    }

    ~PlayerCameraScope() {
        // Publish one aggregate per player-camera pass, not one atomic update
        // per culled entity in the render hot path.
        if (flushCulledCount) {
            const auto culled = tEntityCulledDrawCallsThisPass;
            if (culled != 0) {
                gEntityCulledDrawCalls.fetch_add(culled, std::memory_order_relaxed);
            }
        }
        tEntityCulledDrawCallsThisPass = previousCulledCount;
        tActivePlayerCamera = previous;
    }
};

void cameraRenderDetour(void* self, void* context, const void* renderObject, void* clientInstance) {
    const auto original = functionFrom<CameraRenderFn>(gOriginalCameraRender);
    if (!original) return;
    // Keep runtime opt-out cheap too: do not classify cameras unless culling
    // is active and the complete actor/camera hook set is ready.
    if (!gModuleEnabled.load(std::memory_order_relaxed) ||
        !gEntityFrustumCullingEnabled.load(std::memory_order_relaxed) ||
        !gEntityCullingReady.load(std::memory_order_acquire)) {
        original(self, context, renderObject, clientInstance);
        return;
    }
    const auto getType = functionFrom<CameraGetTypeFn>(gOriginalCameraGetType);
    // LevelRendererCameraType::Player == 2; shadow and map cameras stay untouched.
    const bool isPlayerCamera = getType && getType(self) == 2;
    if (!isPlayerCamera || !gEntityCullingReady.load(std::memory_order_acquire)) {
        original(self, context, renderObject, clientInstance);
        return;
    }

    PlayerCameraScope scope{self};
    original(self, context, renderObject, clientInstance);
}

void actorRenderBasicDetour(void* self, void* context, void* actor, bool ignoreLighting) {
    const auto original = functionFrom<ActorRenderBasicFn>(gOriginalActorRenderBasic);
    if (!original) return;
    if (shouldCullEntity(actor)) return;
    original(self, context, actor, ignoreLighting);
}

void actorRenderCameraDetour(void* self, void* context, void* actor,
                             const void* cameraTarget, const void* position,
                             const void* rotation, bool ignoreLighting) {
    const auto original = functionFrom<ActorRenderCameraFn>(gOriginalActorRenderCamera);
    if (!original) return;
    if (shouldCullEntity(actor)) return;
    original(self, context, actor, cameraTarget, position, rotation, ignoreLighting);
}

void installBedrockRenderOptimizations(BedrockSodiumMod& mod,
                                       void* gameLibrary,
                                       pl::memory::HookHandle& cameraHook,
                                       pl::memory::HookHandle& basicActorHook,
                                       pl::memory::HookHandle& cameraActorHook) {
    // Do not attach per-actor detours in the normal FPS-first profile.
    // The user can opt in and restart to install the render hooks.
    if (!gEntityFrustumCullingEnabled.load(std::memory_order_acquire)) {
        gEntityCullingReady.store(false, std::memory_order_release);
        mod.getSelf().getLogger().info(
            "Entity frustum culling is off; actor render hooks were not installed.");
        return;
    }

    auto cameraRender = findGameSymbol(
        gameLibrary,
        "_ZN19LevelRendererCamera6renderER22BaseActorRenderContextRK16ViewRenderObjectR15IClientInstance");
    if (!cameraRender) {
        // render() is the 23rd virtual method after the two destructor slots.
        const auto render = pl::memory::resolveVtableFunction(
            "19LevelRendererCamera", 24, "libminecraftpe.so");
        cameraRender = reinterpret_cast<void*>(render);
    }
    auto cameraType = findGameSymbol(
        gameLibrary, "_ZNK19LevelRendererCamera13getCameraTypeEv");
    if (!cameraType) {
        // getCameraType() follows the two destructor slots in the base vtable.
        const auto getType = pl::memory::resolveVtableFunction(
            "19LevelRendererCamera", 2, "libminecraftpe.so");
        cameraType = reinterpret_cast<void*>(getType);
    }
    const auto actorRenderBasic = findGameSymbol(
        gameLibrary, "_ZN21ActorRenderDispatcher6renderER22BaseActorRenderContextR5Actorb");
    const auto actorRenderCamera = findGameSymbol(
        gameLibrary, "_ZN21ActorRenderDispatcher6renderER22BaseActorRenderContextR5ActorRK4Vec3S6_RK4Vec2b");
    const auto actorGetAabb = findGameSymbol(gameLibrary, "_ZNK5Actor7getAABBEv");
    const auto cameraIsAabbVisible = findGameSymbol(
        gameLibrary, "_ZNK19LevelRendererCamera13isAABBVisibleERK4AABBb");

    const bool entitySymbolsReady = cameraRender && cameraType && actorRenderBasic &&
        actorRenderCamera && actorGetAabb && cameraIsAabbVisible;
    if (entitySymbolsReady) {
        gOriginalCameraGetType = const_cast<void*>(cameraType);
        gOriginalActorGetAabb = const_cast<void*>(actorGetAabb);
        gOriginalCameraIsAabbVisible = const_cast<void*>(cameraIsAabbVisible);
        cameraHook = pl::memory::HookHandle(
            const_cast<void*>(cameraRender), reinterpret_cast<void*>(&cameraRenderDetour),
            &gOriginalCameraRender);
        basicActorHook = pl::memory::HookHandle(
            const_cast<void*>(actorRenderBasic), reinterpret_cast<void*>(&actorRenderBasicDetour),
            &gOriginalActorRenderBasic);
        cameraActorHook = pl::memory::HookHandle(
            const_cast<void*>(actorRenderCamera), reinterpret_cast<void*>(&actorRenderCameraDetour),
            &gOriginalActorRenderCamera);
        const bool ready = cameraHook.installed() && basicActorHook.installed() &&
            cameraActorHook.installed();
        gEntityCullingReady.store(ready, std::memory_order_release);
        if (!ready) {
            cameraActorHook.reset();
            basicActorHook.reset();
            cameraHook.reset();
            mod.getSelf().getLogger().warn(
                "Entity frustum culling symbols were found but one or more hooks failed; disabled safely.");
        } else {
            mod.getSelf().getLogger().info(
                "Entity frustum culling is installed on LevelRendererCamera::render and classifies the active camera through getCameraType (player camera only; shadow cameras excluded).");
        }
    } else {
        gEntityCullingReady.store(false, std::memory_order_release);
        mod.getSelf().getLogger().warn(
            "Entity frustum culling unavailable: LevelRendererCamera::render, getCameraType, or an actor/AABB visibility hook could not be resolved on this game build.");
    }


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
    const EGLBoolean result = original(display, surface);
    return result;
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
    return gModuleEnabled.load(std::memory_order_relaxed) &&
           gTextureBindCache.load(std::memory_order_relaxed) &&
           gTextureBindCacheReady.load(std::memory_order_acquire);
}
void resetTextureCacheForCurrentContext() {
    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tTextureCache.contextValid = false;
        tTextureCache.activeUnitValid = false;
        return;
    }
    const std::uint64_t contextEpoch = gContextEpoch.load(std::memory_order_acquire);
    const std::uint64_t resourceEpoch = gTextureResourceEpoch.load(std::memory_order_acquire);
    if (tTextureCache.contextValid && tTextureCache.context == context &&
        tTextureCache.contextEpoch == contextEpoch &&
        tTextureCache.resourceEpoch == resourceEpoch) return;
    for (auto &unit : tTextureCache.valid) unit.fill(false);
    tTextureCache.context = context;
    tTextureCache.contextEpoch = contextEpoch;
    tTextureCache.resourceEpoch = resourceEpoch;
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
        if (gTrackGlStats.load(std::memory_order_relaxed)) {
            gSkippedTextureCalls.fetch_add(1, std::memory_order_relaxed);
        }
        return;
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
        if (gTrackGlStats.load(std::memory_order_relaxed)) {
            gSkippedTextureCalls.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    }
    original(target, texture);
    tTextureCache.bindings[unit][targetSlot] = texture;
    tTextureCache.valid[unit][targetSlot] = true;
}
void deleteTexturesDetour(GLsizei count, const GLuint *textures) {
    const auto original = functionFrom<GlDeleteTexturesFn>(gOriginalDeleteTextures);
    if (original) original(count, textures);
    if (count > 0 && textures) {
        // Texture deletion must not invalidate program/buffer/VAO/FBO state caches.
        gTextureResourceEpoch.fetch_add(1, std::memory_order_acq_rel);
        invalidateTextureCache();
    }
}

bool resetSimpleBindingCache(SimpleBindingCache &cache, GLenum bindingQuery,
                              const std::atomic<std::uint64_t> &resourceEpochSource) {
    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        cache.valid = false;
        return false;
    }
    const std::uint64_t contextEpoch = gContextEpoch.load(std::memory_order_acquire);
    const std::uint64_t resourceEpoch = resourceEpochSource.load(std::memory_order_acquire);
    if (cache.valid && cache.context == context &&
        cache.contextEpoch == contextEpoch && cache.resourceEpoch == resourceEpoch) return true;
    GLint binding = 0;
    glGetIntegerv(bindingQuery, &binding);
    cache.context = context;
    cache.value = static_cast<GLuint>(binding);
    cache.contextEpoch = contextEpoch;
    cache.resourceEpoch = resourceEpoch;
    cache.valid = true;
    return true;
}

bool resetFramebufferCache() {
    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tFramebufferCache.valid = false;
        return false;
    }
    const std::uint64_t contextEpoch = gContextEpoch.load(std::memory_order_acquire);
    const std::uint64_t resourceEpoch = gFramebufferResourceEpoch.load(std::memory_order_acquire);
    if (tFramebufferCache.valid && tFramebufferCache.context == context &&
        tFramebufferCache.contextEpoch == contextEpoch &&
        tFramebufferCache.resourceEpoch == resourceEpoch) return true;
    GLint draw = 0;
    GLint read = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    tFramebufferCache.context = context;
    tFramebufferCache.draw = static_cast<GLuint>(draw);
    tFramebufferCache.read = static_cast<GLuint>(read);
    tFramebufferCache.contextEpoch = contextEpoch;
    tFramebufferCache.resourceEpoch = resourceEpoch;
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
    if (!resetSimpleBindingCache(tArrayBufferCache, GL_ARRAY_BUFFER_BINDING, gBufferResourceEpoch)) {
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
    if (original) original(count, buffers);
    if (count > 0 && buffers) {
        gBufferResourceEpoch.fetch_add(1, std::memory_order_acq_rel);
        tArrayBufferCache.valid = false;
    }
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
    if (!resetSimpleBindingCache(tVertexArrayCache, GL_VERTEX_ARRAY_BINDING, gVertexArrayResourceEpoch)) {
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
    if (original) original(count, arrays);
    if (count > 0 && arrays) {
        gVertexArrayResourceEpoch.fetch_add(1, std::memory_order_acq_rel);
        tVertexArrayCache.valid = false;
    }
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
    if (original) original(count, framebuffers);
    if (count > 0 && framebuffers) {
        gFramebufferResourceEpoch.fetch_add(1, std::memory_order_acq_rel);
        tFramebufferCache.valid = false;
    }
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

    const EGLContext context = trackedCurrentContext();
    if (context == EGL_NO_CONTEXT) {
        tProgramCache.valid = false;
        original(program);
        return;
    }

    const std::uint64_t contextEpoch = gContextEpoch.load(std::memory_order_relaxed);
    const std::uint64_t resourceEpoch = gProgramResourceEpoch.load(std::memory_order_relaxed);
    if (tProgramCache.valid && tProgramCache.context == context &&
        tProgramCache.contextEpoch == contextEpoch &&
        tProgramCache.resourceEpoch == resourceEpoch && tProgramCache.program == program) {
        if (gTrackGlStats.load(std::memory_order_relaxed)) gSkippedProgramBinds.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    original(program);
    tProgramCache.context = context;
    tProgramCache.program = program;
    tProgramCache.contextEpoch = contextEpoch;
    tProgramCache.resourceEpoch = resourceEpoch;
    tProgramCache.valid = true;
}

void deleteProgramDetour(GLuint program) {
    const auto original = functionFrom<GlDeleteProgramFn>(gOriginalDeleteProgram);
    if (original) original(program);

    // Invalidate program bindings across threads without flushing unrelated GL state.
    gProgramResourceEpoch.fetch_add(1, std::memory_order_acq_rel);
    tProgramCache.valid = false;
}

void linkProgramDetour(GLuint program) {
    const auto original = functionFrom<GlLinkProgramFn>(gOriginalLinkProgram);
    if (original) original(program);

    // Linking can change a program's executable; invalidate only program bindings.
    gProgramResourceEpoch.fetch_add(1, std::memory_order_acq_rel);
    tProgramCache.valid = false;
}

void onModuleToggle(std::string_view, bool enabled) {
    gModuleEnabled.store(enabled, std::memory_order_relaxed);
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
            !gArkeDetected.load(std::memory_order_relaxed) &&
            gStateCallCulling.load(std::memory_order_relaxed);
        const bool performanceCapable = rendererCompatible &&
            (profile.tier == optimizer::Tier::Balanced ||
             profile.tier == optimizer::Tier::High);
        const bool maximumFps = profile.tier == optimizer::Tier::High;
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
    }

    invalidateGlStateCaches();
    refreshSettingsSchema();
}

void onConfigChanged(std::string_view, std::string_view key,
                     std::string_view value) {
    const bool enabled = parseBool(value);
    if (key == "show_fps") {
        gShowFps.store(enabled, std::memory_order_relaxed);
        gTrackGlStats.store(enabled && gShowGlStats.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
        if (!enabled) clearHudOverlay();
    } else if (key == "show_gl_stats") {
        gShowGlStats.store(enabled, std::memory_order_relaxed);
        gTrackGlStats.store(enabled && gShowFps.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
    } else if (key == "hud_refresh_ms") {
        try {
            const int refreshMs = std::stoi(std::string(value));
            gHudRefreshMs.store(std::clamp(refreshMs, 250, 2000),
                                std::memory_order_relaxed);
        } catch (...) {
            // Ignore malformed UI values and keep the last valid interval.
        }
    } else if (key == "state_call_culling") {
        gStateCallCulling.store(enabled, std::memory_order_relaxed);
        gManualCacheOverride.store(true, std::memory_order_relaxed);
        gManualTextureCacheOverride.store(true, std::memory_order_relaxed);
        gManualBufferCacheOverride.store(true, std::memory_order_relaxed);
        gManualVertexArrayCacheOverride.store(true, std::memory_order_relaxed);
        gManualFramebufferCacheOverride.store(true, std::memory_order_relaxed);
        const bool allowed = enabled &&
            !gArkeDetected.load(std::memory_order_relaxed);
        gProgramBindCache.store(allowed && gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gTextureBindCache.store(allowed && gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gBufferBindCache.store(allowed && gBufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gVertexArrayBindCache.store(allowed && gVertexArrayBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        gFramebufferBindCache.store(allowed && gFramebufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "entity_frustum_culling_opt_in") {
        gEntityFrustumCullingEnabled.store(enabled, std::memory_order_release);
    } else if (key == "disable_vsync") {
        gManualVsyncOverride.store(true, std::memory_order_relaxed);
        gDisableVsync.store(enabled, std::memory_order_relaxed);
    } else if (key == "program_bind_cache") {
        gManualCacheOverride.store(true, std::memory_order_relaxed);
        gProgramBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            !gArkeDetected.load(std::memory_order_relaxed) &&
            gProgramBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
    } else if (key == "texture_bind_cache") {
        gManualTextureCacheOverride.store(true, std::memory_order_relaxed);
        gTextureBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            !gArkeDetected.load(std::memory_order_relaxed) &&
            gTextureBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "buffer_bind_cache") {
        gManualBufferCacheOverride.store(true, std::memory_order_relaxed);
        gBufferBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            !gArkeDetected.load(std::memory_order_relaxed) &&
            gBufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "vertex_array_bind_cache") {
        gManualVertexArrayCacheOverride.store(true, std::memory_order_relaxed);
        gVertexArrayBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            !gArkeDetected.load(std::memory_order_relaxed) &&
            gVertexArrayBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
    } else if (key == "framebuffer_bind_cache") {
        gManualFramebufferCacheOverride.store(true, std::memory_order_relaxed);
        gFramebufferBindCache.store(enabled && gStateCallCulling.load(std::memory_order_relaxed) &&
            !gArkeDetected.load(std::memory_order_relaxed) &&
            gFramebufferBindCacheReady.load(std::memory_order_acquire), std::memory_order_relaxed);
        invalidateGlStateCaches();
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
    schema.category("automatic", "Automatic optimization",
                    "Detects your Android device and selects a safe performance profile.")
          .category("graphics", "Graphics optimizations",
                    "Entity culling is off by default to prioritize FPS. Enable it only when useful and restart Minecraft so its actor-render hooks can be installed.")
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
    vsyncNode.description = "May raise uncapped FPS, but can increase battery use, heat and frame-time variance.";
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
    stateCullNode.description = "Skips redundant program, texture, array-buffer, vertex-array and framebuffer state changes across the renderer. This can also reduce setup overhead during HUD/menu draws; it does not skip draw calls, widgets or entity rendering.";
    stateCullNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    stateCullNode.defaultValue = "true";
    stateCullNode.currentValue = gStateCallCulling.load(std::memory_order_relaxed) ? "true" : "false";
    stateCullNode.hasCurrentValue = true;
    schema.node(std::move(stateCullNode));

    addInfoNode(schema, "hud_ui_optimization_scope", "hud", "HUD / UI optimization scope",
                "This uses shared renderer-state caches, not a HUD-only hook. HUD and menu passes can benefit when they repeat the same GL states, but vanilla widget redraw frequency and draw count are unchanged. Automatic profiles enable supported caches on Balanced / Maximum FPS devices; Arke forces them off.");

    pl::modmenu::ConfigNodeV2 entityCullNode;
    entityCullNode.id = "entity_frustum_culling_opt_in";
    entityCullNode.key = "entity_frustum_culling_opt_in";
    entityCullNode.category = "graphics";
    entityCullNode.title = "Entity frustum culling";
    entityCullNode.description = gEntityCullingReady.load(std::memory_order_acquire)
        ? "Optional CPU-side AABB/frustum checks skip off-screen entity draws. Off by default; enable and restart Minecraft to install the render hooks. The checks can cost more CPU than they save on some phones, so enable only when they improve your frame time."
        : "Not active because it is disabled. Turn it on and restart Minecraft to install the render hooks; if it is still unavailable after restart, this game build did not provide the required renderer symbols.";
    entityCullNode.type = pl::modmenu::ConfigControlTypeV2::Toggle;
    entityCullNode.defaultValue = "false";
    // Keep the requested setting visible even when a game build cannot resolve
    // the native hooks. Hook readiness is a separate diagnostic, not the toggle.
    entityCullNode.currentValue =
        gEntityFrustumCullingEnabled.load(std::memory_order_relaxed) ? "true" : "false";
    entityCullNode.hasCurrentValue = true;
    schema.node(std::move(entityCullNode));

    addInfoNode(schema, "entity_culling_status", "graphics", "Entity culling diagnostics",
        std::string("Setting: ") +
        (gEntityFrustumCullingEnabled.load(std::memory_order_relaxed) ? "on" : "off") +
        " | Player-camera hook: " +
        (gEntityCullingReady.load(std::memory_order_acquire) ? "ready" : "unavailable") +
        " | Entity draw calls actually skipped: " +
        std::to_string(gEntityCulledDrawCalls.load(std::memory_order_relaxed)));

    addInfoNode(schema, "shader_compatibility", "graphics", "Shader-mod compatibility",
                gArkeDetected.load(std::memory_order_relaxed)
                    ? "Arke detected in the mods folder. Redundant GL state-call caches are forced off to avoid interfering with its shader renderer."
                    : "When Arke is present in the mods folder, redundant GL state-call caches are automatically forced off.");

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
    mSelf.getLogger().info("Sodium+ 2.1.6 loaded for Android ARM64 / Minecraft 1.26.70");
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
    // Resolve against the already-loaded game image only. Never dlopen a second game instance.
    if (!mMinecraftLibrary) {
        mMinecraftLibrary = dlopen("libminecraftpe.so", RTLD_NOW | RTLD_NOLOAD);
    }
    detail::installBedrockRenderOptimizations(
        *this, mMinecraftLibrary, mCameraRenderHook, mEntityRenderBasicHook,
        mEntityRenderCameraHook);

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
    mEntityRenderCameraHook.reset();
    mEntityRenderBasicHook.reset();
    mCameraRenderHook.reset();
    detail::gEntityCullingReady.store(false, std::memory_order_release);
    detail::tActivePlayerCamera = nullptr;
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
    detail::gProgramBindCacheReady.store(false, std::memory_order_release);
    detail::gTextureBindCacheReady.store(false, std::memory_order_release);
    detail::gBufferBindCacheReady.store(false, std::memory_order_release);
    detail::gVertexArrayBindCacheReady.store(false, std::memory_order_release);
    detail::gFramebufferBindCacheReady.store(false, std::memory_order_release);
    detail::invalidateGlStateCaches();
}

void BedrockSodiumMod::closeGraphicsLibraries() {
    if (mMinecraftLibrary) {
        dlclose(mMinecraftLibrary);
        mMinecraftLibrary = nullptr;
    }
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
