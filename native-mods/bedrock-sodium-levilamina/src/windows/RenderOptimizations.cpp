#include "RenderOptimizations.h"

#include <ll/api/memory/Hook.h>

#include <mc/client/game/IClientInstance.h>
#include <mc/client/player/LocalPlayer.h>
#include <mc/client/renderer/BaseActorRenderContext.h>
#include <mc/client/renderer/actor/ActorRenderDispatcher.h>
#include <mc/client/renderer/actor/ActorRenderer.h>
#include <mc/client/renderer/game/LevelRendererCamera.h>
#include <mc/client/renderer/game/LevelRendererCameraType.h>
#include <mc/deps/core/math/Vec2.h>
#include <mc/deps/core/math/Vec3.h>
#include <mc/world/actor/Actor.h>
#include <mc/world/phys/AABB.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <utility>

namespace {

using ActorRenderBasic = void (ActorRenderDispatcher::*)(BaseActorRenderContext&, Actor&, bool);
using ActorRenderCamera = void (ActorRenderDispatcher::*)(
    BaseActorRenderContext&, Actor&, Vec3 const&, Vec3 const&, Vec2 const&, bool);

std::atomic<bool> gEntityFrustumCullingEnabled{true};
std::atomic<std::uint64_t> gEntityCulledDrawCalls{0};
thread_local std::uint64_t tEntityCulledDrawCallsThisPass{};
thread_local LevelRendererCamera* tActivePlayerCamera = nullptr;

struct CameraScope {
    LevelRendererCamera* previous;
    std::uint64_t previousCulledCount;
    bool flushCulledCount;

    explicit CameraScope(LevelRendererCamera* current) noexcept
        : previous(tActivePlayerCamera),
          previousCulledCount(tEntityCulledDrawCallsThisPass),
          flushCulledCount(current != nullptr && previous == nullptr) {
        if (flushCulledCount) tEntityCulledDrawCallsThisPass = 0;
        tActivePlayerCamera = current;
    }

    ~CameraScope() {
        // Aggregate the diagnostic counter once per player-camera pass.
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

bool shouldSkipActor(ActorRenderDispatcher& dispatcher,
                     BaseActorRenderContext& context,
                     Actor& actor) {
    if (!gEntityFrustumCullingEnabled.load(std::memory_order_relaxed)) return false;

    auto* camera = tActivePlayerCamera;
    if (!camera) return false;

    // Preserve first-person and local-player rendering.
    IClientInstance& client = static_cast<IClientInstance&>(context.mClientInstance);
    if (&actor == client.getCameraActor() ||
        &actor == static_cast<Actor*>(client.getLocalPlayer())) return false;

    // Attached/passenger render bounds can exceed the actor's model bounds.
    if (actor.getVehicle() != nullptr) return false;

    auto renderer = dispatcher._getRenderer(actor);
    if (!renderer) return false;

    const AABB bounds = renderer->getRenderBounds(actor);
    const Vec3 halfExtent = (bounds.max - bounds.min) * 0.5f;
    const float radius = std::sqrt(
        halfExtent.x * halfExtent.x +
        halfExtent.y * halfExtent.y +
        halfExtent.z * halfExtent.z);

    if (camera->cullerIsVisible(bounds.center(), radius)) return false;
    ++tEntityCulledDrawCallsThisPass;
    return true;
}

LL_TYPE_INSTANCE_HOOK(
    SodiumPlusPlayerCameraRenderHook,
    ll::memory::HookPriority::High,
    LevelRendererCamera,
    &LevelRendererCamera::$render,
    void,
    BaseActorRenderContext& context,
    ViewRenderObject const& renderObject,
    IClientInstance& clientInstance
) {
    // Bypass camera classification entirely when the feature is not active.
    if (!gEntityFrustumCullingEnabled.load(std::memory_order_relaxed)) {
        origin(context, renderObject, clientInstance);
        return;
    }

    // LevelRendererPlayer derives from LevelRendererCamera through
    // LevelRendererCameraListeners, but shadow and other camera instances use
    // the same base render method. Only establish a culling scope for Player.
    LevelRendererCamera* current =
        getCameraType() == LevelRendererCameraType::Player ? this : nullptr;
    CameraScope scope{current};
    origin(context, renderObject, clientInstance);
}

LL_TYPE_INSTANCE_HOOK(
    SodiumPlusActorRenderBasicHook,
    ll::memory::HookPriority::Lowest,
    ActorRenderDispatcher,
    static_cast<ActorRenderBasic>(&ActorRenderDispatcher::render),
    void,
    BaseActorRenderContext& context,
    Actor& actor,
    bool ignoreLighting
) {
    if (shouldSkipActor(*this, context, actor)) return;
    origin(context, actor, ignoreLighting);
}

LL_TYPE_INSTANCE_HOOK(
    SodiumPlusActorRenderCameraHook,
    ll::memory::HookPriority::Lowest,
    ActorRenderDispatcher,
    static_cast<ActorRenderCamera>(&ActorRenderDispatcher::render),
    void,
    BaseActorRenderContext& context,
    Actor& actor,
    Vec3 const& cameraTarget,
    Vec3 const& position,
    Vec2 const& rotation,
    bool ignoreLighting
) {
    if (shouldSkipActor(*this, context, actor)) return;
    origin(context, actor, cameraTarget, position, rotation, ignoreLighting);
}

bool gCameraHookInstalled{};
bool gActorBasicHookInstalled{};
bool gActorCameraHookInstalled{};

void unhookEntityCulling() {
    if (gActorCameraHookInstalled) SodiumPlusActorRenderCameraHook::unhook();
    if (gActorBasicHookInstalled) SodiumPlusActorRenderBasicHook::unhook();
    if (gCameraHookInstalled) SodiumPlusPlayerCameraRenderHook::unhook();
    gActorCameraHookInstalled = false;
    gActorBasicHookInstalled = false;
    gCameraHookInstalled = false;
    tActivePlayerCamera = nullptr;
}

} // namespace

void SodiumPlusRenderOptimizationsSetSettings(bool entityFrustumCulling) {
    gEntityFrustumCullingEnabled.store(entityFrustumCulling, std::memory_order_release);
}

std::uint64_t SodiumPlusRenderOptimizationsGetCulledDrawCount() {
    return gEntityCulledDrawCalls.load(std::memory_order_relaxed);
}

bool SodiumPlusRenderOptimizationsStart() {
    // Keep actor-render detours out of the normal FPS-first path. A user who
    // opts in must restart so the hooks can be installed during initialization.
    if (!gEntityFrustumCullingEnabled.load(std::memory_order_acquire)) {
        unhookEntityCulling();
        return false;
    }

    // Associate actor draws with the active player camera. Shadow cameras are excluded.
    gCameraHookInstalled = SodiumPlusPlayerCameraRenderHook::hook() == 0;
    gActorBasicHookInstalled = SodiumPlusActorRenderBasicHook::hook() == 0;
    gActorCameraHookInstalled = SodiumPlusActorRenderCameraHook::hook() == 0;

    const bool ready =
        gCameraHookInstalled && gActorBasicHookInstalled && gActorCameraHookInstalled;
    if (!ready) unhookEntityCulling();
    return ready;
}

void SodiumPlusRenderOptimizationsStop() {
    unhookEntityCulling();
}
