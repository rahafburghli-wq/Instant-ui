#include "optimizer/EntityCulling.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <elf.h>
#include <link.h>
#include <mutex>
#include <string>
#include <string_view>

#include <pl/memory/Hook.hpp>

namespace bedrock_sodium::entity_culling {
namespace {

constexpr std::array<unsigned char, 20> kSupportedBuildId{
    0xc4, 0x9c, 0xfa, 0x3e, 0x05, 0x86, 0x91, 0x04, 0xc8, 0x91,
    0x54, 0x06, 0xb8, 0x86, 0x59, 0x45, 0xb9, 0xd9, 0xc8, 0xa7
};

// Exact Bedrock 1.26.70.03_RC2 ARM64 layout/signatures from the uploaded
// libminecraftpe.so. These offsets are only used after the GNU build ID matches.
constexpr uintptr_t kPlayerCameraVtable = 0x139994b8;
constexpr uintptr_t kPlayerCameraType = 0x133ddc40;
constexpr uintptr_t kPlayerCameraRender = 0x7bb1168;
constexpr uintptr_t kCameraActorQueueOffset = 0x1d8;
constexpr uintptr_t kCameraPositionOffset = 0x64c;
constexpr uintptr_t kCameraTargetPositionOffset = 0x658;
constexpr uintptr_t kActorCategoryOffset = 0x214;
constexpr uintptr_t kActorBuiltInComponentsOffset = 0x21c;
constexpr std::uint32_t kPlayerCategory = 1u << 0;
constexpr std::uint32_t kRidableCategory = 1u << 8;
constexpr std::uint8_t kFullDraw = 3;
constexpr std::size_t kMaxQueuedActors = 2048;

// This deliberately uses a very wide 85-degree half-angle. It only removes
// actors whose entire AABB sphere is clearly behind/outside a broad camera cone;
// it is not a replacement for Bedrock's exact frustum or occlusion systems.
constexpr float kConservativeConeTangent = 11.4300523f; // tan(85 degrees)

struct Range {
    uintptr_t begin{};
    std::size_t size{};
};

bool contains(Range range, uintptr_t address, std::size_t bytes) noexcept {
    return address >= range.begin && address - range.begin <= range.size &&
           bytes <= range.size - (address - range.begin);
}

struct GameImage {
    uintptr_t base{};
    std::array<Range, 32> readable{};
    std::array<Range, 32> executable{};
    unsigned readableCount{};
    unsigned executableCount{};
    bool found{};
    bool buildIdMatches{};

    bool isReadable(uintptr_t address, std::size_t bytes) const noexcept {
        for (unsigned i = 0; i < readableCount; ++i) {
            if (contains(readable[i], address, bytes)) return true;
        }
        return false;
    }

    bool isExecutable(uintptr_t address, std::size_t bytes = 4) const noexcept {
        for (unsigned i = 0; i < executableCount; ++i) {
            if (contains(executable[i], address, bytes)) return true;
        }
        return false;
    }
};

int inspectGameImage(dl_phdr_info *info, std::size_t, void *opaque) {
    if (!info || !info->dlpi_name) return 0;
    const std::string_view path(info->dlpi_name);
    const auto slash = path.find_last_of('/');
    const auto filename = path.substr(slash == std::string_view::npos ? 0 : slash + 1);
    if (filename != "libminecraftpe.so") return 0;

    auto &image = *static_cast<GameImage *>(opaque);
    image.found = true;
    image.base = static_cast<uintptr_t>(info->dlpi_addr);

    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const auto &ph = info->dlpi_phdr[i];
        const Range segment{
            image.base + static_cast<uintptr_t>(ph.p_vaddr),
            static_cast<std::size_t>(ph.p_memsz)
        };
        if (ph.p_type == PT_LOAD && (ph.p_flags & PF_R) && segment.size &&
            image.readableCount < image.readable.size()) {
            image.readable[image.readableCount++] = segment;
        }
        if (ph.p_type == PT_LOAD && (ph.p_flags & PF_X) && segment.size &&
            image.executableCount < image.executable.size()) {
            image.executable[image.executableCount++] = segment;
        }
    }

    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const auto &ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_NOTE || ph.p_filesz > 65536) continue;
        const uintptr_t address = image.base + static_cast<uintptr_t>(ph.p_vaddr);
        const std::size_t size = static_cast<std::size_t>(ph.p_filesz);
        if (!image.isReadable(address, size)) continue;

