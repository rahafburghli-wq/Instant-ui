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
constexpr std::string_view kNetworkSystemSendSignature =
    "FF C3 04 D1 FD 7B 0E A9 FC 67 0F A9 F8 5F 10 A9 F6 57 11 A9 F4 4F 12 A9 FD 83 03 91 59 D0 3B D5 F7 83 00 91 F5 03 00 AA 28 17 40 F9 00 17 80 52";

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
using LoopbackSendToServerFn = void (*)(void*, Packet&);
using NetworkSystemSendFn = void (*)(void*, const void*, const Packet&, std::uint8_t);
using HandlerDispatcherFn = void (*)(void*, const void*, void*, std::shared_ptr<Packet>&);
using EglSwapBuffersFn = EGLBoolean (*)(EGLDisplay, EGLSurface);

std::atomic<InstantInventoryMod*> gMod{nullptr};
std::atomic<bool> gEnabled{false};
std::atomic<void*> gNetEventCallback{nullptr};
std::atomic<void*> gNetworkIdentifier{nullptr};
std::atomic<void*> gNetworkSystem{nullptr};
std::atomic<void*> gLoopbackPacketSender{nullptr};
std::atomic<std::uint8_t> gRecipientSubId{0};
std::atomic<int> gSendPath{0}; // 1 = local LoopbackPacketSender, 2 = remote NetworkSystem

std::atomic<PacketFactory> gPacketFactory{nullptr};
std::atomic<void*> gInteractPacketVtable{nullptr};
std::atomic<void*> gContainerClosePacketVtable{nullptr};

void* gOriginalSwapBuffers = nullptr;
void* gOriginalLoopbackSendToServer = nullptr;
void* gOriginalNetworkSystemSend = nullptr;
void* gOriginalStartGameHandler = nullptr;
void* gOriginalContainerOpenHandler = nullptr;
void* gOriginalContainerCloseHandler = nullptr;

std::mutex gInventoryStateMutex;
bool gLocalInventoryOpen = false;
bool gOpenRequestPending = false;
int gServerContainerId = kNoContainer;
int gServerContainerType = static_cast<std::int8_t>(kInventoryContainerType);

// Prepare the local open event when the world starts so opening the inventory
// on a tap does not need to allocate or initialize a packet.
std::mutex gPreparedOpenPacketMutex;
std::shared_ptr<Packet> gPreparedInventoryOpenPacket;
void* gPreparedInventoryOpenDispatcher = nullptr;

template <typename T>
T functionFrom(void* address) {
    return reinterpret_cast<T>(address);
}

int fastPacketId(const void* packet) {
    if (!packet) return -1;
    const void* vtable = *reinterpret_cast<void* const*>(packet);
    if (vtable == gInteractPacketVtable.load(std::memory_order_relaxed)) return kInteractPacketId;
    if (vtable == gContainerClosePacketVtable.load(std::memory_order_relaxed)) return kContainerClosePacketId;
    return -1;
}

void* packetDispatcher(const std::shared_ptr<Packet>& packet) {
    if (!packet) return nullptr;
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(packet.get());
    // Packet::mHandler follows the 16-byte aligned receive timepoint at offset 24.
    return *reinterpret_cast<void* const*>(bytes + 32);
}

void initializeLocalInventoryOpenPacket(const std::shared_ptr<Packet>& packet) {
    if (!packet) return;
    auto* bytes = reinterpret_cast<std::uint8_t*>(packet.get());

    // ContainerOpenPacket payload: ContainerID, ContainerType, BlockPos, ActorUniqueID.
    bytes[48] = kInventoryContainerId;
    bytes[49] = kInventoryContainerType;
    std::memset(bytes + 52, 0, 12);
    const std::int64_t invalidEntityId = -1;
    std::memcpy(bytes + 64, &invalidEntityId, sizeof(invalidEntityId));
}

