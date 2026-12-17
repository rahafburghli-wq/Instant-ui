#include "SodiumPlusCore.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_2.h>
#include <MinHook.h>

#define D3D12_RAYTRACING_GEOMETRY_DESC D3D12_RAYTRACING_GEOMETRY_DESC
#define D3D12_FEATURE_DATA_ARCHITECTURE D3D12_FEATURE_DATA_ARCHITECTURE
#define D3D12_FEATURE_DATA_D3D12_OPTIONS D3D12_FEATURE_DATA_D3D12_OPTIONS
#include <ll/api/memory/Hook.h>
#include <mc/client/game/MinecraftGame.h>
#include <mc/common/Globals.h>
#include <mc/deps/minecraft_renderer/framebuilder/FrameBuilder.h>
#undef D3D12_FEATURE_DATA_D3D12_OPTIONS
#undef D3D12_FEATURE_DATA_ARCHITECTURE
#undef D3D12_RAYTRACING_GEOMETRY_DESC

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <chrono>
#include <cmath>
#include <optional>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <memory>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

using namespace std::chrono_literals;

HMODULE gModule = nullptr;
std::filesystem::path gModDirectory;
std::filesystem::path gConfigDirectory;
std::filesystem::path gConfigPath;
std::filesystem::path gLegacyConfigPath;
std::filesystem::path gLogPath;

std::atomic<bool> gRunning{false};
std::atomic<bool> gDisableVsync{false};
std::atomic<bool> gUnlockRenderDragonFps{false};
std::atomic<bool> gManualFrameLimitOverride{false};
std::atomic<bool> gFramePacingHookReady{false};
std::atomic<bool> gFrameLimitRemoved{false};
std::atomic<bool> gLoggedRenderDragonUnlock{false};
std::atomic<unsigned> gFramePacingGeneration{1};
std::atomic<float> gOriginalRenderDragonTarget{0.0f};
std::atomic<bool> gOriginalRenderDragonTargetKnown{false};
std::atomic<void*> gRenderDragonFrameBuilder{nullptr};
std::atomic<bool> gSkipPipelineState{false};
std::atomic<bool> gSkipRootSignature{false};
std::atomic<bool> gAutoOptimize{true};
std::atomic<bool> gManualHudUiOverride{false};
std::atomic<bool> gManualVsyncOverride{false};
std::atomic<bool> gHudManualOverride{false};
std::atomic<bool> gHudStatsManualOverride{false};
std::atomic<bool> gHudEnabled{true};
std::atomic<bool> gHudShowStateStats{false};
std::atomic<int> gHudRefreshMs{500};
std::atomic<bool> gArkeDetected{false};
std::atomic<std::uint64_t> gTotalPhysicalMemory{0};
std::atomic<DWORD> gLogicalProcessorCount{0};
enum class PerformanceTier { Unknown, Conservative, Balanced, High };
std::atomic<PerformanceTier> gPerformanceTier{PerformanceTier::Unknown};

std::mutex gLogMutex;
std::mutex gHookMutex;
std::mutex gLifecycleMutex;
std::vector<void*> gInstalledHookTargets;
HANDLE gWorkerThread = nullptr;
HANDLE gOverlayThread = nullptr;
std::shared_mutex gCommandStateMapMutex;

constexpr UINT kMaxStateViewports = D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
constexpr UINT kMaxDescriptorHeaps = D3D12_DESCRIPTOR_HEAP_TYPE_NUM_TYPES;

struct CommandState {
    ID3D12PipelineState* pipelineState{};
    ID3D12RootSignature* graphicsRootSignature{};
    D3D12_PRIMITIVE_TOPOLOGY primitiveTopology{};
    std::array<D3D12_VIEWPORT, kMaxStateViewports> viewports{};
    UINT viewportCount{};
    std::array<D3D12_RECT, kMaxStateViewports> scissorRects{};
    UINT scissorCount{};
    std::array<FLOAT, 4> blendFactor{1.0f, 1.0f, 1.0f, 1.0f};
    UINT stencilReference{};
    std::array<ID3D12DescriptorHeap*, kMaxDescriptorHeaps> descriptorHeaps{};
    UINT descriptorHeapCount{};
    bool pipelineKnown{};
    bool rootSignatureKnown{};
    bool primitiveTopologyKnown{};
    bool viewportsKnown{};
    bool scissorRectsKnown{};
    bool blendFactorKnown{};
    bool stencilReferenceKnown{};
    bool descriptorHeapsKnown{};
};
struct CommandStateEntry {
    // D3D12 command lists are normally recorded by one thread. Keep that common
    // path lock-free; fall back to a per-list lock if a list migrates threads.
    std::shared_mutex stateMutex;
    std::atomic<DWORD> ownerThreadId{0};
    std::atomic<bool> sharedThreadAccess{false};
    CommandState state;
};
std::unordered_map<ID3D12GraphicsCommandList*, std::shared_ptr<CommandStateEntry>> gCommandStates;
std::atomic<std::uint64_t> gCommandStateGeneration{1};

using D3D12CreateDeviceFn = HRESULT (WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
using CreateDXGIFactoryFn = HRESULT (WINAPI*)(REFIID, void**);
using CreateDXGIFactory1Fn = HRESULT (WINAPI*)(REFIID, void**);
using CreateDXGIFactory2Fn = HRESULT (WINAPI*)(UINT, REFIID, void**);

using DeviceCreateCommandListFn = HRESULT (STDMETHODCALLTYPE*)(
    ID3D12Device*, UINT, D3D12_COMMAND_LIST_TYPE, ID3D12CommandAllocator*,
    ID3D12PipelineState*, REFIID, void**);
using CommandListResetFn = HRESULT (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, ID3D12CommandAllocator*, ID3D12PipelineState*);
using CommandListClearStateFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, ID3D12PipelineState*);
using CommandListSetPipelineStateFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, ID3D12PipelineState*);
using CommandListSetGraphicsRootSignatureFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, ID3D12RootSignature*);
using CommandListSetPrimitiveTopologyFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, D3D12_PRIMITIVE_TOPOLOGY);
using CommandListSetViewportsFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, UINT, const D3D12_VIEWPORT*);
using CommandListSetScissorRectsFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, UINT, const D3D12_RECT*);
using CommandListSetBlendFactorFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, const FLOAT*);
using CommandListSetStencilReferenceFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, UINT);
using CommandListSetDescriptorHeapsFn = void (STDMETHODCALLTYPE*)(
    ID3D12GraphicsCommandList*, UINT, ID3D12DescriptorHeap* const*);

