#pragma once

#include <atomic>

#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>

namespace bedrock_sodium {

class BedrockSodiumMod {
public:
    static BedrockSodiumMod &instance();

    BedrockSodiumMod();
    BedrockSodiumMod(const BedrockSodiumMod &) = delete;
    BedrockSodiumMod &operator=(const BedrockSodiumMod &) = delete;

    bool load();
    bool enable();
    bool disable();
    bool unload();

    void onPresent();

private:
    bool installHooks();
    void removeHooks();
    void closeGraphicsLibraries();
    void refreshOverlay();

    ll::mod::NativeMod &mSelf;
    void *mEglLibrary{};
    void *mGlesLibrary{};
    void *mGlesFallbackLibrary{};
    void *mAndroidLibrary{};

    pl::memory::HookHandle mSwapBuffersHook;
    pl::memory::HookHandle mSwapIntervalHook;
    pl::memory::HookHandle mMakeCurrentHook;
    pl::memory::HookHandle mDestroyContextHook;
    pl::memory::HookHandle mUseProgramHook;
    pl::memory::HookHandle mDeleteProgramHook;
    pl::memory::HookHandle mLinkProgramHook;
    pl::memory::HookHandle mActiveTextureHook;
    pl::memory::HookHandle mBindTextureHook;
    pl::memory::HookHandle mDeleteTexturesHook;
    pl::memory::HookHandle mBindBufferHook;
    pl::memory::HookHandle mDeleteBuffersHook;
    pl::memory::HookHandle mBindVertexArrayHook;
    pl::memory::HookHandle mDeleteVertexArraysHook;
    pl::memory::HookHandle mBindFramebufferHook;
    pl::memory::HookHandle mDeleteFramebuffersHook;
    pl::memory::HookHandle mEnableHook;
    pl::memory::HookHandle mDisableHook;
    pl::memory::HookHandle mCreateWindowSurfaceHook;
    pl::memory::HookHandle mDestroySurfaceHook;
    pl::memory::HookHandle mSetBuffersGeometryHook;

    std::atomic<bool> mModuleRegistered{false};
};

} // namespace bedrock_sodium
