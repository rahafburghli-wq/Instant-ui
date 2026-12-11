#include "RenderOptimizations.h"

#include <ll/api/memory/Hook.h>

#include <mc/client/renderer/BaseActorRenderContext.h>
#include <mc/client/renderer/actor/ActorRenderDispatcher.h>
#include <mc/client/renderer/actor/ActorRenderer.h>
#include <mc/client/renderer/game/LevelRendererCamera.h>
#include <mc/client/renderer/game/LevelRendererCameraType.h>
#include <mc/client/renderer/game/TerrainMaterialVariationManager.h>
#include <mc/deps/core/math/Vec2.h>
#include <mc/deps/core/math/Vec3.h>
#include <mc/deps/minecraft_renderer/renderer/MaterialPtr.h>
#include <mc/world/actor/Actor.h>
#include <mc/world/phys/AABB.h>
#include <mc/client/game/IClientInstance.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <string>
#include <utility>

namespace {

using ActorRenderBasic = void (ActorRenderDispatcher::*)(BaseActorRenderContext&, Actor&, bool);
using ActorRenderCamera = void (ActorRenderDispatcher::*)(
    BaseActorRenderContext&, Actor&, Vec3 const&, Vec3 const&, Vec2 const&, bool);

std::atomic<bool> gEntityFrustumCullingEnabled{true};
std::atomic<bool> gChunkMaterialCacheEnabled{true};
std::atomic<std::uint64_t> gMaterialCacheGeneration{1};

thread_local LevelRendererCamera* tActivePlayerCamera = nullptr;

struct CameraScope {
    LevelRendererCamera* previous;
    explicit CameraScope(LevelRendererCamera* current) noexcept
    : previous(std::exchange(tActivePlayerCamera, current)) {}
    ~CameraScope() { tActivePlayerCamera = previous; }
};

bool shouldSkipActor(ActorRenderDispatcher& dispatcher,
                     BaseActorRenderContext& context,
                     Actor& actor) {
    if (!gEntityFrustumCullingEnabled.load(std::memory_order_relaxed)) return false;

    auto* camera = tActivePlayerCamera;
    if (!camera) return false;

    // Keep the first-person camera actor and local player on the vanilla path.
    IClientInstance& client = static_cast<IClientInstance&>(context.mClientInstance);
    if (&actor == client.getCameraActor() || &actor == client.getLocalPlayer()) return false;

    // Passengers and attached actors may extend beyond their own model bounds.
    if (actor.getVehicle() != nullptr) return false;

    auto renderer = dispatcher._getRenderer(actor);
    if (!renderer) return false;

    const AABB renderBounds = renderer->getRenderBounds(actor);
    const Vec3 halfExtent = (renderBounds.max - renderBounds.min) * 0.5f;
    const float radius = std::sqrt(
        halfExtent.x * halfExtent.x +
        halfExtent.y * halfExtent.y +
        halfExtent.z * halfExtent.z);
    return !camera->cullerIsVisible(renderBounds.center(), radius);
}

void invalidateMaterialLookupCaches() noexcept {
    gMaterialCacheGeneration.fetch_add(1, std::memory_order_acq_rel);
}

struct MaterialCacheEntry {
    TerrainMaterialVariationManager const* manager{};
    TerrainLayer const* layer{};
    TerrainLayerLOD lod{};
    mce::MaterialPtr const* material{};
};

thread_local std::array<MaterialCacheEntry, 64> tMaterialCache{};
thread_local std::uint64_t tMaterialCacheGeneration{};

void synchronizeThreadCache() noexcept {
    const auto current = gMaterialCacheGeneration.load(std::memory_order_acquire);
    if (current == tMaterialCacheGeneration) return;
    tMaterialCache.fill({});
    tMaterialCacheGeneration = current;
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

LL_TYPE_INSTANCE_HOOK(
    SodiumPlusTerrainMaterialLookupHook,
    ll::memory::HookPriority::Low,
    TerrainMaterialVariationManager,
    &TerrainMaterialVariationManager::getMaterial,
    mce::MaterialPtr const&,
    TerrainLayer const& layer,
    TerrainLayerLOD lod
) {
    if (!gChunkMaterialCacheEnabled.load(std::memory_order_relaxed)) {
        return origin(layer, lod);
    }

    synchronizeThreadCache();
    const auto hash =
        (reinterpret_cast<std::uintptr_t>(this) >> 4) ^
        (reinterpret_cast<std::uintptr_t>(&layer) >> 4) ^
        static_cast<std::uintptr_t>(lod);
    auto& slot = tMaterialCache[hash & (tMaterialCache.size() - 1)];
    if (slot.manager == this && slot.layer == &layer &&
        slot.lod == lod && slot.material != nullptr) {
        return *slot.material;
    }

    auto const& material = origin(layer, lod);
    slot = MaterialCacheEntry{this, &layer, lod, &material};
    return material;
}

LL_TYPE_INSTANCE_HOOK(
    SodiumPlusTerrainMaterialPopulateHook,
    ll::memory::HookPriority::Highest,
    TerrainMaterialVariationManager,
    &TerrainMaterialVariationManager::populateMaterialList,
    void,
    bool assertIfMaterialIsntFound
) {
    invalidateMaterialLookupCaches();
    origin(assertIfMaterialIsntFound);
    invalidateMaterialLookupCaches();
}

LL_TYPE_INSTANCE_HOOK(
    SodiumPlusTerrainMaterialAddVariationHook,
    ll::memory::HookPriority::Highest,
    TerrainMaterialVariationManager,
    &TerrainMaterialVariationManager::addVariation,
    void,
    std::string const& variationNames
) {
    invalidateMaterialLookupCaches();
    origin(variationNames);
    invalidateMaterialLookupCaches();
}

LL_TYPE_INSTANCE_HOOK(
    SodiumPlusTerrainMaterialDestroyHook,
    ll::memory::HookPriority::Highest,
    TerrainMaterialVariationManager,
    &TerrainMaterialVariationManager::$dtor,
    void
) {
    invalidateMaterialLookupCaches();
    origin();
    invalidateMaterialLookupCaches();
}

bool gCameraHookInstalled{};
bool gActorBasicHookInstalled{};
bool gActorCameraHookInstalled{};
bool gMaterialLookupHookInstalled{};
bool gMaterialPopulateHookInstalled{};
bool gMaterialAddVariationHookInstalled{};
bool gMaterialDestroyHookInstalled{};

void unhookEntityCulling() {
    if (gActorCameraHookInstalled) SodiumPlusActorRenderCameraHook::unhook();
    if (gActorBasicHookInstalled) SodiumPlusActorRenderBasicHook::unhook();
    if (gCameraHookInstalled) SodiumPlusPlayerCameraRenderHook::unhook();
    gActorCameraHookInstalled = false;
    gActorBasicHookInstalled = false;
    gCameraHookInstalled = false;
    tActivePlayerCamera = nullptr;
}

void unhookChunkMaterialCache() {
    if (gMaterialLookupHookInstalled) SodiumPlusTerrainMaterialLookupHook::unhook();
    if (gMaterialPopulateHookInstalled) SodiumPlusTerrainMaterialPopulateHook::unhook();
    if (gMaterialAddVariationHookInstalled) SodiumPlusTerrainMaterialAddVariationHook::unhook();
    if (gMaterialDestroyHookInstalled) SodiumPlusTerrainMaterialDestroyHook::unhook();
    gMaterialLookupHookInstalled = false;
    gMaterialPopulateHookInstalled = false;
    gMaterialAddVariationHookInstalled = false;
    gMaterialDestroyHookInstalled = false;
    invalidateMaterialLookupCaches();
}

} // namespace

void SodiumPlusRenderOptimizationsSetSettings(bool entityFrustumCulling, bool chunkMaterialCache) {
    gEntityFrustumCullingEnabled.store(entityFrustumCulling, std::memory_order_release);
    gChunkMaterialCacheEnabled.store(chunkMaterialCache, std::memory_order_release);
}

bool SodiumPlusRenderOptimizationsStart() {
    // Install the camera context hook before actor hooks so every actor draw can
    // be associated with the correct player frustum. Shadow cameras are excluded.
    gCameraHookInstalled = SodiumPlusPlayerCameraRenderHook::hook() == 0;
    gActorBasicHookInstalled = SodiumPlusActorRenderBasicHook::hook() == 0;
    gActorCameraHookInstalled = SodiumPlusActorRenderCameraHook::hook() == 0;

    const bool entityHooksReady =
        gCameraHookInstalled && gActorBasicHookInstalled && gActorCameraHookInstalled;
    if (!entityHooksReady) unhookEntityCulling();

    gMaterialPopulateHookInstalled = SodiumPlusTerrainMaterialPopulateHook::hook() == 0;
    gMaterialAddVariationHookInstalled = SodiumPlusTerrainMaterialAddVariationHook::hook() == 0;
    gMaterialDestroyHookInstalled = SodiumPlusTerrainMaterialDestroyHook::hook() == 0;
    gMaterialLookupHookInstalled = SodiumPlusTerrainMaterialLookupHook::hook() == 0;

    const bool materialHooksReady = gMaterialLookupHookInstalled &&
        gMaterialPopulateHookInstalled && gMaterialAddVariationHookInstalled &&
        gMaterialDestroyHookInstalled;
    if (!materialHooksReady) unhookChunkMaterialCache();

    return entityHooksReady || materialHooksReady;
}

void SodiumPlusRenderOptimizationsFrameBoundary() {
    invalidateMaterialLookupCaches();
}

void SodiumPlusRenderOptimizationsStop() {
    unhookEntityCulling();
    unhookChunkMaterialCache();
}
