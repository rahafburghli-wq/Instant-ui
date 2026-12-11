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
    ll::mod::NativeMod& getSelf() const { return mSelf; }

private:
    bool installHooks();
    void removeHooks();
    void closeGraphicsLibraries();
    void refreshOverlay();

    ll::mod::NativeMod &mSelf;
    void *mEglLibrary{};
    void *mGlesLibrary{};
    void *mGlesFallbackLibrary{};
    void *mMinecraftLibrary{};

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
    pl::memory::HookHandle mCameraRenderHook;
    pl::memory::HookHandle mEntityRenderBasicHook;
    pl::memory::HookHandle mEntityRenderCameraHook;
    pl::memory::HookHandle mChunkMaterialLookupHook;

    std::atomic<bool> mModuleRegistered{false};
};

} // namespace bedrock_sodium