using FactoryCreateSwapChainFn = HRESULT (STDMETHODCALLTYPE*)(
    IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using FactoryCreateSwapChainForHwndFn = HRESULT (STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using FactoryCreateSwapChainForCoreWindowFn = HRESULT (STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*,
    IDXGIOutput*, IDXGISwapChain1**);
using FactoryCreateSwapChainForCompositionFn = HRESULT (STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*,
    IDXGIOutput*, IDXGISwapChain1**);
using SwapChainPresentFn = HRESULT (STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using SwapChainPresent1Fn = HRESULT (STDMETHODCALLTYPE*)(
    IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

D3D12CreateDeviceFn gOriginalD3D12CreateDevice{};
CreateDXGIFactoryFn gOriginalCreateDXGIFactory{};
CreateDXGIFactory1Fn gOriginalCreateDXGIFactory1{};
CreateDXGIFactory2Fn gOriginalCreateDXGIFactory2{};
DeviceCreateCommandListFn gOriginalCreateCommandList{};
CommandListResetFn gOriginalCommandListReset{};
CommandListClearStateFn gOriginalCommandListClearState{};
CommandListSetPipelineStateFn gOriginalSetPipelineState{};
CommandListSetGraphicsRootSignatureFn gOriginalSetGraphicsRootSignature{};
CommandListSetPrimitiveTopologyFn gOriginalSetPrimitiveTopology{};
CommandListSetViewportsFn gOriginalSetViewports{};
CommandListSetScissorRectsFn gOriginalSetScissorRects{};
CommandListSetBlendFactorFn gOriginalSetBlendFactor{};
CommandListSetStencilReferenceFn gOriginalSetStencilReference{};
CommandListSetDescriptorHeapsFn gOriginalSetDescriptorHeaps{};
FactoryCreateSwapChainFn gOriginalCreateSwapChain{};
FactoryCreateSwapChainForHwndFn gOriginalCreateSwapChainForHwnd{};
FactoryCreateSwapChainForCoreWindowFn gOriginalCreateSwapChainForCoreWindow{};
FactoryCreateSwapChainForCompositionFn gOriginalCreateSwapChainForComposition{};
SwapChainPresentFn gOriginalPresent{};
SwapChainPresent1Fn gOriginalPresent1{};

HRESULT STDMETHODCALLTYPE swapChainPresentDetour(IDXGISwapChain*, UINT, UINT);
HRESULT STDMETHODCALLTYPE swapChainPresent1Detour(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

std::atomic<void*> gPrimarySwapChain{nullptr};
std::atomic<std::int64_t> gLastPresentNs{0};
std::atomic<std::int64_t> gFpsWindowStartNs{0};
std::atomic<std::uint64_t> gFramesInWindow{0};
std::atomic<double> gFramesPerSecond{0.0};
std::atomic<double> gFrameTimeMs{0.0};
std::atomic<std::uint64_t> gSkippedPipelineStateCalls{0};
std::atomic<std::uint64_t> gSkippedRootSignatureCalls{0};
std::atomic<std::uint64_t> gSkippedTopologyCalls{0};
std::atomic<std::uint64_t> gSkippedViewportCalls{0};
std::atomic<std::uint64_t> gSkippedScissorCalls{0};
std::atomic<std::uint64_t> gSkippedBlendFactorCalls{0};
std::atomic<std::uint64_t> gSkippedStencilCalls{0};
std::atomic<std::uint64_t> gSkippedDescriptorHeapCalls{0};
std::atomic<bool> gLoggedDeviceCreation{false};
std::atomic<bool> gLoggedCommandListCreation{false};
std::atomic<bool> gLoggedPresent{false};

HWND gOverlayWindow = nullptr;
std::mutex gHudTextMutex;
std::wstring gHudText = L"Sodium+ v1 | Waiting for frames";

std::int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void logLine(const std::wstring& message) {
    std::lock_guard lock(gLogMutex);
    if (gLogPath.empty()) return;
    try {
        std::wofstream file(gLogPath, std::ios::app);
        if (!file) return;
        SYSTEMTIME time{};
        GetLocalTime(&time);
        file << L'[' << time.wHour << L':' << time.wMinute << L':' << time.wSecond
             << L"] " << message << L'\n';
    } catch (...) {
    }
}


using SodiumPlusFrameBuilder = mce::framebuilder::FrameBuilder;

void restoreRenderDragonFrameLimit();

LL_TYPE_INSTANCE_HOOK(
    SodiumPlusRendererUpdateHook,
    ll::memory::HookPriority::Normal,
    MinecraftGame,
    &MinecraftGame::$update,
    void
) {
    origin();
    if (!gRunning.load(std::memory_order_relaxed)) return;
    if (!gUnlockRenderDragonFps.load(std::memory_order_relaxed)) {
        // If a live config reload turns the feature off, restore the renderer's
        // previous target rather than leaving its pacing state modified.
        if (gFrameLimitRemoved.load(std::memory_order_relaxed)) {
            restoreRenderDragonFrameLimit();
        }
        return;
    }

    static SodiumPlusFrameBuilder* previousBuilder = nullptr;
    static unsigned generation = 0;
    static bool previousWorld = false;
    static float lastTarget = 0.0f;
    static auto nextCheck = std::chrono::steady_clock::time_point{};

    const auto now = std::chrono::steady_clock::now();
    if (generation == gFramePacingGeneration.load(std::memory_order_relaxed) &&
        now < nextCheck) return;
    nextCheck = now + 1s;

    const unsigned currentGeneration =
        gFramePacingGeneration.load(std::memory_order_relaxed);
    const bool inWorld = this->isInGame();
    auto* builder = renderDragonFrameBuilder();
    if (!builder || !builder->initialized()) {
        previousBuilder = nullptr;
        generation = currentGeneration;
        gFrameLimitRemoved.store(false, std::memory_order_relaxed);
        gRenderDragonFrameBuilder.store(nullptr, std::memory_order_relaxed);
        return;
    }

    const float before = builder->getTargetFrameTime();
    const bool first = previousBuilder != builder ||
        generation != currentGeneration || previousWorld != inWorld;
    const bool changed = std::isfinite(before) &&
        (!std::isfinite(lastTarget) || std::abs(before - lastTarget) > 0.0001f);
    if (!first && !changed) return;

    if (!gFrameLimitRemoved.load(std::memory_order_relaxed) &&
        std::isfinite(before) && before > 0.0f) {
        gOriginalRenderDragonTarget.store(before, std::memory_order_relaxed);
        gOriginalRenderDragonTargetKnown.store(true, std::memory_order_relaxed);
    }

    // RenderDragon has its own frame target; DXGI Present interval changes alone
    // do not remove this internal limiter.
    builder->updateFramePacing(false);
    builder->updateFrameRateLimit(std::nullopt);
    lastTarget = builder->getTargetFrameTime();
    previousBuilder = builder;
    previousWorld = inWorld;
    generation = currentGeneration;

    gRenderDragonFrameBuilder.store(builder, std::memory_order_relaxed);
    gFrameLimitRemoved.store(true, std::memory_order_relaxed);
    if (!gLoggedRenderDragonUnlock.exchange(true, std::memory_order_relaxed)) {
        logLine(L"RenderDragon frame-rate limiter disabled by Sodium+.");
    }
}

void restoreRenderDragonFrameLimit() {
    auto* builder = static_cast<SodiumPlusFrameBuilder*>(
        gRenderDragonFrameBuilder.load(std::memory_order_relaxed));
    if (!builder || !builder->initialized() ||
        !gFrameLimitRemoved.exchange(false, std::memory_order_relaxed)) {
        return;
    }

    const float previousTarget =
        gOriginalRenderDragonTarget.load(std::memory_order_relaxed);
    if (gOriginalRenderDragonTargetKnown.load(std::memory_order_relaxed) &&
        std::isfinite(previousTarget) && previousTarget > 0.0f) {
        builder->updateFrameRateLimit(previousTarget);
    }
    builder->updateFramePacing(true);
    gRenderDragonFrameBuilder.store(nullptr, std::memory_order_relaxed);
    logLine(L"Restored the original RenderDragon frame-pacing mode.");
}

std::wstring trim(std::wstring value) {
    const auto first = std::find_if_not(value.begin(), value.end(),
        [](wchar_t c) { return std::iswspace(c) != 0; });
    const auto last = std::find_if_not(value.rbegin(), value.rend(),
        [](wchar_t c) { return std::iswspace(c) != 0; }).base();
    if (first >= last) return {};
    return std::wstring(first, last);
}

bool parseBool(const std::wstring& value, bool fallback) {
    std::wstring lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    if (lower == L"1" || lower == L"true" || lower == L"yes" || lower == L"on") return true;
    if (lower == L"0" || lower == L"false" || lower == L"no" || lower == L"off") return false;
    return fallback;
}

std::wstring lowerCopy(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return value;
}

void scanWindowsPerformanceProfile() {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    std::uint64_t totalMemory = 0;
    if (GlobalMemoryStatusEx(&memory)) totalMemory = memory.ullTotalPhys;
    const DWORD processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);

    gTotalPhysicalMemory.store(totalMemory, std::memory_order_relaxed);
    gLogicalProcessorCount.store(processors, std::memory_order_relaxed);

    constexpr std::uint64_t GiB = 1024ULL * 1024ULL * 1024ULL;
    PerformanceTier tier = PerformanceTier::Unknown;
    if (totalMemory >= 5ULL * GiB && processors >= 8) tier = PerformanceTier::High;
    else if (totalMemory >= 4ULL * GiB && processors >= 6) tier = PerformanceTier::Balanced;
    else if (totalMemory != 0 || processors != 0) tier = PerformanceTier::Conservative;
    gPerformanceTier.store(tier, std::memory_order_relaxed);

    const wchar_t* name = L"Unknown";
    if (tier == PerformanceTier::Conservative) name = L"Conservative";
    else if (tier == PerformanceTier::Balanced) name = L"Balanced";
    else if (tier == PerformanceTier::High) name = L"Maximum FPS";
    logLine(std::wstring(L"Windows performance profile: ") + name +
            L"; RAM=" + std::to_wstring(totalMemory / GiB) +
            L" GiB; logical processors=" + std::to_wstring(processors) + L".");
}

bool detectArkeFolder() {
    std::error_code ec;
    const auto modsDirectory = gModDirectory.parent_path();
    if (modsDirectory.empty() || !std::filesystem::exists(modsDirectory, ec)) return false;

    for (std::filesystem::directory_iterator it(modsDirectory, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        const auto folder = lowerCopy(it->path().filename().wstring());
        if (folder.find(L"arke") != std::wstring::npos) return true;
    }
    return false;
}

void writeDefaultConfig() {
    std::error_code ec;
    std::filesystem::create_directories(gConfigDirectory, ec);
    if (std::filesystem::exists(gConfigPath, ec) ||
        std::filesystem::exists(gLegacyConfigPath, ec)) return;
    std::wofstream file(gConfigPath);
    if (!file) {
        logLine(L"Could not create config.toml.");
        return;
    }
    file << L"# Sodium+ LeviLamina Windows client settings. Restart Minecraft after editing.\n"
         << L"# Automatic mode selects safe options from detected PC hardware.\n"
         << L"auto_optimize = true\n"
         << L"hud_ui_manual_override = false\n"
         << L"optimize_hud_ui_state_calls = true\n"
         << L"vsync_manual_override = false\n"
         << L"disable_vsync = false\n"
         << L"frame_limit_manual_override = false\n"
         << L"unlock_renderdragon_fps = true\n"
         << L"hud_enabled = true\n"
         << L"hud_manual_override = false\n"
         << L"hud_show_state_stats = false\n"
         << L"hud_stats_manual_override = false\n"
         << L"hud_refresh_ms = 500\n";
}

void clearCommandStateCache() {
    // Bump the TLS generation before releasing map ownership; each thread refreshes on its next call.
    gCommandStateGeneration.fetch_add(1, std::memory_order_acq_rel);
    std::unique_lock mapLock(gCommandStateMapMutex);
    gCommandStates.clear();
}

void reloadConfig() {
    writeDefaultConfig();
    std::wifstream file(gConfigPath);
    if (!file && !gLegacyConfigPath.empty()) {
        file.clear();
        file.open(gLegacyConfigPath);
        if (file) logLine(L"Loading legacy config.ini; new installs use config.toml.");
    }
    if (!file) return;

    const bool previousSkipPipeline = gSkipPipelineState.load(std::memory_order_relaxed);
    const bool previousSkipRoot = gSkipRootSignature.load(std::memory_order_relaxed);

    bool autoOptimize = gAutoOptimize.load(std::memory_order_relaxed);
    bool manualHudUiOverride = gManualHudUiOverride.load(std::memory_order_relaxed);
    bool manualVsyncOverride = gManualVsyncOverride.load(std::memory_order_relaxed);
    bool manualFrameLimitOverride = gManualFrameLimitOverride.load(std::memory_order_relaxed);
    bool unlockRenderDragonFps = gUnlockRenderDragonFps.load(std::memory_order_relaxed);
    bool hudUiOptimization = previousSkipPipeline && previousSkipRoot;
    bool disableVsync = gDisableVsync.load(std::memory_order_relaxed);
    bool hudEnabled = gHudEnabled.load(std::memory_order_relaxed);
    bool hudShowStateStats = gHudShowStateStats.load(std::memory_order_relaxed);
    bool hudManualOverride = gHudManualOverride.load(std::memory_order_relaxed);
    bool hudStatsManualOverride = gHudStatsManualOverride.load(std::memory_order_relaxed);
    int refresh = gHudRefreshMs.load(std::memory_order_relaxed);

    bool sawHudUiSetting = false;
    bool sawVsyncSetting = false;
    bool sawHudUiManualSetting = false;
    bool sawVsyncManualSetting = false;
    bool sawFrameLimitSetting = false;
    bool sawFrameLimitManualSetting = false;

    std::wstring line;
    while (std::getline(file, line)) {
        line = trim(line);
        if (line.empty() || line.front() == L'#' || line.front() == L';') continue;
        const auto equals = line.find(L'=');
        if (equals == std::wstring::npos) continue;
        const auto key = lowerCopy(trim(line.substr(0, equals)));
        const auto value = trim(line.substr(equals + 1));

        if (key == L"auto_optimize") autoOptimize = parseBool(value, autoOptimize);
        else if (key == L"hud_ui_manual_override") {
            manualHudUiOverride = parseBool(value, manualHudUiOverride);
            sawHudUiManualSetting = true;
        } else if (key == L"vsync_manual_override") {
            manualVsyncOverride = parseBool(value, manualVsyncOverride);
            sawVsyncManualSetting = true;
        } else if (key == L"optimize_hud_ui_state_calls") {
            hudUiOptimization = parseBool(value, hudUiOptimization);
            sawHudUiSetting = true;
        } else if (key == L"disable_vsync") {
            disableVsync = parseBool(value, disableVsync);
            sawVsyncSetting = true;
        } else if (key == L"frame_limit_manual_override") {
            manualFrameLimitOverride = parseBool(value, manualFrameLimitOverride);
            sawFrameLimitManualSetting = true;
        } else if (key == L"unlock_renderdragon_fps") {
            unlockRenderDragonFps = parseBool(value, unlockRenderDragonFps);
            sawFrameLimitSetting = true;
        }
        // Backward compatibility with the first Windows preview config.
        else if (key == L"skip_redundant_pipeline_state") {
            hudUiOptimization = parseBool(value, hudUiOptimization);
            sawHudUiSetting = true;
        } else if (key == L"skip_redundant_root_signature") {
            hudUiOptimization = parseBool(value, hudUiOptimization);
            sawHudUiSetting = true;
        } else if (key == L"hud_enabled") hudEnabled = parseBool(value, hudEnabled);
        else if (key == L"hud_manual_override") hudManualOverride = parseBool(value, hudManualOverride);
        else if (key == L"hud_show_state_stats") hudShowStateStats = parseBool(value, hudShowStateStats);
        else if (key == L"hud_stats_manual_override") hudStatsManualOverride = parseBool(value, hudStatsManualOverride);
        else if (key == L"hud_refresh_ms") {
            try { refresh = std::clamp(std::stoi(value), 250, 2000); } catch (...) {}
        }
    }

    // Older configs had an explicit setting but no separate manual-override flag.
    if (!sawHudUiManualSetting && sawHudUiSetting) manualHudUiOverride = true;
    if (!sawVsyncManualSetting && sawVsyncSetting) manualVsyncOverride = true;
    if (!sawFrameLimitManualSetting && sawFrameLimitSetting) manualFrameLimitOverride = true;

    const PerformanceTier tier = gPerformanceTier.load(std::memory_order_relaxed);
    const bool tierSupportsStateCaching =
        tier == PerformanceTier::Balanced || tier == PerformanceTier::High;
    const bool requestedHudOptimization = manualHudUiOverride
        ? hudUiOptimization
        : (autoOptimize && tierSupportsStateCaching);
    const bool requestedDisableVsync = manualVsyncOverride
        ? disableVsync
        : (autoOptimize && tier == PerformanceTier::High);
    const bool requestedUnlockRenderDragonFps = manualFrameLimitOverride
        ? unlockRenderDragonFps
        : (autoOptimize && tier == PerformanceTier::High);

    const bool arkePresent = gArkeDetected.load(std::memory_order_relaxed);
    const bool effectiveSkipPipeline = requestedHudOptimization && !arkePresent;
    const bool effectiveSkipRoot = requestedHudOptimization && !arkePresent;

    if (previousSkipPipeline != effectiveSkipPipeline ||
        previousSkipRoot != effectiveSkipRoot) {
        clearCommandStateCache();
    }

    gAutoOptimize.store(autoOptimize, std::memory_order_relaxed);
    gManualHudUiOverride.store(manualHudUiOverride, std::memory_order_relaxed);
    gManualVsyncOverride.store(manualVsyncOverride, std::memory_order_relaxed);
    gDisableVsync.store(requestedDisableVsync, std::memory_order_relaxed);
    gManualFrameLimitOverride.store(manualFrameLimitOverride, std::memory_order_relaxed);
    const bool previousFrameLimit = gUnlockRenderDragonFps.exchange(
        requestedUnlockRenderDragonFps, std::memory_order_relaxed);
    if (previousFrameLimit != requestedUnlockRenderDragonFps) {
        gFramePacingGeneration.fetch_add(1, std::memory_order_relaxed);
    }
    gSkipPipelineState.store(effectiveSkipPipeline, std::memory_order_relaxed);
    gSkipRootSignature.store(effectiveSkipRoot, std::memory_order_relaxed);
    // Make first-run status visible; 3.0.0 configs can opt out only explicitly.
    gHudManualOverride.store(hudManualOverride, std::memory_order_relaxed);
    gHudStatsManualOverride.store(hudStatsManualOverride, std::memory_order_relaxed);
    gHudEnabled.store(hudManualOverride ? hudEnabled : true, std::memory_order_relaxed);
    // Per-call diagnostic atomics are opt-in so they do not burden the normal render path.
    gHudShowStateStats.store(hudStatsManualOverride ? hudShowStateStats : false, std::memory_order_relaxed);
    gHudRefreshMs.store(std::clamp(refresh, 250, 2000), std::memory_order_relaxed);
}

bool createHook(void* target, void* detour, void** original, const wchar_t* label) {
    if (!target || !detour || !original) return false;
    std::lock_guard lock(gHookMutex);
    if (*original) return true;
    const auto status = MH_CreateHook(target, detour, original);
    if (status != MH_OK) {
        logLine(std::wstring(L"Hook unavailable: ") + label + L" (MinHook " +
                std::to_wstring(static_cast<int>(status)) + L").");
        return false;
    }
    const auto enableStatus = MH_EnableHook(target);
    if (enableStatus != MH_OK) {
        MH_RemoveHook(target);
        logLine(std::wstring(L"Could not enable hook: ") + label + L".");
        return false;
    }
    gInstalledHookTargets.push_back(target);
    logLine(std::wstring(L"Hook installed: ") + label + L".");
    return true;
}

DWORD cachedCurrentThreadId() noexcept {
    thread_local const DWORD threadId = GetCurrentThreadId();
    return threadId;
}

CommandStateEntry* getCommandStateEntry(ID3D12GraphicsCommandList* list) {
    if (!list) return nullptr;

    // Keep a strong reference to the most recently used command-list state in
    // TLS. Repeated state calls avoid weak_ptr::lock() refcount traffic and the
    // global map lookup. TLS also keeps an entry alive while a concurrent config
    // reset clears map ownership.
    thread_local std::uint64_t cacheGeneration = 0;
    thread_local ID3D12GraphicsCommandList* cachedList = nullptr;
    thread_local std::shared_ptr<CommandStateEntry> cachedEntry;

    const std::uint64_t generation =
        gCommandStateGeneration.load(std::memory_order_acquire);
    if (cacheGeneration != generation) {
        cachedList = nullptr;
        cachedEntry.reset();
        cacheGeneration = generation;
    }

    if (cachedList != list || !cachedEntry) {
        cachedEntry.reset();
        {
            std::shared_lock mapLock(gCommandStateMapMutex);
            const auto found = gCommandStates.find(list);
            if (found != gCommandStates.end()) cachedEntry = found->second;
        }
        if (!cachedEntry) {
            std::unique_lock mapLock(gCommandStateMapMutex);
            auto& stored = gCommandStates[list];
            if (!stored) stored = std::make_shared<CommandStateEntry>();
            cachedEntry = stored;
        }
        cachedList = list;
    }

    auto* entry = cachedEntry.get();
    const DWORD currentThread = cachedCurrentThreadId();
    DWORD ownerThread = entry->ownerThreadId.load(std::memory_order_relaxed);
    if (ownerThread == 0) {
        entry->ownerThreadId.compare_exchange_strong(
            ownerThread, currentThread, std::memory_order_relaxed);
        ownerThread = entry->ownerThreadId.load(std::memory_order_relaxed);
    }
    if (ownerThread != currentThread) {
        // Once a command list crosses threads, use the safe per-list lock path.
        entry->sharedThreadAccess.store(true, std::memory_order_release);
    }
    return entry;
}

bool commandStateIsThreadLocal(const CommandStateEntry& entry) {
    return !entry.sharedThreadAccess.load(std::memory_order_acquire) &&
        entry.ownerThreadId.load(std::memory_order_relaxed) == cachedCurrentThreadId();
}

template <typename Predicate>
bool commandStateMatches(ID3D12GraphicsCommandList* list, Predicate&& predicate) {
    auto* entry = getCommandStateEntry(list);
    if (!entry) return false;
    if (commandStateIsThreadLocal(*entry)) return predicate(entry->state);
    std::shared_lock stateLock(entry->stateMutex);
    return predicate(entry->state);
}

template <typename Mutator>
void updateCommandState(ID3D12GraphicsCommandList* list, Mutator&& mutator) {
    auto* entry = getCommandStateEntry(list);
    if (!entry) return;
    if (commandStateIsThreadLocal(*entry)) {
        mutator(entry->state);
        return;
    }
    std::unique_lock stateLock(entry->stateMutex);
    mutator(entry->state);
}

void invalidateCommandState(ID3D12GraphicsCommandList* list) {
    updateCommandState(list, [](CommandState& state) {
        state = CommandState{};
    });
}

void resetCommandState(ID3D12GraphicsCommandList* list, ID3D12PipelineState* pipeline) {
    updateCommandState(list, [pipeline](CommandState& state) {
        state = CommandState{};
        state.pipelineState = pipeline;
        state.pipelineKnown = true;
    });
}

HRESULT STDMETHODCALLTYPE commandListResetDetour(
    ID3D12GraphicsCommandList* self,
    ID3D12CommandAllocator* allocator,
    ID3D12PipelineState* initialState) {
    const auto original = gOriginalCommandListReset;
    if (!original) return E_FAIL;
    const HRESULT result = original(self, allocator, initialState);
    if (SUCCEEDED(result)) invalidateCommandState(self);
    return result;
}

void STDMETHODCALLTYPE commandListClearStateDetour(
    ID3D12GraphicsCommandList* self,
    ID3D12PipelineState* pipelineState) {
    const auto original = gOriginalCommandListClearState;
    if (!original) return;
    original(self, pipelineState);
    invalidateCommandState(self);
    if (gSkipPipelineState.load(std::memory_order_relaxed)) {
        updateCommandState(self, [pipelineState](CommandState& state) {
            state.pipelineState = pipelineState;
            state.pipelineKnown = true;
        });
    }
}

void STDMETHODCALLTYPE setPipelineStateDetour(
    ID3D12GraphicsCommandList* self,
    ID3D12PipelineState* pipelineState) {
    const auto original = gOriginalSetPipelineState;
    if (!original) return;
    if (!gSkipPipelineState.load(std::memory_order_relaxed)) {
        original(self, pipelineState);
        return;
    }
    if (commandStateMatches(self, [pipelineState](const CommandState& state) {
            return state.pipelineKnown && state.pipelineState == pipelineState;
        })) {
        if (gHudShowStateStats.load(std::memory_order_relaxed)) gSkippedPipelineStateCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(self, pipelineState);
    updateCommandState(self, [pipelineState](CommandState& state) {
        state.pipelineState = pipelineState;
        state.pipelineKnown = true;
    });
}

void STDMETHODCALLTYPE setGraphicsRootSignatureDetour(
    ID3D12GraphicsCommandList* self,
    ID3D12RootSignature* rootSignature) {
    const auto original = gOriginalSetGraphicsRootSignature;
    if (!original) return;
    if (!gSkipRootSignature.load(std::memory_order_relaxed)) {
        original(self, rootSignature);
        return;
    }
    if (commandStateMatches(self, [rootSignature](const CommandState& state) {
            return state.rootSignatureKnown && state.graphicsRootSignature == rootSignature;
        })) {
        if (gHudShowStateStats.load(std::memory_order_relaxed)) gSkippedRootSignatureCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(self, rootSignature);
    updateCommandState(self, [rootSignature](CommandState& state) {
        state.graphicsRootSignature = rootSignature;
        state.rootSignatureKnown = true;
    });
}

void STDMETHODCALLTYPE setPrimitiveTopologyDetour(
    ID3D12GraphicsCommandList* self, D3D12_PRIMITIVE_TOPOLOGY topology) {
    const auto original = gOriginalSetPrimitiveTopology;
    if (!original) return;
    if (!gSkipPipelineState.load(std::memory_order_relaxed)) {
        original(self, topology);
        return;
    }
    if (commandStateMatches(self, [topology](const CommandState& state) {
            return state.primitiveTopologyKnown && state.primitiveTopology == topology;
        })) {
        if (gHudShowStateStats.load(std::memory_order_relaxed)) gSkippedTopologyCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(self, topology);
    updateCommandState(self, [topology](CommandState& state) {
        state.primitiveTopology = topology;
        state.primitiveTopologyKnown = true;
    });
}

void STDMETHODCALLTYPE setViewportsDetour(
    ID3D12GraphicsCommandList* self, UINT count, const D3D12_VIEWPORT* viewports) {
    const auto original = gOriginalSetViewports;
    if (!original) return;
    if (!gSkipPipelineState.load(std::memory_order_relaxed) ||
        count > kMaxStateViewports || (count != 0 && !viewports)) {
        original(self, count, viewports);
        if (count > kMaxStateViewports || (count != 0 && !viewports)) {
            updateCommandState(self, [](CommandState& state) { state.viewportsKnown = false; });
        }
        return;
    }
    if (commandStateMatches(self, [count, viewports](const CommandState& state) {
            return state.viewportsKnown && state.viewportCount == count &&
                (count == 0 || std::memcmp(state.viewports.data(), viewports,
                    count * sizeof(D3D12_VIEWPORT)) == 0);
        })) {
        if (gHudShowStateStats.load(std::memory_order_relaxed)) gSkippedViewportCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(self, count, viewports);
    updateCommandState(self, [count, viewports](CommandState& state) {
        state.viewportCount = count;
        if (count != 0) std::copy_n(viewports, count, state.viewports.begin());
        state.viewportsKnown = true;
    });
}

void STDMETHODCALLTYPE setScissorRectsDetour(
    ID3D12GraphicsCommandList* self, UINT count, const D3D12_RECT* rects) {
    const auto original = gOriginalSetScissorRects;
    if (!original) return;
    if (!gSkipPipelineState.load(std::memory_order_relaxed) ||
        count > kMaxStateViewports || (count != 0 && !rects)) {
        original(self, count, rects);
        if (count > kMaxStateViewports || (count != 0 && !rects)) {
            updateCommandState(self, [](CommandState& state) { state.scissorRectsKnown = false; });
        }
        return;
    }
    if (commandStateMatches(self, [count, rects](const CommandState& state) {
            return state.scissorRectsKnown && state.scissorCount == count &&
                (count == 0 || std::memcmp(state.scissorRects.data(), rects,
                    count * sizeof(D3D12_RECT)) == 0);
        })) {
        if (gHudShowStateStats.load(std::memory_order_relaxed)) gSkippedScissorCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(self, count, rects);
    updateCommandState(self, [count, rects](CommandState& state) {
        state.scissorCount = count;
        if (count != 0) std::copy_n(rects, count, state.scissorRects.begin());
        state.scissorRectsKnown = true;
    });
}

void STDMETHODCALLTYPE setBlendFactorDetour(
    ID3D12GraphicsCommandList* self, const FLOAT* factor) {
    const auto original = gOriginalSetBlendFactor;
    if (!original) return;
    if (!gSkipPipelineState.load(std::memory_order_relaxed)) {
        original(self, factor);
        return;
    }
    const std::array<FLOAT, 4> requested = factor
        ? std::array<FLOAT, 4>{factor[0], factor[1], factor[2], factor[3]}
        : std::array<FLOAT, 4>{1.0f, 1.0f, 1.0f, 1.0f};
    if (commandStateMatches(self, [&requested](const CommandState& state) {
            return state.blendFactorKnown &&
                std::memcmp(state.blendFactor.data(), requested.data(),
                    sizeof(FLOAT) * requested.size()) == 0;
        })) {
        if (gHudShowStateStats.load(std::memory_order_relaxed)) gSkippedBlendFactorCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(self, factor);
    updateCommandState(self, [&requested](CommandState& state) {
        state.blendFactor = requested;
        state.blendFactorKnown = true;
    });
}

void STDMETHODCALLTYPE setStencilReferenceDetour(
    ID3D12GraphicsCommandList* self, UINT reference) {
    const auto original = gOriginalSetStencilReference;
    if (!original) return;
    if (!gSkipPipelineState.load(std::memory_order_relaxed)) {
        original(self, reference);
        return;
    }
    if (commandStateMatches(self, [reference](const CommandState& state) {
            return state.stencilReferenceKnown && state.stencilReference == reference;
        })) {
        if (gHudShowStateStats.load(std::memory_order_relaxed)) gSkippedStencilCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(self, reference);
    updateCommandState(self, [reference](CommandState& state) {
        state.stencilReference = reference;
        state.stencilReferenceKnown = true;
    });
}

void STDMETHODCALLTYPE setDescriptorHeapsDetour(
    ID3D12GraphicsCommandList* self, UINT count, ID3D12DescriptorHeap* const* heaps) {
    const auto original = gOriginalSetDescriptorHeaps;
    if (!original) return;
    if (!gSkipPipelineState.load(std::memory_order_relaxed) ||
        count > kMaxDescriptorHeaps || (count != 0 && !heaps)) {
        original(self, count, heaps);
        if (count > kMaxDescriptorHeaps || (count != 0 && !heaps)) {
            updateCommandState(self, [](CommandState& state) { state.descriptorHeapsKnown = false; });
        }
        return;
    }
    if (commandStateMatches(self, [count, heaps](const CommandState& state) {
            return state.descriptorHeapsKnown && state.descriptorHeapCount == count &&
                (count == 0 || std::equal(state.descriptorHeaps.begin(),
                    state.descriptorHeaps.begin() + count, heaps));
        })) {
        if (gHudShowStateStats.load(std::memory_order_relaxed)) gSkippedDescriptorHeapCalls.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    original(self, count, heaps);
    updateCommandState(self, [count, heaps](CommandState& state) {
        state.descriptorHeapCount = count;
        state.descriptorHeaps.fill(nullptr);
        for (UINT i = 0; i < count; ++i) state.descriptorHeaps[i] = heaps[i];
        state.descriptorHeapsKnown = true;
    });
}

void installCommandListHooks(ID3D12GraphicsCommandList* list,
                             ID3D12PipelineState* initialState) {
    if (!list) return;
    void** vtable = *reinterpret_cast<void***>(list);

    // ID3D12GraphicsCommandList vtable slots follow the Windows SDK interface
    // order: Reset 10, ClearState 11, topology 20, viewports 21, scissors 22,
    // blend 23, stencil 24, PSO 25, heaps 28 and graphics root signature 30.
    createHook(vtable[10], reinterpret_cast<void*>(&commandListResetDetour),
               reinterpret_cast<void**>(&gOriginalCommandListReset), L"ID3D12GraphicsCommandList::Reset");
    createHook(vtable[11], reinterpret_cast<void*>(&commandListClearStateDetour),
               reinterpret_cast<void**>(&gOriginalCommandListClearState), L"ID3D12GraphicsCommandList::ClearState");
    createHook(vtable[20], reinterpret_cast<void*>(&setPrimitiveTopologyDetour),
               reinterpret_cast<void**>(&gOriginalSetPrimitiveTopology), L"ID3D12GraphicsCommandList::IASetPrimitiveTopology");
    createHook(vtable[21], reinterpret_cast<void*>(&setViewportsDetour),
               reinterpret_cast<void**>(&gOriginalSetViewports), L"ID3D12GraphicsCommandList::RSSetViewports");
    createHook(vtable[22], reinterpret_cast<void*>(&setScissorRectsDetour),
               reinterpret_cast<void**>(&gOriginalSetScissorRects), L"ID3D12GraphicsCommandList::RSSetScissorRects");
    createHook(vtable[23], reinterpret_cast<void*>(&setBlendFactorDetour),
               reinterpret_cast<void**>(&gOriginalSetBlendFactor), L"ID3D12GraphicsCommandList::OMSetBlendFactor");
    createHook(vtable[24], reinterpret_cast<void*>(&setStencilReferenceDetour),
               reinterpret_cast<void**>(&gOriginalSetStencilReference), L"ID3D12GraphicsCommandList::OMSetStencilRef");
    createHook(vtable[25], reinterpret_cast<void*>(&setPipelineStateDetour),
               reinterpret_cast<void**>(&gOriginalSetPipelineState), L"ID3D12GraphicsCommandList::SetPipelineState");
    createHook(vtable[28], reinterpret_cast<void*>(&setDescriptorHeapsDetour),
               reinterpret_cast<void**>(&gOriginalSetDescriptorHeaps), L"ID3D12GraphicsCommandList::SetDescriptorHeaps");
    createHook(vtable[30], reinterpret_cast<void*>(&setGraphicsRootSignatureDetour),
               reinterpret_cast<void**>(&gOriginalSetGraphicsRootSignature), L"ID3D12GraphicsCommandList::SetGraphicsRootSignature");

    if (gSkipPipelineState.load(std::memory_order_relaxed) ||
        gSkipRootSignature.load(std::memory_order_relaxed)) {
        resetCommandState(list, initialState);
    }
}

HRESULT STDMETHODCALLTYPE createCommandListDetour(
    ID3D12Device* self,
    UINT nodeMask,
    D3D12_COMMAND_LIST_TYPE type,
    ID3D12CommandAllocator* allocator,
    ID3D12PipelineState* initialState,
    REFIID riid,
    void** commandList) {
    if (!gOriginalCreateCommandList) return E_FAIL;
    const HRESULT result = gOriginalCreateCommandList(
        self, nodeMask, type, allocator, initialState, riid, commandList);

    if (SUCCEEDED(result) && commandList && *commandList) {
        if (!gLoggedCommandListCreation.exchange(true, std::memory_order_relaxed))
            logLine(L"Observed ID3D12Device::CreateCommandList; graphics-list interception is active.");
        auto* unknown = static_cast<IUnknown*>(*commandList);
        ID3D12GraphicsCommandList* graphicsList = nullptr;
        if (SUCCEEDED(unknown->QueryInterface(
                __uuidof(ID3D12GraphicsCommandList),
                reinterpret_cast<void**>(&graphicsList))) && graphicsList) {
            installCommandListHooks(graphicsList, initialState);
            graphicsList->Release();
        }
    }
    return result;
}

void installDeviceHooks(ID3D12Device* device) {
    if (!device) return;
    void** vtable = *reinterpret_cast<void***>(device);
    // ID3D12Device adds seven methods after ID3D12Object's three IUnknown
    // and four ID3D12Object methods; CreateCommandList is slot 12.
    createHook(vtable[12], reinterpret_cast<void*>(&createCommandListDetour),
               reinterpret_cast<void**>(&gOriginalCreateCommandList), L"ID3D12Device::CreateCommandList");
}

HRESULT WINAPI d3d12CreateDeviceDetour(
    IUnknown* adapter,
    D3D_FEATURE_LEVEL minimumFeatureLevel,
    REFIID riid,
    void** device) {
    if (!gOriginalD3D12CreateDevice) return E_FAIL;
    const HRESULT result = gOriginalD3D12CreateDevice(
        adapter, minimumFeatureLevel, riid, device);

    if (SUCCEEDED(result) && device && *device) {
        if (!gLoggedDeviceCreation.exchange(true, std::memory_order_relaxed))
            logLine(L"Observed D3D12CreateDevice; attaching command-list hooks.");
        auto* unknown = static_cast<IUnknown*>(*device);
        ID3D12Device* baseDevice = nullptr;
        if (SUCCEEDED(unknown->QueryInterface(
                __uuidof(ID3D12Device),
                reinterpret_cast<void**>(&baseDevice))) && baseDevice) {
            installDeviceHooks(baseDevice);
            baseDevice->Release();
        }
    }
    return result;
}

void hookSwapChain(IUnknown* unknown) {
    if (!unknown) return;
    IDXGISwapChain* baseSwapChain = nullptr;
    if (SUCCEEDED(unknown->QueryInterface(
            __uuidof(IDXGISwapChain),
            reinterpret_cast<void**>(&baseSwapChain))) && baseSwapChain) {
        void** vtable = *reinterpret_cast<void***>(baseSwapChain);
        createHook(vtable[8], reinterpret_cast<void*>(&swapChainPresentDetour),
                   reinterpret_cast<void**>(&gOriginalPresent), L"IDXGISwapChain::Present");
        void* expected = nullptr;
        gPrimarySwapChain.compare_exchange_strong(expected, baseSwapChain,
                                                   std::memory_order_relaxed);
        baseSwapChain->Release();
    }

    IDXGISwapChain1* swapChain1 = nullptr;
    if (SUCCEEDED(unknown->QueryInterface(
            __uuidof(IDXGISwapChain1),
            reinterpret_cast<void**>(&swapChain1))) && swapChain1) {
        void** vtable = *reinterpret_cast<void***>(swapChain1);
        createHook(vtable[22], reinterpret_cast<void*>(&swapChainPresent1Detour),
                   reinterpret_cast<void**>(&gOriginalPresent1), L"IDXGISwapChain1::Present1");
        void* expected = nullptr;
        gPrimarySwapChain.compare_exchange_strong(expected, swapChain1,
                                                   std::memory_order_relaxed);
        swapChain1->Release();
    }
}

HRESULT STDMETHODCALLTYPE createSwapChainDetour(
    IDXGIFactory* self,
    IUnknown* device,
    DXGI_SWAP_CHAIN_DESC* description,
    IDXGISwapChain** swapChain) {
    if (!gOriginalCreateSwapChain) return E_FAIL;
    const HRESULT result = gOriginalCreateSwapChain(self, device, description, swapChain);
    if (SUCCEEDED(result) && swapChain && *swapChain) hookSwapChain(*swapChain);
    return result;
}

HRESULT STDMETHODCALLTYPE createSwapChainForHwndDetour(
    IDXGIFactory2* self,
    IUnknown* device,
    HWND window,
    const DXGI_SWAP_CHAIN_DESC1* description,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreenDescription,
    IDXGIOutput* output,
    IDXGISwapChain1** swapChain) {
    if (!gOriginalCreateSwapChainForHwnd) return E_FAIL;
    const HRESULT result = gOriginalCreateSwapChainForHwnd(
        self, device, window, description, fullscreenDescription, output, swapChain);
    if (SUCCEEDED(result) && swapChain && *swapChain) hookSwapChain(*swapChain);
    return result;
}

HRESULT STDMETHODCALLTYPE createSwapChainForCoreWindowDetour(
    IDXGIFactory2* self,
    IUnknown* device,
    IUnknown* window,
    const DXGI_SWAP_CHAIN_DESC1* description,
    IDXGIOutput* output,
    IDXGISwapChain1** swapChain) {
    if (!gOriginalCreateSwapChainForCoreWindow) return E_FAIL;
    const HRESULT result = gOriginalCreateSwapChainForCoreWindow(
        self, device, window, description, output, swapChain);
    if (SUCCEEDED(result) && swapChain && *swapChain) hookSwapChain(*swapChain);
    return result;
}

HRESULT STDMETHODCALLTYPE createSwapChainForCompositionDetour(
    IDXGIFactory2* self,
    IUnknown* device,
    const DXGI_SWAP_CHAIN_DESC1* description,
    IDXGIOutput* output,
    IDXGISwapChain1** swapChain) {
    if (!gOriginalCreateSwapChainForComposition) return E_FAIL;
    const HRESULT result = gOriginalCreateSwapChainForComposition(
        self, device, description, output, swapChain);
    if (SUCCEEDED(result) && swapChain && *swapChain) hookSwapChain(*swapChain);
    return result;
}

void installFactoryHooks(IUnknown* unknown) {
    if (!unknown) return;
    IDXGIFactory* baseFactory = nullptr;
    if (SUCCEEDED(unknown->QueryInterface(
            __uuidof(IDXGIFactory),
            reinterpret_cast<void**>(&baseFactory))) && baseFactory) {
        void** vtable = *reinterpret_cast<void***>(baseFactory);
        createHook(vtable[10], reinterpret_cast<void*>(&createSwapChainDetour),
                   reinterpret_cast<void**>(&gOriginalCreateSwapChain), L"IDXGIFactory::CreateSwapChain");
        baseFactory->Release();
    }

    IDXGIFactory2* factory2 = nullptr;
    if (SUCCEEDED(unknown->QueryInterface(
            __uuidof(IDXGIFactory2),
            reinterpret_cast<void**>(&factory2))) && factory2) {
        void** vtable = *reinterpret_cast<void***>(factory2);
        createHook(vtable[15], reinterpret_cast<void*>(&createSwapChainForHwndDetour),
                   reinterpret_cast<void**>(&gOriginalCreateSwapChainForHwnd),
                   L"IDXGIFactory2::CreateSwapChainForHwnd");
        createHook(vtable[16], reinterpret_cast<void*>(&createSwapChainForCoreWindowDetour),
                   reinterpret_cast<void**>(&gOriginalCreateSwapChainForCoreWindow),
                   L"IDXGIFactory2::CreateSwapChainForCoreWindow");
        createHook(vtable[24], reinterpret_cast<void*>(&createSwapChainForCompositionDetour),
                   reinterpret_cast<void**>(&gOriginalCreateSwapChainForComposition),
                   L"IDXGIFactory2::CreateSwapChainForComposition");
        factory2->Release();
    }
}

HRESULT WINAPI createDXGIFactoryDetour(REFIID riid, void** factory) {
    if (!gOriginalCreateDXGIFactory) return E_FAIL;
    const HRESULT result = gOriginalCreateDXGIFactory(riid, factory);
    if (SUCCEEDED(result) && factory && *factory)
        installFactoryHooks(static_cast<IUnknown*>(*factory));
    return result;
}

HRESULT WINAPI createDXGIFactory1Detour(REFIID riid, void** factory) {
    if (!gOriginalCreateDXGIFactory1) return E_FAIL;
    const HRESULT result = gOriginalCreateDXGIFactory1(riid, factory);
    if (SUCCEEDED(result) && factory && *factory)
        installFactoryHooks(static_cast<IUnknown*>(*factory));
    return result;
}

HRESULT WINAPI createDXGIFactory2Detour(UINT flags, REFIID riid, void** factory) {
    if (!gOriginalCreateDXGIFactory2) return E_FAIL;
    const HRESULT result = gOriginalCreateDXGIFactory2(flags, riid, factory);
    if (SUCCEEDED(result) && factory && *factory)
        installFactoryHooks(static_cast<IUnknown*>(*factory));
    return result;
}

void recordFrame() {
    if (!gLoggedPresent.exchange(true, std::memory_order_relaxed))
        logLine(L"Observed DXGI Present; Windows frame counter is active.");
    const std::int64_t now = nowNs();
    const std::int64_t previous = gLastPresentNs.exchange(now, std::memory_order_relaxed);
    if (previous > 0 && now > previous) {
        gFrameTimeMs.store(static_cast<double>(now - previous) / 1'000'000.0,
                           std::memory_order_relaxed);
    }
    gFramesInWindow.fetch_add(1, std::memory_order_relaxed);

    std::int64_t start = gFpsWindowStartNs.load(std::memory_order_relaxed);
    if (start == 0) {
        gFpsWindowStartNs.compare_exchange_strong(start, now, std::memory_order_relaxed);
    } else if (now - start >= 1'000'000'000LL) {
        const auto frames = gFramesInWindow.exchange(0, std::memory_order_relaxed);
        const auto elapsed = now - start;
        if (elapsed > 0) {
            gFramesPerSecond.store(
                static_cast<double>(frames) * 1'000'000'000.0 / static_cast<double>(elapsed),
                std::memory_order_relaxed);
        }
        gFpsWindowStartNs.store(now, std::memory_order_relaxed);
    }
}

HRESULT STDMETHODCALLTYPE swapChainPresentDetour(
    IDXGISwapChain* self, UINT syncInterval, UINT flags) {
    if (!gOriginalPresent) return DXGI_ERROR_INVALID_CALL;
    void* primary = gPrimarySwapChain.load(std::memory_order_relaxed);
    const UINT interval = gDisableVsync.load(std::memory_order_relaxed) ? 0U : syncInterval;
    const HRESULT result = gOriginalPresent(self, interval, flags);
    if (SUCCEEDED(result) && (!primary || primary == self)) recordFrame();
    return result;
}

HRESULT STDMETHODCALLTYPE swapChainPresent1Detour(
    IDXGISwapChain1* self, UINT syncInterval, UINT flags,
    const DXGI_PRESENT_PARAMETERS* parameters) {
    if (!gOriginalPresent1) return DXGI_ERROR_INVALID_CALL;
    void* primary = gPrimarySwapChain.load(std::memory_order_relaxed);
    const UINT interval = gDisableVsync.load(std::memory_order_relaxed) ? 0U : syncInterval;
    const HRESULT result = gOriginalPresent1(self, interval, flags, parameters);
    if (SUCCEEDED(result) && (!primary || primary == self)) recordFrame();
    return result;
}

BOOL CALLBACK findGameWindowCallback(HWND window, LPARAM parameter) {
    auto* result = reinterpret_cast<HWND*>(parameter);
    if (!IsWindowVisible(window) || window == gOverlayWindow || GetWindow(window, GW_OWNER)) return TRUE;
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId != GetCurrentProcessId()) return TRUE;

    RECT rect{};
    if (!GetWindowRect(window, &rect)) return TRUE;
    const auto width = rect.right - rect.left;
    const auto height = rect.bottom - rect.top;
    if (width < 320 || height < 240) return TRUE;

    if (!*result) *result = window;
    else {
        RECT current{};
        if (GetWindowRect(*result, &current)) {
            const auto currentArea = (current.right - current.left) *
                                     (current.bottom - current.top);
            const auto candidateArea = width * height;
            if (candidateArea > currentArea) *result = window;
        }
    }
    return TRUE;
}

void refreshHudText() {
    std::wostringstream text;
    text.setf(std::ios::fixed);
    text.precision(1);
    text << L"Sodium+ v1   " << gFramesPerSecond.load(std::memory_order_relaxed)
         << L" FPS   " << gFrameTimeMs.load(std::memory_order_relaxed) << L" ms"
         << (gFrameLimitRemoved.load(std::memory_order_relaxed)
             ? L"   RD cap: off" : L"   RD cap: active");
    if (gHudShowStateStats.load(std::memory_order_relaxed)) {
        const auto pso = gSkippedPipelineStateCalls.load(std::memory_order_relaxed);
        const auto root = gSkippedRootSignatureCalls.load(std::memory_order_relaxed);
        const auto topology = gSkippedTopologyCalls.load(std::memory_order_relaxed);
        const auto viewports = gSkippedViewportCalls.load(std::memory_order_relaxed);
        const auto scissors = gSkippedScissorCalls.load(std::memory_order_relaxed);
        const auto blend = gSkippedBlendFactorCalls.load(std::memory_order_relaxed);
        const auto stencil = gSkippedStencilCalls.load(std::memory_order_relaxed);
        const auto heaps = gSkippedDescriptorHeapCalls.load(std::memory_order_relaxed);
        text << L"   D3D skips P/R/T/V/S/B/St/H: "
             << pso << L"/" << root << L"/" << topology << L"/"
             << viewports << L"/" << scissors << L"/" << blend << L"/"
             << stencil << L"/" << heaps;
    }
    std::lock_guard lock(gHudTextMutex);
    gHudText = text.str();
}

LRESULT CALLBACK overlayWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT rect{};
        GetClientRect(window, &rect);
        HBRUSH keyBrush = CreateSolidBrush(RGB(255, 0, 255));
        FillRect(dc, &rect, keyBrush);
        DeleteObject(keyBrush);

        HBRUSH panelBrush = CreateSolidBrush(RGB(17, 22, 27));
        HPEN panelPen = CreatePen(PS_SOLID, 1, RGB(17, 22, 27));
        auto oldBrush = SelectObject(dc, panelBrush);
        auto oldPen = SelectObject(dc, panelPen);
        RoundRect(dc, 0, 0, rect.right - 1, rect.bottom - 1, 12, 12);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(panelBrush);
        DeleteObject(panelPen);

        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(132, 255, 108));
        HFONT font = CreateFontW(
            20, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        auto oldFont = SelectObject(dc, font);
        std::wstring text;
        {
            std::lock_guard lock(gHudTextMutex);
            text = gHudText;
        }
        RECT textRect{12, 0, rect.right - 10, rect.bottom};
        DrawTextW(dc, text.c_str(), -1, &textRect, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        SelectObject(dc, oldFont);
        DeleteObject(font);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

DWORD WINAPI overlayThreadProc(void*) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = overlayWindowProc;
    windowClass.hInstance = gModule;
    windowClass.lpszClassName = L"SodiumPlusHudOverlay";
    RegisterClassExW(&windowClass);

    gOverlayWindow = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        windowClass.lpszClassName, L"Sodium+ HUD", WS_POPUP,
        0, 0, 640, 48, nullptr, nullptr, gModule, nullptr);

    if (!gOverlayWindow) {
        logLine(L"HUD overlay window could not be created.");
        return 0;
    }

    SetLayeredWindowAttributes(gOverlayWindow, RGB(255, 0, 255), 225,
                               LWA_COLORKEY | LWA_ALPHA);

    auto lastRefresh = std::chrono::steady_clock::now();
    MSG message{};
    while (gRunning.load(std::memory_order_relaxed)) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                gRunning.store(false, std::memory_order_relaxed);
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        const bool enabled = gHudEnabled.load(std::memory_order_relaxed);
        HWND gameWindow = nullptr;
        if (enabled) EnumWindows(findGameWindowCallback, reinterpret_cast<LPARAM>(&gameWindow));

        if (enabled && gameWindow) {
            RECT rect{};
            if (GetWindowRect(gameWindow, &rect)) {
                SetWindowPos(gOverlayWindow, HWND_TOPMOST,
                    rect.left + 14, rect.top + 38, 640, 48,
                    SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        } else {
            ShowWindow(gOverlayWindow, SW_HIDE);
        }

        const auto now = std::chrono::steady_clock::now();
        const int refresh = gHudRefreshMs.load(std::memory_order_relaxed);
        if (enabled && now - lastRefresh >= std::chrono::milliseconds(refresh)) {
            refreshHudText();
            InvalidateRect(gOverlayWindow, nullptr, FALSE);
            lastRefresh = now;
        }

        MsgWaitForMultipleObjects(0, nullptr, FALSE, 40, QS_ALLINPUT);
    }

    if (gOverlayWindow) {
        DestroyWindow(gOverlayWindow);
        gOverlayWindow = nullptr;
    }
    UnregisterClassW(windowClass.lpszClassName, gModule);
    return 0;
}

void installModuleHooks() {
    const auto initStatus = MH_Initialize();
    if (initStatus != MH_OK && initStatus != MH_ERROR_ALREADY_INITIALIZED) {
        logLine(L"MinHook initialization failed; no graphics hooks were installed.");
        return;
    }

    HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
    if (!d3d12) d3d12 = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (d3d12) {
        auto target = reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12CreateDevice"));
        createHook(target, reinterpret_cast<void*>(&d3d12CreateDeviceDetour),
                   reinterpret_cast<void**>(&gOriginalD3D12CreateDevice), L"D3D12CreateDevice");
    } else {
        logLine(L"d3d12.dll was not found; D3D12 state culling is unavailable.");
    }

    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    if (!dxgi) dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dxgi) {
        createHook(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory")),
                   reinterpret_cast<void*>(&createDXGIFactoryDetour),
                   reinterpret_cast<void**>(&gOriginalCreateDXGIFactory), L"CreateDXGIFactory");
        createHook(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")),
                   reinterpret_cast<void*>(&createDXGIFactory1Detour),
                   reinterpret_cast<void**>(&gOriginalCreateDXGIFactory1), L"CreateDXGIFactory1");
        createHook(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory2")),
                   reinterpret_cast<void*>(&createDXGIFactory2Detour),
                   reinterpret_cast<void**>(&gOriginalCreateDXGIFactory2), L"CreateDXGIFactory2");
    } else {
        logLine(L"dxgi.dll was not found; FPS and VSync hooks are unavailable.");
    }
}

DWORD WINAPI initializeThreadProc(void*) {
    // Renderer hooks are installed synchronously by SodiumPlusStart on the
    // LeviLamina load() thread. This worker owns only the overlay and polling.
    gOverlayThread = CreateThread(nullptr, 0, overlayThreadProc, nullptr, 0, nullptr);
    if (!gOverlayThread) logLine(L"HUD overlay thread could not be started.");

    auto lastConfigRead = std::chrono::steady_clock::now();
    while (gRunning.load(std::memory_order_relaxed)) {
        std::this_thread::sleep_for(250ms);
        const auto now = std::chrono::steady_clock::now();
        if (now - lastConfigRead >= 1s) {
            const bool wasArke = gArkeDetected.load(std::memory_order_relaxed);
            const bool isArke = detectArkeFolder();
            if (wasArke != isArke) {
                gArkeDetected.store(isArke, std::memory_order_relaxed);
                if (isArke) logLine(L"Arke detected; D3D12 state-call suppression disabled.");
            }
            reloadConfig();
            lastConfigRead = now;
        }
    }
    return 0;
}

} // namespace


bool SodiumPlusStart(
    const std::filesystem::path& modDirectory,
    const std::filesystem::path& configDirectory,
    void* moduleHandle
) {
    std::lock_guard lifecycleLock(gLifecycleMutex);
    if (gRunning.load(std::memory_order_relaxed)) return true;
    if (!moduleHandle) return false;

    gModule = static_cast<HMODULE>(moduleHandle);
    gModDirectory = modDirectory;
    gConfigDirectory = configDirectory.empty() ? (modDirectory / L"config") : configDirectory;
    gConfigPath = gConfigDirectory / L"config.toml";
    gLegacyConfigPath = gConfigDirectory / L"config.ini";
    gLogPath = gConfigDirectory / L"SodiumPlus.log";
    gOverlayWindow = nullptr;
    gOverlayThread = nullptr;
    gWorkerThread = nullptr;

    std::error_code ec;
    std::filesystem::create_directories(gConfigDirectory, ec);
    if (ec) return false;

    gRunning.store(true, std::memory_order_relaxed);

    // Install D3D12/DXGI entry-point hooks before returning from LeviLamina's
    // load() callback. Deferring this work to a new worker thread could lose a
    // scheduling race with Bedrock's renderer and D3D12 device initialization.
    logLine(L"Sodium+ v1 LeviLamina Windows x64 client loading; arming graphics hooks synchronously.");
    writeDefaultConfig();
    scanWindowsPerformanceProfile();

    const bool arke = detectArkeFolder();
    gArkeDetected.store(arke, std::memory_order_relaxed);
    if (arke) logLine(L"Arke detected beside Sodium+; redundant D3D12 state-call suppression is disabled.");

    reloadConfig();
    installModuleHooks();

    const int framePacingHookStatus = SodiumPlusRendererUpdateHook::hook(true);
    const bool framePacingHookReady = framePacingHookStatus == 0;
    gFramePacingHookReady.store(framePacingHookReady, std::memory_order_relaxed);
    if (framePacingHookReady) {
        logLine(L"RenderDragon frame-pacing hook installed before renderer startup.");
    } else {
        logLine(L"RenderDragon frame-pacing hook unavailable; internal FPS cap remains unchanged.");
    }

    // Start the non-render-critical overlay/config worker only after hooks exist.
    gWorkerThread = CreateThread(nullptr, 0, initializeThreadProc, nullptr, 0, nullptr);
    if (!gWorkerThread) {
        gRunning.store(false, std::memory_order_relaxed);
        {
            std::lock_guard hookLock(gHookMutex);
            for (void* target : gInstalledHookTargets) {
                MH_DisableHook(target);
                MH_RemoveHook(target);
            }
            gInstalledHookTargets.clear();
        }
        clearCommandStateCache();
        if (framePacingHookReady) SodiumPlusRendererUpdateHook::unhook(true);
        gFramePacingHookReady.store(false, std::memory_order_relaxed);
        return false;
    }
    return true;
}

bool SodiumPlusStop() {
    std::lock_guard lifecycleLock(gLifecycleMutex);
    gRunning.store(false, std::memory_order_relaxed);
    restoreRenderDragonFrameLimit();
    if (gFramePacingHookReady.exchange(false, std::memory_order_relaxed)) {
        SodiumPlusRendererUpdateHook::unhook(true);
    }

    if (gWorkerThread) {
        WaitForSingleObject(gWorkerThread, INFINITE);
        CloseHandle(gWorkerThread);
        gWorkerThread = nullptr;
    }
    if (gOverlayThread) {
        WaitForSingleObject(gOverlayThread, INFINITE);
        CloseHandle(gOverlayThread);
        gOverlayThread = nullptr;
    }

    // Remove only Sodium+'s hooks; preserve MinHook hooks from other LeviLamina mods.
    {
        std::lock_guard hookLock(gHookMutex);
        for (void* target : gInstalledHookTargets) {
            MH_DisableHook(target);
            MH_RemoveHook(target);
        }
        gInstalledHookTargets.clear();
    }
    clearCommandStateCache();
    gPrimarySwapChain.store(nullptr, std::memory_order_relaxed);
    gOriginalD3D12CreateDevice = nullptr;
    gOriginalCreateDXGIFactory = nullptr;
    gOriginalCreateDXGIFactory1 = nullptr;
    gOriginalCreateDXGIFactory2 = nullptr;
    gOriginalCreateCommandList = nullptr;
    gOriginalCommandListReset = nullptr;
    gOriginalCommandListClearState = nullptr;
    gOriginalSetPipelineState = nullptr;
    gOriginalSetGraphicsRootSignature = nullptr;
    gOriginalSetPrimitiveTopology = nullptr;
    gOriginalSetViewports = nullptr;
    gOriginalSetScissorRects = nullptr;
    gOriginalSetBlendFactor = nullptr;
    gOriginalSetStencilReference = nullptr;
    gOriginalSetDescriptorHeaps = nullptr;
    gOriginalCreateSwapChain = nullptr;
    gOriginalCreateSwapChainForHwnd = nullptr;
    gOriginalCreateSwapChainForCoreWindow = nullptr;
    gOriginalCreateSwapChainForComposition = nullptr;
    gOriginalPresent = nullptr;
    gOriginalPresent1 = nullptr;
    return true;
}