void prepareLocalInventoryOpenPacket() {
    const auto factory = gPacketFactory.load(std::memory_order_acquire);
    if (!factory) return;

    auto packet = factory(kContainerOpenPacketId);
    if (!packet) return;
    initializeLocalInventoryOpenPacket(packet);

    void* dispatcher = packetDispatcher(packet);
    if (!dispatcher) return;

    std::lock_guard<std::mutex> lock(gPreparedOpenPacketMutex);
    gPreparedInventoryOpenPacket = std::move(packet);
    gPreparedInventoryOpenDispatcher = dispatcher;
}

void* dispatcherHandleFunction(void* dispatcher) {
    if (!dispatcher) return nullptr;
    auto** vtable = *reinterpret_cast<void***>(dispatcher);
    // IPacketHandlerDispatcher declares a virtual destructor followed by handle().
    return vtable ? vtable[2] : nullptr;
}

bool isInventoryContainer(const void* packet) {
    if (!packet) return false;
    const auto* bytes = static_cast<const std::uint8_t*>(packet);
    // Packet base size is 48 bytes; ContainerOpenPacket payload starts immediately after it.
    return bytes[48] == kInventoryContainerId &&
           bytes[49] == kInventoryContainerType;
}

bool sendServerContainerCloseLoopback(void* sender, int containerId, int containerType) {
    if (!sender || containerId == kNoContainer) return false;

    const auto factory = gPacketFactory.load(std::memory_order_acquire);
    const auto original = functionFrom<LoopbackSendToServerFn>(gOriginalLoopbackSendToServer);
    if (!factory || !original) return false;

    auto closePacket = factory(kContainerClosePacketId);
    if (!closePacket) return false;

    auto* bytes = reinterpret_cast<std::uint8_t*>(closePacket.get());
    bytes[48] = static_cast<std::uint8_t>(static_cast<std::int8_t>(containerId));
    bytes[49] = static_cast<std::uint8_t>(static_cast<std::int8_t>(containerType));
    bytes[50] = 0;
    original(sender, *closePacket);
    return true;
}

bool sendServerContainerCloseNetwork(
    void* networkSystem,
    const void* networkIdentifier,
    std::uint8_t recipientSubId,
    int containerId,
    int containerType
) {
    if (!networkSystem || !networkIdentifier || containerId == kNoContainer) return false;

    const auto factory = gPacketFactory.load(std::memory_order_acquire);
    const auto original = functionFrom<NetworkSystemSendFn>(gOriginalNetworkSystemSend);
    if (!factory || !original) return false;

    auto closePacket = factory(kContainerClosePacketId);
    if (!closePacket) return false;

    auto* bytes = reinterpret_cast<std::uint8_t*>(closePacket.get());
    bytes[48] = static_cast<std::uint8_t>(static_cast<std::int8_t>(containerId));
    bytes[49] = static_cast<std::uint8_t>(static_cast<std::int8_t>(containerType));
    bytes[50] = 0;

    // Send through the same NetworkSystem connection the player is currently using.
    original(networkSystem, networkIdentifier, *closePacket, recipientSubId);
    return true;
}

bool openLocalInventory() {
    const auto callback = gNetEventCallback.load(std::memory_order_acquire);
    const auto networkIdentifier = gNetworkIdentifier.load(std::memory_order_acquire);
    const auto originalOpen = functionFrom<HandlerDispatcherFn>(gOriginalContainerOpenHandler);
    if (!callback || !networkIdentifier || !originalOpen) return false;

    std::shared_ptr<Packet> openPacket;
    void* dispatcher = nullptr;
    {
        std::lock_guard<std::mutex> lock(gPreparedOpenPacketMutex);
        openPacket = gPreparedInventoryOpenPacket;
        dispatcher = gPreparedInventoryOpenDispatcher;
    }

    // Fallback keeps vanilla-compatible behavior if StartGame has not yet prepared
    // the packet for this connection.
    if (!openPacket) {
        const auto factory = gPacketFactory.load(std::memory_order_acquire);
        if (!factory) return false;
        openPacket = factory(kContainerOpenPacketId);
        if (!openPacket) return false;
        dispatcher = packetDispatcher(openPacket);
    }

    if (!dispatcher) return false;
    initializeLocalInventoryOpenPacket(openPacket);

    // Dispatch locally before the network send. The screen can enter the next UI
    // frame immediately; the regular InteractPacket still goes to the server.
    originalOpen(dispatcher, networkIdentifier, callback, openPacket);
    return true;
}