        const auto *bytes = reinterpret_cast<const unsigned char *>(address);
        std::size_t offset = 0;
        while (offset + 12 <= size) {
            std::uint32_t nameSize = 0, descSize = 0, type = 0;
            std::memcpy(&nameSize, bytes + offset, 4);
            std::memcpy(&descSize, bytes + offset + 4, 4);
            std::memcpy(&type, bytes + offset + 8, 4);
            offset += 12;
            const std::size_t alignedName =
                (static_cast<std::size_t>(nameSize) + 3u) & ~std::size_t(3u);
            const std::size_t alignedDesc =
                (static_cast<std::size_t>(descSize) + 3u) & ~std::size_t(3u);
            if (alignedName > size - offset) break;
            const auto *name = bytes + offset;
            offset += alignedName;
            if (alignedDesc > size - offset) break;
            if (type == NT_GNU_BUILD_ID && nameSize == 4 &&
                std::memcmp(name, "GNU", 4) == 0) {
                image.buildIdMatches =
                    descSize == kSupportedBuildId.size() &&
                    std::memcmp(bytes + offset, kSupportedBuildId.data(),
                                kSupportedBuildId.size()) == 0;
                return 1;
            }
            offset += alignedDesc;
        }
    }
    return 1;
}

template <typename T>
bool readExact(const GameImage &image, uintptr_t address, T &out) noexcept {
    if (!image.isReadable(address, sizeof(T))) return false;
    std::memcpy(&out, reinterpret_cast<const void *>(address), sizeof(T));
    return true;
}

struct VectorStorage {
    uintptr_t begin{};
    uintptr_t end{};
    uintptr_t capacity{};
};

struct Vec3 {
    float x{};
    float y{};
    float z{};
};

struct Aabb {
    Vec3 minimum{};
    Vec3 maximum{};
};

using CameraRenderFn = void (*)(void *, void *, const void *, void *);

GameImage gImage{};
std::mutex gInstallMutex;
std::atomic<bool> gEnabled{false};
std::atomic<bool> gReady{false};
std::atomic<bool> gInstallAttempted{false};
std::atomic<std::uint64_t> gCulledActors{0};
pl::memory::HookHandle gCameraRenderHook;
void *gOriginalCameraRender{};
std::string gStatus{"Experimental entity culling is OFF by default."};

