#include "InstantInventory.h"

#include <EGL/egl.h>

#include <pl/memory/Signature.hpp>
#include <pl/memory/Vtable.hpp>

#include <cstddef>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <string_view>

namespace instant_inventory {
namespace {

constexpr char kGameLibraryName[] = "libminecraftpe.so";
constexpr std::string_view kFactorySignature =
    "? ? ? 71 ? ? ? 54 E9 03 00 2A ? ? ? ? ? ? ? 91 ? ? ? ? ? ? ? 78 6B 09 0C 8B";

constexpr int kInteractPacketId = 33;
constexpr int kContainerOpenPacketId = 46;
constexpr int kContainerClosePacketId = 47;
constexpr std::uint8_t kOpenInventoryAction = 6;
constexpr std::uint8_t kInventoryContainerId = 0;
constexpr std::uint8_t kInventoryContainerType = 0xFF;
constexpr int kNoContainer = -128;

// The game's Packet object begins with its vptr, followed by its fields.
// Packet::getId() is the third vtable entry after the two Itanium destructor slots.
struct Packet;
using PacketFactory = std::shared_ptr<Packet> (*)(int);
using PacketGetIdFn = int (*)(const void*);
using SendToServerFn = void (*)(void*, Packet&);
using HandlerFn = void (*)(void*, const void*, const void*);
using EglSwapBuffersFn = EGLBoolean (*)(EGLDisplay, EGLSurface);

std::atomic<InstantInventoryMod*> gMod{nullptr};
std::atomic<bool> gEnabled{false};
std::atomic<void*> gNetEventCallback{nullptr};
std::atomic<void*> gNetworkIdentifier{nullptr};
std::atomic<void*> gPacketSender{nullptr};
std::atomic<PacketFactory> gPacketFactory{nullptr};

void* gOriginalSwapBuffers = nullptr;
void* gOriginalSendToServer = nullptr;
void* gOriginalStartGameHandler = nullptr;
void* gOriginalContainerOpenHandler = nullptr;
void* gOriginalContainerCloseHandler = nullptr;

std::mutex gInventoryStateMutex;
bool gLocalInventoryOpen = false;
bool gOpenRequestPending = false;
int gServerContainerId = kNoContainer;
int gServerContainerType = static_cast<std::int8_t>(kInventoryContainerType);

template <typename T>
T functionFrom(void* address) {
    return reinterpret_cast<T>(address);
}

int packetId(const void* packet) {
    if (!packet) return -1;
    auto** vtable = *reinterpret_cast<void***>(const_cast<void*>(packet));
    if (!vtable || !vtable[2]) return -1;
    const auto getId = functionFrom<PacketGetIdFn>(vtable[2]);
    return getId(packet);
}

bool isInventoryContainer(const void* packet) {
    if (!packet) return false;
    const auto* bytes = static_cast<const std::uint8_t*>(packet);
    // Packet base size is 48 bytes; ContainerOpenPacket payload starts immediately after it.
    return bytes[48] == kInventoryContainerId &&
           bytes[49] == kInventoryContainerType;
}

bool sendServerContainerClose(void* sender, int containerId, int containerType) {
    if (!sender || containerId == kNoContainer) return false;

    const auto factory = gPacketFactory.load(std::memory_order_acquire);
    const auto original = functionFrom<SendToServerFn>(gOriginalSendToServer);
    if (!factory || !original) return false;

    auto closePacket = factory(kContainerClosePacketId);
    if (!closePacket) return false;

    auto* bytes = reinterpret_cast<std::uint8_t*>(closePacket.get());
    // ContainerClosePacket payload: id, type, serverInitiatedClose.
    bytes[48] = static_cast<std::uint8_t>(static_cast<std::int8_t>(containerId));
    bytes[49] = static_cast<std::uint8_t>(static_cast<std::int8_t>(containerType));
    bytes[50] = 0;

    // Call the saved original directly, avoiding the send hook.
    original(sender, *closePacket);
    return true;
}

bool openLocalInventory() {
    const auto factory = gPacketFactory.load(std::memory_order_acquire);
    const auto callback = gNetEventCallback.load(std::memory_order_acquire);
    const auto networkIdentifier = gNetworkIdentifier.load(std::memory_order_acquire);
    const auto originalOpen = functionFrom<HandlerFn>(gOriginalContainerOpenHandler);

    if (!factory || !callback || !networkIdentifier || !originalOpen) return false;

    auto openPacket = factory(kContainerOpenPacketId);
    if (!openPacket) return false;

    auto* bytes = reinterpret_cast<std::uint8_t*>(openPacket.get());

    // ContainerOpenPacket payload: ContainerID, ContainerType, BlockPos, ActorUniqueID.
    bytes[48] = kInventoryContainerId;
    bytes[49] = kInventoryContainerType;
    std::memset(bytes + 52, 0, 12);
    const std::int64_t invalidEntityId = -1;
    std::memcpy(bytes + 64, &invalidEntityId, sizeof(invalidEntityId));

    // Invoke the game's real LegacyClientNetworkHandler inventory-open path locally.
    // The original method is used so the incoming-server-packet detour is bypassed.
    originalOpen(callback, networkIdentifier, openPacket.get());
    return true;
}

void sendToServerDetour(void* sender, Packet& packet) {
    const auto original = functionFrom<SendToServerFn>(gOriginalSendToServer);
    if (!original) return;

    if (!gEnabled.load(std::memory_order_acquire)) {
        original(sender, packet);
        return;
    }

    gPacketSender.store(sender, std::memory_order_release);
    const int id = packetId(&packet);
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&packet);