void loopbackSendToServerDetour(void* sender, Packet& packet) {
    const auto original = functionFrom<LoopbackSendToServerFn>(gOriginalLoopbackSendToServer);
    if (!original) return;

    if (!gEnabled.load(std::memory_order_acquire)) {
        original(sender, packet);
        return;
    }

    gLoopbackPacketSender.store(sender, std::memory_order_release);
    const int id = fastPacketId(&packet);
    if (id != kInteractPacketId && id != kContainerClosePacketId) {
        original(sender, packet);
        return;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&packet);

    if (id == kInteractPacketId && bytes[48] == kOpenInventoryAction) {
        bool alreadyOpen = false;
        {
            std::lock_guard<std::mutex> lock(gInventoryStateMutex);
            alreadyOpen = gLocalInventoryOpen;
        }

        if (!alreadyOpen && openLocalInventory()) {
            gSendPath.store(1, std::memory_order_release);
            std::lock_guard<std::mutex> lock(gInventoryStateMutex);
            gLocalInventoryOpen = true;
            gOpenRequestPending = true;
            gServerContainerId = kNoContainer;
            gServerContainerType = static_cast<std::int8_t>(kInventoryContainerType);
        }

        original(sender, packet);
        return;
    }

    if (id == kContainerClosePacketId &&
        bytes[48] == kInventoryContainerId &&
        bytes[49] == kInventoryContainerType) {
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
            if (serverId != kNoContainer &&
                !sendServerContainerCloseLoopback(sender, serverId, serverType)) {
                original(sender, packet);
            }
            return;
        }
    }

    original(sender, packet);
}

void networkSystemSendDetour(
    void* networkSystem,
    const void* networkIdentifier,
    const Packet& packet,
    std::uint8_t recipientSubId
) {
    const auto original = functionFrom<NetworkSystemSendFn>(gOriginalNetworkSystemSend);
    if (!original) return;

    if (!gEnabled.load(std::memory_order_acquire)) {
        original(networkSystem, networkIdentifier, packet, recipientSubId);
        return;
    }

    const int id = fastPacketId(&packet);
    if (id != kInteractPacketId && id != kContainerClosePacketId) {
        original(networkSystem, networkIdentifier, packet, recipientSubId);
        return;
    }
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&packet);

    if (id == kInteractPacketId && bytes[48] == kOpenInventoryAction) {
        bool alreadyOpen = false;
        {
            std::lock_guard<std::mutex> lock(gInventoryStateMutex);
            alreadyOpen = gLocalInventoryOpen;
        }

        if (!alreadyOpen) {
            gNetworkIdentifier.store(const_cast<void*>(networkIdentifier), std::memory_order_release);
            if (openLocalInventory()) {
                gNetworkSystem.store(networkSystem, std::memory_order_release);
                gRecipientSubId.store(recipientSubId, std::memory_order_release);
                gSendPath.store(2, std::memory_order_release);
                std::lock_guard<std::mutex> lock(gInventoryStateMutex);
                gLocalInventoryOpen = true;
                gOpenRequestPending = true;
                gServerContainerId = kNoContainer;
                gServerContainerType = static_cast<std::int8_t>(kInventoryContainerType);
            }
        }

        // Keep the normal server request; the server remains authoritative for inventory slots.
        original(networkSystem, networkIdentifier, packet, recipientSubId);
        return;
    }

    if (id == kContainerClosePacketId &&
        networkSystem == gNetworkSystem.load(std::memory_order_acquire) &&
        bytes[48] == kInventoryContainerId &&
        bytes[49] == kInventoryContainerType) {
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
            if (serverId != kNoContainer &&
                !sendServerContainerCloseNetwork(
                    networkSystem, networkIdentifier, recipientSubId, serverId, serverType)) {
                original(networkSystem, networkIdentifier, packet, recipientSubId);
            }
            return;
        }
    }

    original(networkSystem, networkIdentifier, packet, recipientSubId);
}