bool finiteVec(const Vec3 &v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool validPointer(uintptr_t pointer) noexcept {
    return pointer >= 0x10000 && pointer <= 0x00ffffffffffffffULL;
}

bool shouldCullActor(const void *actor, std::uint8_t shadowContext,
                     const Vec3 &cameraPosition, const Vec3 &forward) noexcept {
    if (!validPointer(reinterpret_cast<uintptr_t>(actor))) return false;
    if (shadowContext != kFullDraw) return false;

    const auto actorAddress = reinterpret_cast<uintptr_t>(actor);
    std::uint32_t category = 0;
    uintptr_t componentPointers[3]{};
    std::memcpy(&category, reinterpret_cast<const void *>(
        actorAddress + kActorCategoryOffset), sizeof(category));

    // Never remove player or rideable actors. Keep their render/shadow
    // relationships intact even when their AABB is outside the broad cone.
    if ((category & (kPlayerCategory | kRidableCategory)) != 0) return false;

    std::memcpy(componentPointers, reinterpret_cast<const void *>(
        actorAddress + kActorBuiltInComponentsOffset), sizeof(componentPointers));
    const uintptr_t aabbShape = componentPointers[1];
    if (!validPointer(aabbShape)) return false;

    Aabb bounds{};
    std::memcpy(&bounds, reinterpret_cast<const void *>(aabbShape), sizeof(bounds));
    if (!finiteVec(bounds.minimum) || !finiteVec(bounds.maximum)) return false;

    const float dx = bounds.maximum.x - bounds.minimum.x;
    const float dy = bounds.maximum.y - bounds.minimum.y;
    const float dz = bounds.maximum.z - bounds.minimum.z;
    if (dx < 0.0f || dy < 0.0f || dz < 0.0f ||
        dx > 128.0f || dy > 128.0f || dz > 128.0f) return false;

    const Vec3 center{
        (bounds.minimum.x + bounds.maximum.x) * 0.5f,
        (bounds.minimum.y + bounds.maximum.y) * 0.5f,
        (bounds.minimum.z + bounds.maximum.z) * 0.5f
    };
    const float radius = (dx + dy + dz) * 0.5f; // L1 bound: conservative, no sqrt.
    const Vec3 delta{
        center.x - cameraPosition.x,
        center.y - cameraPosition.y,
        center.z - cameraPosition.z
    };
    const float forwardDistance =
        delta.x * forward.x + delta.y * forward.y + delta.z * forward.z;

    // Fully behind the camera plane.
    if (forwardDistance + radius < -0.01f) return true;

    // Outside an 85-degree cone only when the whole AABB bound is outside it.
    if (forwardDistance > radius) {
        const float totalDistanceSquared =
            delta.x * delta.x + delta.y * delta.y + delta.z * delta.z;
        const float perpendicularSquared = std::max(
            0.0f, totalDistanceSquared - forwardDistance * forwardDistance);
        // Expand by the cone slope as well as by the AABB bound. This is
        // deliberately loose: no portion of the bounded AABB may intersect
        // the 85-degree cone before an actor is removed.
        const float allowedRadius =
            forwardDistance * kConservativeConeTangent +
            radius * (1.0f + kConservativeConeTangent);
        if (perpendicularSquared > allowedRadius * allowedRadius) return true;
    }
    return false;
}

void filterPlayerActorQueue(void *camera) noexcept {
    if (!camera || !gEnabled.load(std::memory_order_relaxed) ||
        !gReady.load(std::memory_order_acquire)) return;

    const auto cameraAddress = reinterpret_cast<uintptr_t>(camera);
    if (!validPointer(cameraAddress)) return;
    uintptr_t vtable = 0;
    std::memcpy(&vtable, reinterpret_cast<const void *>(cameraAddress), sizeof(vtable));
    if (vtable != gImage.base + kPlayerCameraVtable) return;

    // Re-check the method table and type at runtime. This keeps accidental
    // calls from other renderer/camera objects on the original path.
    const auto *slots = reinterpret_cast<const uintptr_t *>(vtable);
    if (slots[2] != gImage.base + kPlayerCameraType ||
        slots[24] != gImage.base + kPlayerCameraRender) return;
    using CameraTypeFn = std::uint8_t (*)(const void *);
    const auto cameraType = reinterpret_cast<CameraTypeFn>(
        gImage.base + kPlayerCameraType);
    if (cameraType(camera) != 2) return; // Player camera only; Shadow is 3.

    Vec3 cameraPosition{}, cameraTarget{};
    std::memcpy(&cameraPosition,
                reinterpret_cast<const void *>(cameraAddress + kCameraPositionOffset),
                sizeof(cameraPosition));
    std::memcpy(&cameraTarget,
                reinterpret_cast<const void *>(cameraAddress + kCameraTargetPositionOffset),
                sizeof(cameraTarget));
    if (!finiteVec(cameraPosition) || !finiteVec(cameraTarget)) return;

    Vec3 forward{
        cameraTarget.x - cameraPosition.x,
        cameraTarget.y - cameraPosition.y,
        cameraTarget.z - cameraPosition.z
    };
    const float lengthSquared =
        forward.x * forward.x + forward.y * forward.y + forward.z * forward.z;
    if (!std::isfinite(lengthSquared) || lengthSquared < 0.0001f ||
        lengthSquared > 1000000.0f) return;
    const float inverseLength = 1.0f / std::sqrt(lengthSquared);
    forward.x *= inverseLength;
    forward.y *= inverseLength;
    forward.z *= inverseLength;

    // brstd::flat_map<Actor*, ShadowContext> stores two adjacent libc++
    // vectors: 24-byte vector<Actor*> followed by 24-byte vector<uint8_t>.
    VectorStorage actorKeys{}, shadowValues{};
    std::memcpy(&actorKeys,
                reinterpret_cast<const void *>(cameraAddress + kCameraActorQueueOffset),
                sizeof(actorKeys));
    std::memcpy(&shadowValues,
                reinterpret_cast<const void *>(cameraAddress + kCameraActorQueueOffset + 24),
                sizeof(shadowValues));

    if (!actorKeys.begin || !actorKeys.end || !shadowValues.begin ||
        !shadowValues.end || actorKeys.end < actorKeys.begin ||
        actorKeys.capacity < actorKeys.end || shadowValues.end < shadowValues.begin ||
        shadowValues.capacity < shadowValues.end) return;
    const uintptr_t actorBytes = actorKeys.end - actorKeys.begin;
    const uintptr_t shadowBytes = shadowValues.end - shadowValues.begin;
    if ((actorBytes % sizeof(uintptr_t)) != 0) return;
    const std::size_t count = actorBytes / sizeof(uintptr_t);
    if (count == 0 || count > kMaxQueuedActors || shadowBytes != count) return;

    auto **actors = reinterpret_cast<void **>(actorKeys.begin);
    auto *shadowContexts = reinterpret_cast<std::uint8_t *>(shadowValues.begin);
    std::size_t writeIndex = 0;
    std::uint64_t culledThisPass = 0;
    for (std::size_t readIndex = 0; readIndex < count; ++readIndex) {
        void *actor = actors[readIndex];
        const std::uint8_t context = shadowContexts[readIndex];
        if (shouldCullActor(actor, context, cameraPosition, forward)) {
            ++culledThisPass;
            continue;
        }
        if (writeIndex != readIndex) {
            actors[writeIndex] = actor;
            shadowContexts[writeIndex] = context;
        }
        ++writeIndex;
    }

    if (culledThisPass != 0) {
        actorKeys.end = actorKeys.begin + writeIndex * sizeof(uintptr_t);
        shadowValues.end = shadowValues.begin + writeIndex;
        std::memcpy(reinterpret_cast<void *>(cameraAddress + kCameraActorQueueOffset),
                    &actorKeys, sizeof(actorKeys));
        std::memcpy(reinterpret_cast<void *>(cameraAddress + kCameraActorQueueOffset + 24),
                    &shadowValues, sizeof(shadowValues));
        gCulledActors.fetch_add(culledThisPass, std::memory_order_relaxed);
    }
}

void cameraRenderDetour(void *self, void *context,
                        const void *renderObject, void *clientInstance) {
    const auto original = reinterpret_cast<CameraRenderFn>(gOriginalCameraRender);
    if (!original) return;
    filterPlayerActorQueue(self);
    original(self, context, renderObject, clientInstance);
}

bool validateTargetImage(GameImage &image) noexcept {
    if (!image.found || !image.buildIdMatches) return false;
    const uintptr_t vtable = image.base + kPlayerCameraVtable;
    const uintptr_t render = image.base + kPlayerCameraRender;
    const uintptr_t cameraType = image.base + kPlayerCameraType;
    if (!image.isReadable(vtable, 33 * sizeof(uintptr_t)) ||
        !image.isExecutable(render, 48) ||
        !image.isExecutable(cameraType, 8)) return false;

    const auto *slots = reinterpret_cast<const uintptr_t *>(vtable);
    if (slots[2] != cameraType || slots[24] != render ||
        slots[28] != image.base + 0x133df0a0) return false;

    constexpr std::array<std::uint32_t, 12> renderPrefix{
        0xd10143ff, 0xa9027bfd, 0xf9001bf5, 0xa9044ff4,
        0x910083fd, 0xd53bd055, 0xaa0003f3, 0xaa0803f4,
        0xf94016a9, 0xf81f83a9, 0xf9415401, 0x910023e0
    };
    for (std::size_t i = 0; i < renderPrefix.size(); ++i) {
        std::uint32_t actual = 0;
        std::memcpy(&actual, reinterpret_cast<const void *>(render + i * 4), 4);
        if (actual != renderPrefix[i]) return false;
    }
    const std::array<std::uint32_t, 2> typePrefix{0x52800040, 0xd65f03c0};
    for (std::size_t i = 0; i < typePrefix.size(); ++i) {
        std::uint32_t actual = 0;
        std::memcpy(&actual, reinterpret_cast<const void *>(cameraType + i * 4), 4);
        if (actual != typePrefix[i]) return false;
    }
    return true;
}

} // namespace