    if (id == kInteractPacketId && bytes[48] == kOpenInventoryAction) {
        bool alreadyOpen = false;
        {
            std::lock_guard<std::mutex> lock(gInventoryStateMutex);
            alreadyOpen = gLocalInventoryOpen;
        }

        if (!alreadyOpen && openLocalInventory()) {
            std::lock_guard<std::mutex> lock(gInventoryStateMutex);
            gLocalInventoryOpen = true;
            gOpenRequestPending = true;
            gServerContainerId = kNoContainer;
            gServerContainerType = static_cast<std::int8_t>(kInventoryContainerType);
        }

        // Always send the normal request; the server remains authoritative for the session.
        original(sender, packet);
        return;
    }

    if (id == kContainerClosePacketId && bytes[48] == kInventoryContainerId) {
        bool consumeLocalClose = false;
        int serverId = kNoContainer;
        int serverType = static_cast<std::int8_t>(kInventoryContainerType);
        {
            std::lock_guard<std::mutex> lock(gInventoryStateMutex);
            if (gLocalInventoryOpen || gOpenRequestPending) {
                consumeLocalClose = true;
                gLocalInventoryOpen = false;
                serverId = gServerContainerId;
                serverType = gServerContainerType;
                if (serverId != kNoContainer) {
                    gServerContainerId = kNoContainer;
                    gOpenRequestPending = false;
                }
            }
        }

        if (consumeLocalClose) {
            // If the server's open reply has already arrived, close that exact session.
            // If it has not arrived yet, the open-handler detour closes it when it does.
            if (serverId != kNoContainer &&
                !sendServerContainerClose(sender, serverId, serverType)) {
                original(sender, packet);
            }
            return;
        }
    }

    original(sender, packet);
}

void startGameHandlerDetour(void* self, const void* source, const void* packet) {
    if (gEnabled.load(std::memory_order_acquire)) {
        gNetEventCallback.store(self, std::memory_order_release);
        gNetworkIdentifier.store(const_cast<void*>(source), std::memory_order_release);

        std::lock_guard<std::mutex> lock(gInventoryStateMutex);
        gLocalInventoryOpen = false;
        gOpenRequestPending = false;
        gServerContainerId = kNoContainer;
        gServerContainerType = static_cast<std::int8_t>(kInventoryContainerType);
    }

    const auto original = functionFrom<HandlerFn>(gOriginalStartGameHandler);
    if (original) original(self, source, packet);
}

void containerOpenHandlerDetour(void* self, const void* source, const void* packet) {
    const auto original = functionFrom<HandlerFn>(gOriginalContainerOpenHandler);
    if (!original) return;

    if (!gEnabled.load(std::memory_order_acquire) || !isInventoryContainer(packet)) {
        original(self, source, packet);
        return;
    }

    gNetEventCallback.store(self, std::memory_order_release);
    gNetworkIdentifier.store(const_cast<void*>(source), std::memory_order_release);

    const auto* bytes = static_cast<const std::uint8_t*>(packet);
    const int containerId = static_cast<std::int8_t>(bytes[48]);
    const int containerType = static_cast<std::int8_t>(bytes[49]);

    bool suppressServerOpen = false;
    bool closeLateServerOpen = false;
    {
        std::lock_guard<std::mutex> lock(gInventoryStateMutex);
        if (gOpenRequestPending && gLocalInventoryOpen) {
            gServerContainerId = containerId;
            gServerContainerType = containerType;
            gOpenRequestPending = false;
            suppressServerOpen = true;
        } else if (gOpenRequestPending && !gLocalInventoryOpen) {
            gOpenRequestPending = false;
            closeLateServerOpen = true;
            suppressServerOpen = true;
        }
    }

    if (suppressServerOpen) {
        if (!closeLateServerOpen) {
            // The local screen is already open. Ignore the duplicate server open event.
            return;
        }

        // The player closed locally before the server replied. Close the remote session,
        // instead of allowing a delayed reply to reopen the screen.
        void* sender = gPacketSender.load(std::memory_order_acquire);
        if (sendServerContainerClose(sender, containerId, containerType)) return;

        // If a remote close cannot be sent, preserve vanilla handling rather than desync.
        original(self, source, packet);
        return;
    }

    original(self, source, packet);
}

void containerCloseHandlerDetour(void* self, const void* source, const void* packet) {
    const auto original = functionFrom<HandlerFn>(gOriginalContainerCloseHandler);
    if (!original) return;

    if (gEnabled.load(std::memory_order_acquire) && packet) {
        const auto* bytes = static_cast<const std::uint8_t*>(packet);
        const int containerId = static_cast<std::int8_t>(bytes[48]);
        const int containerType = static_cast<std::int8_t>(bytes[49]);

        if (containerId == kInventoryContainerId &&
            containerType == static_cast<std::int8_t>(kInventoryContainerType)) {
            std::lock_guard<std::mutex> lock(gInventoryStateMutex);
            gServerContainerId = kNoContainer;
            gOpenRequestPending = false;
            gLocalInventoryOpen = false;
        }
    }

    original(self, source, packet);
}

EGLBoolean swapBuffersDetour(EGLDisplay display, EGLSurface surface) {
    if (auto* mod = gMod.load(std::memory_order_acquire)) {
        mod->onSwapBuffers();
    }

    const auto original = functionFrom<EglSwapBuffersFn>(gOriginalSwapBuffers);
    return original ? original(display, surface) : EGL_FALSE;
}

} // namespace