void startGameDispatcherDetour(void* dispatcher, const void* source,
                               void* callback, std::shared_ptr<Packet>& packet) {
    if (gEnabled.load(std::memory_order_acquire)) {
        gNetEventCallback.store(callback, std::memory_order_release);
        gNetworkIdentifier.store(const_cast<void*>(source), std::memory_order_release);
        gNetworkSystem.store(nullptr, std::memory_order_release);
        gRecipientSubId.store(0, std::memory_order_release);
        gSendPath.store(0, std::memory_order_release);

        {
            std::lock_guard<std::mutex> lock(gInventoryStateMutex);
            gLocalInventoryOpen = false;
            gOpenRequestPending = false;
            gServerContainerId = kNoContainer;
            gServerContainerType = static_cast<std::int8_t>(kInventoryContainerType);
        }
        {
            std::lock_guard<std::mutex> lock(gPreparedOpenPacketMutex);
            gPreparedInventoryOpenPacket.reset();
            gPreparedInventoryOpenDispatcher = nullptr;
        }
    }

    const auto original = functionFrom<HandlerDispatcherFn>(gOriginalStartGameHandler);
    if (original) original(dispatcher, source, callback, packet);

    // Build the synthetic open event after StartGame has initialized the local
    // connection. This removes packet construction from the player's tap.
    if (gEnabled.load(std::memory_order_acquire)) {
        prepareLocalInventoryOpenPacket();
    }
}

void containerOpenDispatcherDetour(void* dispatcher, const void* source,
                                   void* callback, std::shared_ptr<Packet>& packet) {
    const auto original = functionFrom<HandlerDispatcherFn>(gOriginalContainerOpenHandler);
    if (!original) return;

    if (!gEnabled.load(std::memory_order_acquire) ||
        !packet || !isInventoryContainer(packet.get())) {
        original(dispatcher, source, callback, packet);
        return;
    }

    gNetEventCallback.store(callback, std::memory_order_release);
    gNetworkIdentifier.store(const_cast<void*>(source), std::memory_order_release);

    const auto* bytes = reinterpret_cast<const std::uint8_t*>(packet.get());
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
        const int sendPath = gSendPath.load(std::memory_order_acquire);
        if (sendPath == 1) {
            void* sender = gLoopbackPacketSender.load(std::memory_order_acquire);
            if (sendServerContainerCloseLoopback(sender, containerId, containerType)) return;
        } else if (sendPath == 2) {
            void* networkSystem = gNetworkSystem.load(std::memory_order_acquire);
            const auto recipientSubId = gRecipientSubId.load(std::memory_order_acquire);
            if (sendServerContainerCloseNetwork(
                    networkSystem, source, recipientSubId, containerId, containerType)) return;
        }

        // If a remote close cannot be sent, preserve vanilla handling rather than desync.
        original(dispatcher, source, callback, packet);
        return;
    }

    original(dispatcher, source, callback, packet);
}

void containerCloseDispatcherDetour(void* dispatcher, const void* source,
                                    void* callback, std::shared_ptr<Packet>& packet) {
    const auto original = functionFrom<HandlerDispatcherFn>(gOriginalContainerCloseHandler);
    if (!original) return;

    if (gEnabled.load(std::memory_order_acquire) && packet) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(packet.get());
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

    original(dispatcher, source, callback, packet);
}

