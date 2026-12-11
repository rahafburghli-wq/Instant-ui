#include <windows.h>
#include <d3d12.h>
#include <dxgi1_2.h>
#include <MinHook.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <chrono>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>

namespace {

using namespace std::chrono_literals;

HMODULE gModule = nullptr;
std::filesystem::path gModDirectory;
std::filesystem::path gConfigPath;
std::filesystem::path gLogPath;

std::atomic<bool> gRunning{true};
std::atomic<bool> gDisableVsync{false};
std::atomic<bool> gSkipPipelineState{false};
std::atomic<bool> gSkipRootSignature{false};
std::atomic<bool> gAutoOptimize{true};
std::atomic<bool> gManualHudUiOverride{false};
std::atomic<bool> gManualVsyncOverride{false};
std::atomic<bool> gHudEnabled{false};
std::atomic<bool> gHudShowStateStats{false};
std::atomic<int> gHudRefreshMs{500};
std::atomic<bool> gArkeDetected{false};
std::atomic<std::uint64_t> gTotalPhysicalMemory{0};
std::atomic<DWORD> gLogicalProcessorCount{0};
enum class PerformanceTier { Unknown, Conservative, Balanced, High };
std::atomic<PerformanceTier> gPerformanceTier{PerformanceTier::Unknown};

std::mutex gLogMutex;
std::mutex gHookMutex;
std::shared_mutex gCommandStateMutex;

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
std::unordered_map<ID3D12GraphicsCommandList*, CommandState> gCommandStates;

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

HWND gOverlayWindow = nullptr;
std::mutex gHudTextMutex;
std::wstring gHudText = L"Sodium+ 2.1.0 | Waiting for frames";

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
    if (std::filesystem::exists(gConfigPath, ec)) return;
    std::wofstream file(gConfigPath);
    if (!file) {
        logLine(L"Could not create config.ini.");
        return;
    }
    file << L"# Sodium+ Windows GDK settings. Close Minecraft before editing.\n"
         << L"# Automatic mode scans RAM and logical CPU count.\n"
         << L"auto_optimize=1\n"
         << L"hud_ui_manual_override=0\n"
         << L"optimize_hud_ui_state_calls=1\n"
         << L"vsync_manual_override=0\n"
         << L"disable_vsync=0\n"
         << L"hud_enabled=0\n"
         << L"hud_show_state_stats=0\n"
         << L"hud_refresh_ms=500\n";
}

void clearCommandStateCache() {
    std::unique_lock stateLock(gCommandStateMutex);
    gCommandStates.clear();
}

void reloadConfig() {
    writeDefaultConfig();
    std::wifstream file(gConfigPath);
    if (!file) return;

    const bool previousSkipPipeline = gSkipPipelineState.load(std::memory_order_relaxed);
    const bool previousSkipRoot = gSkipRootSignature.load(std::memory_order_relaxed);

    bool autoOptimize = gAutoOptimize.load(std::memory_order_relaxed);
    bool manualHudUiOverride = gManualHudUiOverride.load(std::memory_order_relaxed);
    bool manualVsyncOverride = gManualVsyncOverride.load(std::memory_order_relaxed);
    bool hudUiOptimization = previousSkipPipeline && previousSkipRoot;
    bool disableVsync = gDisableVsync.load(std::memory_order_relaxed);
    bool hudEnabled = gHudEnabled.load(std::memory_order_relaxed);
    bool hudShowStateStats = gHudShowStateStats.load(std::memory_order_relaxed);
    int refresh = gHudRefreshMs.load(std::memory_order_relaxed);

    bool sawHudUiSetting = false;
    bool sawVsyncSetting = false;
    bool sawHudUiManualSetting = false;
    bool sawVsyncManualSetting = false;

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
        }
        // Backward compatibility with the first Windows preview config.
        else if (key == L"skip_redundant_pipeline_state") {
            hudUiOptimization = parseBool(value, hudUiOptimization);
            sawHudUiSetting = true;
        } else if (key == L"skip_redundant_root_signature") {
            hudUiOptimization = parseBool(value, hudUiOptimization);
            sawHudUiSetting = true;
        } else if (key == L"hud_enabled") hudEnabled = parseBool(value, hudEnabled);
        else if (key == L"hud_show_state_stats") hudShowStateStats = parseBool(value, hudShowStateStats);
        else if (key == L"hud_refresh_ms") {
            try { refresh = std::clamp(std::stoi(value), 250, 2000); } catch (...) {}
        }
    }

    // Older configs had an explicit setting but no separate manual-override flag.
    if (!sawHudUiManualSetting && sawHudUiSetting) manualHudUiOverride = true;
    if (!sawVsyncManualSetting && sawVsyncSetting) manualVsyncOverride = true;

    const PerformanceTier tier = gPerformanceTier.load(std::memory_order_relaxed);
    const bool tierSupportsStateCaching =
        tier == PerformanceTier::Balanced || tier == PerformanceTier::High;
    const bool requestedHudOptimization = manualHudUiOverride
        ? hudUiOptimization
        : (autoOptimize && tierSupportsStateCaching);
    const bool requestedDisableVsync = manualVsyncOverride
        ? disableVsync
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
    gSkipPipelineState.store(effectiveSkipPipeline, std::memory_order_relaxed);
    gSkipRootSignature.store(effectiveSkipRoot, std::memory_order_relaxed);
    gHudEnabled.store(hudEnabled, std::memory_order_relaxed);
    gHudShowStateStats.store(hudShowStateStats, std::memory_order_relaxed);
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
        logLine(std::wstring(L"Could not enable hook: ") + label + L".");
        return false;
    }
    logLine(std::wstring(L"Hook installed: ") + label + L".");
    return true;
}