InstantInventoryMod& InstantInventoryMod::instance() {
    static InstantInventoryMod mod;
    return mod;
}

InstantInventoryMod::InstantInventoryMod()
    : mSelf(*ll::mod::NativeMod::current()) {}

bool InstantInventoryMod::load() {
    mSelf.getLogger().info(
        "Instant Inventory 0.1.0 loaded for ARM64 / Minecraft Bedrock 1.26.66");
    return true;
}

bool InstantInventoryMod::enable() {
    gMod.store(this, std::memory_order_release);
    gEnabled.store(true, std::memory_order_release);

    if (tryInstallGameHooks()) return true;

    if (!mResolutionAttempted.load(std::memory_order_acquire) && installEglWatcher()) {
        mSelf.getLogger().info(
            "Minecraft library not mapped yet; waiting for the first EGL frame to install inventory hooks");
        return true;
    }

    gEnabled.store(false, std::memory_order_release);
    gMod.store(nullptr, std::memory_order_release);
    mSelf.getLogger().error(
        "Instant Inventory could not install its ARM64 1.26.66 hooks. Vanilla inventory behavior is left unchanged.");
    return false;
}

bool InstantInventoryMod::disable() {
    gEnabled.store(false, std::memory_order_release);
    removeGameHooks();
    mSwapBuffersHook.reset();

    gNetEventCallback.store(nullptr, std::memory_order_release);
    gNetworkIdentifier.store(nullptr, std::memory_order_release);
    gPacketSender.store(nullptr, std::memory_order_release);
    gPacketFactory.store(nullptr, std::memory_order_release);
    gOriginalSendToServer = nullptr;
    gOriginalStartGameHandler = nullptr;
    gOriginalContainerOpenHandler = nullptr;
    gOriginalContainerCloseHandler = nullptr;
    gOriginalSwapBuffers = nullptr;

    {
        std::lock_guard<std::mutex> lock(gInventoryStateMutex);
        gLocalInventoryOpen = false;
        gOpenRequestPending = false;
        gServerContainerId = kNoContainer;
    }

    gMod.store(nullptr, std::memory_order_release);
    return true;
}

bool InstantInventoryMod::unload() {
    disable();
    closeLibraries();
    mSelf.getLogger().info("Instant Inventory unloaded");
    return true;
}

bool InstantInventoryMod::installEglWatcher() {
    if (!mEglLibrary) {
        mEglLibrary = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
    }
    void* target = mEglLibrary ? dlsym(mEglLibrary, "eglSwapBuffers") : nullptr;
    if (!target) {
        target = dlsym(RTLD_DEFAULT, "eglSwapBuffers");
    }
    if (!target) {
        mSelf.getLogger().error("Could not resolve eglSwapBuffers for the delayed library-load check");
        return false;
    }

    mSwapBuffersHook = pl::memory::HookHandle(
        target, reinterpret_cast<void*>(&swapBuffersDetour), &gOriginalSwapBuffers);
    if (!mSwapBuffersHook.installed()) {
        mSelf.getLogger().error("Could not hook eglSwapBuffers");
        return false;
    }
    return true;
}

