#pragma once

#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>

#include <atomic>

namespace instant_inventory {

class InstantInventoryMod {
public:
    static InstantInventoryMod& instance();

    InstantInventoryMod();
    InstantInventoryMod(const InstantInventoryMod&) = delete;
    InstantInventoryMod& operator=(const InstantInventoryMod&) = delete;

    bool load();
    bool enable();
    bool disable();
    bool unload();

    bool onSwapBuffers();
    void releaseEglWatcher();

private:
    bool installEglWatcher();
    bool tryInstallGameHooks();
    void removeGameHooks();
    void closeLibraries();

    ll::mod::NativeMod& mSelf;
    void* mEglLibrary{};
    void* mGameLibrary{};

    pl::memory::HookHandle mSwapBuffersHook;
    pl::memory::HookHandle mLoopbackSendToServerHook;
    pl::memory::HookHandle mNetworkSystemSendHook;
    pl::memory::HookHandle mStartGameHandlerHook;
    pl::memory::HookHandle mContainerOpenHandlerHook;
    pl::memory::HookHandle mContainerCloseHandlerHook;

    std::atomic<bool> mGameHooksInstalled{false};
    std::atomic<bool> mResolutionAttempted{false};
};

} // namespace instant_inventory