EGLBoolean swapBuffersDetour(EGLDisplay display, EGLSurface surface) {
    auto* mod = gMod.load(std::memory_order_acquire);
    const bool hooksReady = mod && mod->onSwapBuffers();

    const auto original = functionFrom<EglSwapBuffersFn>(gOriginalSwapBuffers);
    const EGLBoolean result = original ? original(display, surface) : EGL_FALSE;

    // Release the temporary EGL watcher after the original call has returned.
    // Once game hooks are ready, this detour must not run on every frame.
    if (hooksReady && mod) mod->releaseEglWatcher();
    return result;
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
        "Instant Inventory 0.1.4 loaded for ARM64 / Minecraft Bedrock 1.26.66");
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
    gNetworkSystem.store(nullptr, std::memory_order_release);
    gLoopbackPacketSender.store(nullptr, std::memory_order_release);
    gRecipientSubId.store(0, std::memory_order_release);
    gSendPath.store(0, std::memory_order_release);
    gPacketFactory.store(nullptr, std::memory_order_release);
    gInteractPacketVtable.store(nullptr, std::memory_order_release);
    gContainerClosePacketVtable.store(nullptr, std::memory_order_release);
    gOriginalLoopbackSendToServer = nullptr;
    gOriginalNetworkSystemSend = nullptr;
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
    {
        std::lock_guard<std::mutex> lock(gPreparedOpenPacketMutex);
        gPreparedInventoryOpenPacket.reset();
        gPreparedInventoryOpenDispatcher = nullptr;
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

    const auto factoryAddress = pl::memory::resolveSignature(
        kFactorySignature, kGameLibraryName);
    if (!factoryAddress) {
        mSelf.getLogger().error("MinecraftPackets::createPacket signature not found");
        return false;
    }

    const auto factory = reinterpret_cast<PacketFactory>(factoryAddress);
    gPacketFactory.store(factory, std::memory_order_release);

    // Ask Bedrock's own factory for each packet type. Their mHandler fields
    // contain the exact dispatcher instances selected by the game build.
    auto startGamePacket = factory(11);
    auto containerOpenPacket = factory(kContainerOpenPacketId);
    auto containerClosePacket = factory(kContainerClosePacketId);
    auto interactPacket = factory(kInteractPacketId);

    void* startGameDispatcher = packetDispatcher(startGamePacket);
    void* containerOpenDispatcher = packetDispatcher(containerOpenPacket);
    void* containerCloseDispatcher = packetDispatcher(containerClosePacket);

    void* startGameFunction = dispatcherHandleFunction(startGameDispatcher);
    void* containerOpenFunction = dispatcherHandleFunction(containerOpenDispatcher);
    void* containerCloseFunction = dispatcherHandleFunction(containerCloseDispatcher);
    void* interactPacketVtable = interactPacket ? *reinterpret_cast<void* const*>(interactPacket.get()) : nullptr;
    void* containerClosePacketVtable = containerClosePacket ? *reinterpret_cast<void* const*>(containerClosePacket.get()) : nullptr;

    // This exact 1.26.66 signature resolves NetworkSystem::send(NetworkIdentifier const&,
    // Packet const&, SubClientId). Unlike LoopbackPacketSender, it is used for remote servers.
    const auto networkSystemSendAddress = pl::memory::resolveSignature(
        kNetworkSystemSendSignature, kGameLibraryName);
    const auto loopbackSendToServerAddress = pl::memory::resolveVtableFunction(
        "20LoopbackPacketSender", 5, kGameLibraryName);

    if (!startGameFunction || !containerOpenFunction || !containerCloseFunction ||
        !interactPacketVtable || !containerClosePacketVtable ||
        !networkSystemSendAddress || !loopbackSendToServerAddress) {
        mSelf.getLogger().error(
            "Hook resolution failed (start={}, open={}, close={}, NetworkSystem::send={}, Loopback::sendToServer={})",
            startGameFunction != nullptr, containerOpenFunction != nullptr,
            containerCloseFunction != nullptr, networkSystemSendAddress != 0,
            loopbackSendToServerAddress != 0);
        gPacketFactory.store(nullptr, std::memory_order_release);
        return false;
    }

    gInteractPacketVtable.store(interactPacketVtable, std::memory_order_release);
    gContainerClosePacketVtable.store(containerClosePacketVtable, std::memory_order_release);
    mLoopbackSendToServerHook = pl::memory::HookHandle(
        reinterpret_cast<void*>(loopbackSendToServerAddress),
        reinterpret_cast<void*>(&loopbackSendToServerDetour),
        &gOriginalLoopbackSendToServer);
    mNetworkSystemSendHook = pl::memory::HookHandle(
        reinterpret_cast<void*>(networkSystemSendAddress),
        reinterpret_cast<void*>(&networkSystemSendDetour),
        &gOriginalNetworkSystemSend);
    mStartGameHandlerHook = pl::memory::HookHandle(
        startGameFunction, reinterpret_cast<void*>(&startGameDispatcherDetour),
        &gOriginalStartGameHandler);
    mContainerOpenHandlerHook = pl::memory::HookHandle(
        containerOpenFunction, reinterpret_cast<void*>(&containerOpenDispatcherDetour),
        &gOriginalContainerOpenHandler);
    mContainerCloseHandlerHook = pl::memory::HookHandle(
        containerCloseFunction, reinterpret_cast<void*>(&containerCloseDispatcherDetour),
        &gOriginalContainerCloseHandler);

    const bool ready = mLoopbackSendToServerHook.installed() &&
        mNetworkSystemSendHook.installed() &&
        mStartGameHandlerHook.installed() &&
        mContainerOpenHandlerHook.installed() &&
        mContainerCloseHandlerHook.installed() &&
        gOriginalLoopbackSendToServer && gOriginalNetworkSystemSend && gOriginalStartGameHandler &&
        gOriginalContainerOpenHandler && gOriginalContainerCloseHandler;

    if (!ready) {
        removeGameHooks();
        // Keep the failed-attempt state set: the delayed EGL watcher must not
        // rescan all of libminecraftpe.so on every frame after a hook failure.
        mResolutionAttempted.store(true, std::memory_order_release);
        gPacketFactory.store(nullptr, std::memory_order_release);
        gInteractPacketVtable.store(nullptr, std::memory_order_release);
        gContainerClosePacketVtable.store(nullptr, std::memory_order_release);
        mSelf.getLogger().error(
            "One or more Instant Inventory detours failed to install; feature disabled");
        return false;
    }

    mGameHooksInstalled.store(true, std::memory_order_release);
    mSelf.getLogger().info(
        "Instant Inventory hooks installed for local Loopback and remote NetworkSystem paths");
    return true;
}

bool InstantInventoryMod::onSwapBuffers() {
    if (!gEnabled.load(std::memory_order_acquire)) return true;
    if (tryInstallGameHooks()) return true;

    // If the game library is present but its signatures/hooks are incompatible,
    // disable this feature and detach the watcher instead of retrying the scan
    // on every rendered frame. Vanilla behavior remains untouched.
    if (mResolutionAttempted.load(std::memory_order_acquire)) {
        gEnabled.store(false, std::memory_order_release);
        return true;
    }
    return false;
}

void InstantInventoryMod::releaseEglWatcher() {
    // The original eglSwapBuffers call has already returned when this runs.
    mSwapBuffersHook.reset();
    if (mEglLibrary) {
        dlclose(mEglLibrary);
        mEglLibrary = nullptr;
    }
}

void InstantInventoryMod::removeGameHooks() {
    mContainerCloseHandlerHook.reset();
    mContainerOpenHandlerHook.reset();
    mStartGameHandlerHook.reset();
    mNetworkSystemSendHook.reset();
    mLoopbackSendToServerHook.reset();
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