bool InstantInventoryMod::tryInstallGameHooks() {
    if (mGameHooksInstalled.load(std::memory_order_acquire)) return true;

    if (!mGameLibrary) {
        mGameLibrary = dlopen(kGameLibraryName, RTLD_NOW | RTLD_NOLOAD);
    }
    if (!mGameLibrary) return false;

    if (mResolutionAttempted.exchange(true, std::memory_order_acq_rel)) return false;

    const auto resolveVtable = [](std::string_view typeName, std::size_t slot) -> void* {
        const auto address = pl::memory::resolveVtableFunction(
            typeName, slot, kGameLibraryName);
        return reinterpret_cast<void*>(address);
    };

    // Slot numbers follow the current client NetEventCallback virtual declaration order:
    // StartGame=38, ContainerOpen=80, ContainerClose=81. Its virtual destructor is
    // declared after onPlayerReady, so it contributes one extra vtable entry here.
    void* sendToServer = resolveVtable("20LoopbackPacketSender", 5);
    void* startGameHandler = resolveVtable("26LegacyClientNetworkHandler", 38);
    void* containerOpenHandler = resolveVtable("26LegacyClientNetworkHandler", 80);
    void* containerCloseHandler = resolveVtable("26LegacyClientNetworkHandler", 81);
    const auto factoryAddress = pl::memory::resolveSignature(
        kFactorySignature, kGameLibraryName);

    if (!sendToServer || !startGameHandler || !containerOpenHandler ||
        !containerCloseHandler || !factoryAddress) {
        mSelf.getLogger().error(
            "Hook resolution failed (send={}, start={}, open={}, close={}, factory={})",
            sendToServer != nullptr, startGameHandler != nullptr,
            containerOpenHandler != nullptr, containerCloseHandler != nullptr,
            factoryAddress != 0);
        return false;
    }

    gPacketFactory.store(
        reinterpret_cast<PacketFactory>(factoryAddress), std::memory_order_release);

    mSendToServerHook = pl::memory::HookHandle(
        sendToServer, reinterpret_cast<void*>(&sendToServerDetour),
        &gOriginalSendToServer);
    mStartGameHandlerHook = pl::memory::HookHandle(
        startGameHandler, reinterpret_cast<void*>(&startGameHandlerDetour),
        &gOriginalStartGameHandler);
    mContainerOpenHandlerHook = pl::memory::HookHandle(
        containerOpenHandler, reinterpret_cast<void*>(&containerOpenHandlerDetour),
        &gOriginalContainerOpenHandler);
    mContainerCloseHandlerHook = pl::memory::HookHandle(
        containerCloseHandler, reinterpret_cast<void*>(&containerCloseHandlerDetour),
        &gOriginalContainerCloseHandler);

    const bool ready = mSendToServerHook.installed() &&
        mStartGameHandlerHook.installed() &&
        mContainerOpenHandlerHook.installed() &&
        mContainerCloseHandlerHook.installed() &&
        gOriginalSendToServer && gOriginalStartGameHandler &&
        gOriginalContainerOpenHandler && gOriginalContainerCloseHandler;

    if (!ready) {
        removeGameHooks();
        gPacketFactory.store(nullptr, std::memory_order_release);
        mSelf.getLogger().error("One or more Instant Inventory detours failed to install; feature disabled");
        return false;
    }

    mGameHooksInstalled.store(true, std::memory_order_release);
    mSelf.getLogger().info(
        "Instant Inventory hooks installed: local open handler, server-session sync, and packet interception");
    return true;
}

void InstantInventoryMod::onSwapBuffers() {
    if (!gEnabled.load(std::memory_order_acquire)) return;
    if (tryInstallGameHooks()) {
        // Keep the EGL watcher installed until unload; subsequent calls are a cheap atomic check.
    }
}

void InstantInventoryMod::removeGameHooks() {
    mContainerCloseHandlerHook.reset();
    mContainerOpenHandlerHook.reset();
    mStartGameHandlerHook.reset();
    mSendToServerHook.reset();
    mGameHooksInstalled.store(false, std::memory_order_release);
    mResolutionAttempted.store(false, std::memory_order_release);
}

void InstantInventoryMod::closeLibraries() {
    if (mGameLibrary) {
        dlclose(mGameLibrary);
        mGameLibrary = nullptr;
    }
    if (mEglLibrary) {
        dlclose(mEglLibrary);
        mEglLibrary = nullptr;
    }
}

} // namespace instant_inventory