CommandState readCommandState(ID3D12GraphicsCommandList* list) {
    std::shared_lock lock(gCommandStateMutex);
    const auto it = gCommandStates.find(list);
    return it == gCommandStates.end() ? CommandState{} : it->second;
}

void updatePipelineState(ID3D12GraphicsCommandList* list, ID3D12PipelineState* pipeline) {
    std::unique_lock lock(gCommandStateMutex);
    auto& state = gCommandStates[list];
    state.pipelineState = pipeline;
    state.pipelineKnown = true;
}

void updateRootSignature(ID3D12GraphicsCommandList* list, ID3D12RootSignature* root) {
    std::unique_lock lock(gCommandStateMutex);
    auto& state = gCommandStates[list];
    state.graphicsRootSignature = root;
    state.rootSignatureKnown = true;
}

void resetCommandState(ID3D12GraphicsCommandList* list, ID3D12PipelineState* pipeline) {
    std::unique_lock lock(gCommandStateMutex);
    auto& state = gCommandStates[list];
    state.pipelineState = pipeline;
    state.graphicsRootSignature = nullptr;
    state.pipelineKnown = true;
    state.rootSignatureKnown = true;
}

HRESULT STDMETHODCALLTYPE commandListResetDetour(
    ID3D12GraphicsCommandList* self,
    ID3D12CommandAllocator* allocator,
    ID3D12PipelineState* initialState) {
    const auto original = gOriginalCommandListReset;
    if (!original) return E_FAIL;
    const HRESULT result = original(self, allocator, initialState);
    if (SUCCEEDED(result) &&
        (gSkipPipelineState.load(std::memory_order_relaxed) ||
         gSkipRootSignature.load(std::memory_order_relaxed))) {
        resetCommandState(self, initialState);
    }
    return result;
}

void STDMETHODCALLTYPE commandListClearStateDetour(
    ID3D12GraphicsCommandList* self,
    ID3D12PipelineState* pipelineState) {
    const auto original = gOriginalCommandListClearState;
    if (!original) return;
    original(self, pipelineState);
    if (gSkipPipelineState.load(std::memory_order_relaxed) ||
        gSkipRootSignature.load(std::memory_order_relaxed)) {
        resetCommandState(self, pipelineState);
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
    const auto state = readCommandState(self);
    if (state.pipelineKnown && state.pipelineState == pipelineState) return;
    original(self, pipelineState);
    updatePipelineState(self, pipelineState);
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
    const auto state = readCommandState(self);
    if (state.rootSignatureKnown && state.graphicsRootSignature == rootSignature) return;
    original(self, rootSignature);
    updateRootSignature(self, rootSignature);
}

void installCommandListHooks(ID3D12GraphicsCommandList* list,
                             ID3D12PipelineState* initialState) {
    if (!list) return;
    void** vtable = *reinterpret_cast<void***>(list);

    // ID3D12GraphicsCommandList inherits IUnknown, ID3D12Object,
    // ID3D12DeviceChild and ID3D12CommandList. These inherited method
    // positions are fixed by the Windows SDK interface declaration.
    createHook(vtable[10], reinterpret_cast<void*>(&commandListResetDetour),
               reinterpret_cast<void**>(&gOriginalCommandListReset), L"ID3D12GraphicsCommandList::Reset");
    createHook(vtable[11], reinterpret_cast<void*>(&commandListClearStateDetour),
               reinterpret_cast<void**>(&gOriginalCommandListClearState), L"ID3D12GraphicsCommandList::ClearState");
    createHook(vtable[25], reinterpret_cast<void*>(&setPipelineStateDetour),
               reinterpret_cast<void**>(&gOriginalSetPipelineState), L"ID3D12GraphicsCommandList::SetPipelineState");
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
    text << L"Sodium+ 2.1.0   " << gFramesPerSecond.load(std::memory_order_relaxed)
         << L" FPS   " << gFrameTimeMs.load(std::memory_order_relaxed) << L" ms";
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
        0, 0, 330, 48, nullptr, nullptr, gModule, nullptr);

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
                    rect.left + 14, rect.top + 38, 330, 48,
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
    wchar_t modulePath[32768]{};
    const DWORD length = GetModuleFileNameW(gModule, modulePath, static_cast<DWORD>(std::size(modulePath)));
    if (length == 0 || length >= std::size(modulePath)) return 0;

    const std::filesystem::path fullPath(modulePath);
    gModDirectory = fullPath.parent_path();
    gConfigPath = gModDirectory / L"config.ini";
    gLogPath = gModDirectory / L"SodiumPlus.log";

    logLine(L"Sodium+ Windows GDK x64 loaded.");
    writeDefaultConfig();

    const bool arke = detectArkeFolder();
    gArkeDetected.store(arke, std::memory_order_relaxed);
    if (arke) logLine(L"Arke detected beside Sodium+; redundant D3D12 state-call suppression is disabled.");

    reloadConfig();
    installModuleHooks();

    HANDLE overlayThread = CreateThread(nullptr, 0, overlayThreadProc, nullptr, 0, nullptr);
    if (overlayThread) CloseHandle(overlayThread);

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

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        gModule = instance;
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(nullptr, 0, initializeThreadProc, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    } else if (reason == DLL_PROCESS_DETACH) {
        gRunning.store(false, std::memory_order_relaxed);
    }
    return TRUE;
}