void setEnabled(bool enabled) noexcept {
    gEnabled.store(enabled, std::memory_order_release);
}

bool ensureInstalled() noexcept {
    if (!gEnabled.load(std::memory_order_acquire)) return false;
    if (gReady.load(std::memory_order_acquire)) return true;

    std::lock_guard<std::mutex> lock(gInstallMutex);
    if (!gEnabled.load(std::memory_order_relaxed)) return false;
    if (gReady.load(std::memory_order_relaxed)) return true;
    if (gInstallAttempted.load(std::memory_order_acquire)) return false;

    gImage = {};
    dl_iterate_phdr(&inspectGameImage, &gImage);
    if (!gImage.found) {
        gStatus = "Waiting: libminecraftpe.so is not loaded yet.";
        return false;
    }
    gInstallAttempted.store(true, std::memory_order_release);
    if (!gImage.buildIdMatches) {
        gStatus = "Unavailable: this is not the verified Bedrock 1.26.70.03_RC2 ARM64 engine build.";
        gInstallAttempted.store(true, std::memory_order_release);
        return false;
    }
    if (!validateTargetImage(gImage)) {
        gStatus = "Unavailable: the Player-camera vtable or render signature did not match.";
        gInstallAttempted.store(true, std::memory_order_release);
        return false;
    }

    void *target = reinterpret_cast<void *>(gImage.base + kPlayerCameraRender);
    gCameraRenderHook = pl::memory::HookHandle(
        target, reinterpret_cast<void *>(&cameraRenderDetour),
        &gOriginalCameraRender);
    if (!gCameraRenderHook.installed() || !gOriginalCameraRender) {
        gCameraRenderHook.reset();
        gOriginalCameraRender = nullptr;
        gStatus = "Unavailable: the verified Player-camera render hook could not be installed.";
        gInstallAttempted.store(true, std::memory_order_release);
        return false;
    }

    gReady.store(true, std::memory_order_release);
    gInstallAttempted.store(true, std::memory_order_release);
    gStatus = "Ready: exact 1.26.70 Player-camera hook installed; conservative queue filter is active only while the saved toggle is ON.";
    return true;
}

void shutdown() noexcept {
    gEnabled.store(false, std::memory_order_release);
    gReady.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(gInstallMutex);
    gCameraRenderHook.reset();
    gOriginalCameraRender = nullptr;
    gImage = {};
    gInstallAttempted.store(false, std::memory_order_release);
    gStatus = "Experimental entity culling is OFF.";
}

bool ready() noexcept {
    return gReady.load(std::memory_order_acquire);
}

std::uint64_t culledDrawCalls() noexcept {
    return gCulledActors.load(std::memory_order_relaxed);
}

std::string status() {
    std::lock_guard<std::mutex> lock(gInstallMutex);
    return gStatus + " Culling: " +
           (gEnabled.load(std::memory_order_relaxed) ? "ON" : "OFF") +
           ". Culled actor draws: " +
           std::to_string(gCulledActors.load(std::memory_order_relaxed)) + ".";
}

} // namespace bedrock_sodium::entity_culling
