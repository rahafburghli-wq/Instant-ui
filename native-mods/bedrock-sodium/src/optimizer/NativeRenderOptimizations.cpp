#include "optimizer/NativeRenderOptimizations.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cmath>
#include <initializer_list>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include <elf.h>
#include <link.h>
#include <sys/uio.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <pl/memory/Hook.hpp>

namespace bedrock_sodium::native_render {
namespace {

constexpr std::array<unsigned char, 20> kSupportedBuildId{
    0xc4, 0x9c, 0xfa, 0x3e, 0x05, 0x86, 0x91, 0x04, 0xc8, 0x91,
    0x54, 0x06, 0xb8, 0x86, 0x59, 0x45, 0xb9, 0xd9, 0xc8, 0xa7
};

struct Range {
    uintptr_t begin{};
    std::size_t size{};
};

bool contains(Range range, uintptr_t address, std::size_t size) noexcept {
    return address >= range.begin && address - range.begin <= range.size &&
           size <= range.size - (address - range.begin);
}

struct GameImage {
    uintptr_t base{};
    Range relro{};
    std::array<Range, 32> readable{};
    std::array<Range, 32> executable{};
    unsigned readableCount{};
    unsigned executableCount{};
    bool found{};
    bool buildIdPresent{};
    bool buildIdMatches{};

    bool isReadable(uintptr_t address, std::size_t size) const noexcept {
        for (unsigned i = 0; i < readableCount; ++i) {
            if (contains(readable[i], address, size)) return true;
        }
        return false;
    }
    bool isExecutable(uintptr_t address, std::size_t size = 4) const noexcept {
        for (unsigned i = 0; i < executableCount; ++i) {
            if (contains(executable[i], address, size)) return true;
        }
        return false;
    }
};

bool readBytes(const void *base, std::size_t offset, void *out,
               std::size_t bytes) noexcept {
    const auto address = reinterpret_cast<uintptr_t>(base) & 0x00ffffffffffffffULL;
    if (!address || !out || !bytes ||
        offset > 0x00ffffffffffffffULL - address ||
        bytes > 0x00ffffffffffffffULL - address - offset) return false;
#if defined(SYS_process_vm_readv)
    iovec local{out, bytes};
    iovec remote{reinterpret_cast<void *>(address + offset), bytes};
    return syscall(SYS_process_vm_readv, getpid(), &local, 1, &remote, 1, 0) ==
           static_cast<long>(bytes);
#else
    return false;
#endif
}

template <typename T>
bool readMemory(const void *base, std::size_t offset, T &out) noexcept {
    return readBytes(base, offset, &out, sizeof(T));
}

int inspectGameImage(dl_phdr_info *info, std::size_t, void *opaque) {
    if (!info || !info->dlpi_name) return 0;
    std::string_view path(info->dlpi_name);
    const auto slash = path.find_last_of('/');
    const auto filename = path.substr(slash == std::string_view::npos ? 0 : slash + 1);
    if (filename != "libminecraftpe.so") return 0;

    auto &image = *static_cast<GameImage *>(opaque);
    image.found = true;
    image.base = static_cast<uintptr_t>(info->dlpi_addr);

    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const auto &segment = info->dlpi_phdr[i];
        const Range memory{
            image.base + static_cast<uintptr_t>(segment.p_vaddr),
            static_cast<std::size_t>(segment.p_memsz)
        };
        if (segment.p_type == PT_GNU_RELRO) image.relro = memory;
        if (segment.p_type == PT_LOAD && (segment.p_flags & PF_R) && memory.size &&
            image.readableCount < image.readable.size()) {
            image.readable[image.readableCount++] = memory;
        }
        if (segment.p_type == PT_LOAD && (segment.p_flags & PF_X) && memory.size &&
            image.executableCount < image.executable.size()) {
            image.executable[image.executableCount++] = memory;
        }
    }
    bool relroReadable = false;
    for (unsigned i = 0; i < image.readableCount; ++i) {
        if (contains(image.readable[i], image.relro.begin, image.relro.size)) {
            relroReadable = true;
            break;
        }
    }
    if (!relroReadable || image.relro.size > 128ull * 1024 * 1024 ||
        image.relro.begin % alignof(uintptr_t) != 0) {
        image.relro = {};
    }

    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const auto &noteSegment = info->dlpi_phdr[i];
        if (noteSegment.p_type != PT_NOTE || noteSegment.p_filesz > 65536) continue;

        const uintptr_t noteAddress = image.base + static_cast<uintptr_t>(noteSegment.p_vaddr);
        const std::size_t noteSize = static_cast<std::size_t>(noteSegment.p_filesz);
        bool readable = false;
        readable = image.isReadable(noteAddress, noteSize);
        if (!readable) continue;

        const auto *bytes = reinterpret_cast<const unsigned char *>(noteAddress);
        std::size_t offset = 0;
        while (offset + 12 <= noteSize) {
            uint32_t nameSize = 0, descSize = 0, type = 0;
            std::memcpy(&nameSize, bytes + offset, 4);
            std::memcpy(&descSize, bytes + offset + 4, 4);
            std::memcpy(&type, bytes + offset + 8, 4);
            offset += 12;

            if (nameSize > noteSize - offset) break;
            const std::size_t alignedName = (static_cast<std::size_t>(nameSize) + 3u) & ~std::size_t(3u);
            if (alignedName > noteSize - offset) break;
            const auto *name = bytes + offset;
            offset += alignedName;

            if (descSize > noteSize - offset) break;
            const std::size_t alignedDesc = (static_cast<std::size_t>(descSize) + 3u) & ~std::size_t(3u);
            if (alignedDesc > noteSize - offset) break;

            if (type == NT_GNU_BUILD_ID && nameSize == 4 &&
                std::memcmp(name, "GNU", 4) == 0) {
                image.buildIdPresent = true;
                image.buildIdMatches = descSize == kSupportedBuildId.size() &&
                    std::memcmp(bytes + offset, kSupportedBuildId.data(),
                                kSupportedBuildId.size()) == 0;
                return 1;
            }
            offset += alignedDesc;
        }
    }
    return 1;
}

bool readInstruction(const GameImage &image, uintptr_t address, uint32_t &value) noexcept {
    if (!image.isExecutable(address, sizeof(value))) return false;
    std::memcpy(&value, reinterpret_cast<const void *>(address), sizeof(value));
    return true;
}

template <std::size_t N>
bool wordsAt(const GameImage &image, uintptr_t address,
             const uint32_t (&words)[N]) noexcept {
    if (!image.isExecutable(address, sizeof(words))) return false;
    for (std::size_t i = 0; i < N; ++i) {
        uint32_t actual = 0;
        if (!readInstruction(image, address + i * sizeof(uint32_t), actual) ||
            actual != words[i]) return false;
    }
    return true;
}

uintptr_t branchTarget(uintptr_t pc, uint32_t instruction) noexcept {
    if ((instruction & 0xfc000000u) != 0x94000000u) return 0;
    const uint32_t raw = instruction & 0x03ffffffu;
    const int64_t displacement = (raw & 0x02000000u)
        ? static_cast<int64_t>(raw) - 0x04000000LL
        : static_cast<int64_t>(raw);
    return static_cast<uintptr_t>(static_cast<int64_t>(pc) + displacement * 4);
}

bool branchAtTargets(const GameImage &image, uintptr_t address,
                     uintptr_t target) noexcept {
    uint32_t instruction = 0;
    return readInstruction(image, address, instruction) &&
           branchTarget(address, instruction) == target;
}

uintptr_t addressPair(uintptr_t pc, uint32_t adrp, uint32_t add) noexcept {
    if ((adrp & 0x9f000000u) != 0x90000000u ||
        (add & 0xffc00000u) != 0x91000000u ||
        ((add >> 5) & 31u) != (adrp & 31u) ||
        (adrp & 31u) == 31u) return 0;
    const uint32_t immediate = ((adrp >> 29) & 3u) |
                               (((adrp >> 5) & 0x7ffffu) << 2);
    const int64_t pages = immediate >= 0x100000u
        ? static_cast<int64_t>(immediate) - 0x200000LL
        : static_cast<int64_t>(immediate);
    return static_cast<uintptr_t>(
        static_cast<int64_t>(pc & ~uintptr_t(4095)) + pages * 4096 +
        ((add >> 10) & 4095u));
}

template <typename Function>
bool installHook(pl::memory::HookHandle &handle, uintptr_t target,
                 Function replacement, Function &original) {
    if (!target || original) return false;
    handle = pl::memory::HookHandle(
        reinterpret_cast<void *>(target),
        reinterpret_cast<void *>(replacement),
        reinterpret_cast<void **>(&original));
    return handle.installed() && original != nullptr;
}

GameImage gImage{};
std::string gStatus{"Native rendering optimizations have not been initialized."};
std::atomic<bool> gRuntimeEnabled{false};
std::atomic<bool> gChunkRequested{true};
std::atomic<bool> gBeaconRequested{true};
std::atomic<bool> gTerrainRequested{false};
std::atomic<bool> gChunkQuarantined{false};
std::atomic<std::uint64_t> gPerspectiveSelectorSwitches{0};
std::atomic<uintptr_t> gVerifiedCullerObject0{0};
std::atomic<uintptr_t> gVerifiedCullerObject1{0};

template <unsigned Index>
std::atomic<uintptr_t> &verifiedCullerObject() noexcept {
    if constexpr (Index == 0) return gVerifiedCullerObject0;
    else return gVerifiedCullerObject1;
}

using SelectCuller = void (*)(void *, uint8_t);
SelectCuller gOriginalSelect0{};
SelectCuller gOriginalSelect1{};
pl::memory::HookHandle gChunkHook0;
pl::memory::HookHandle gChunkHook1;
uintptr_t gPerspectiveTable{};
uintptr_t gManhattanTable{};

bool cullerState(void *self, uint8_t &mode, uintptr_t &table) noexcept {
    std::array<unsigned char, 17> fields{};
    void *object = nullptr;
    if (!self || !readMemory(self, 0x988, fields)) return false;
    std::memcpy(&object, fields.data(), sizeof(object));
    mode = fields[16];
    return object && readMemory(object, 0, table);
}

template <unsigned Index>
void selectCullerDetour(void *self, uint8_t mode) {
    const auto original = Index == 0 ? gOriginalSelect0 : gOriginalSelect1;
    if (!original) return;
    const bool apply = gRuntimeEnabled.load(std::memory_order_relaxed) &&
        gChunkRequested.load(std::memory_order_relaxed) &&
        !gChunkQuarantined.load(std::memory_order_relaxed) && self && mode == 3;
    if (!apply) {
        original(self, mode);
        return;
    }

    const uintptr_t selfAddress = reinterpret_cast<uintptr_t>(self);
    const bool previouslyVerified =
        verifiedCullerObject<Index>().load(std::memory_order_acquire) == selfAddress;

    original(self, 1);

    // process_vm_readv is used for the first state check on each selector
    // object only. Repeating those syscalls for every selector call would add
    // avoidable CPU overhead to the hot path.
    if (!previouslyVerified) {
        uint8_t actual = 255;
        uintptr_t table = 0;
        if (!cullerState(self, actual, table) ||
            actual != 1 || table != gPerspectiveTable) {
            // If the engine does not confirm the requested native selector,
            // stop changing later calls rather than repeatedly forcing an
            // uncertain state.
            original(self, 3); // Restore the engine's original selector on verification failure.
            gChunkQuarantined.store(true, std::memory_order_release);
            return;
        }
        verifiedCullerObject<Index>().store(selfAddress, std::memory_order_release);
    }

    if (!gChunkQuarantined.load(std::memory_order_acquire)) {
        gPerspectiveSelectorSwitches.fetch_add(1, std::memory_order_relaxed);
    }
}

bool installChunkCulling() {
    constexpr uint32_t selector[] = {
        0xd101c3ff,0xa9037bfd,0xf90023f7,0xa90557f6,
        0xa9064ff4,0x9100c3fd,0xd53bd057,0xaa0003f3
    };
    constexpr uint32_t factory[] = {
        0xd101c3ff,0xa9027bfd,0xa90367fa,0xa9045ff8,0xa90557f6,0xa9064ff4,
        0x910083fd,0xd53bd05a,0x12001c28,0xaa0403f6,0xf9401749,0xaa0303f5,
        0xaa0203f8,0xaa0003f3,0x7100091f,0xf81f83a9,0x5400038c,0x34000688,
        0x7100051f,0x54000d00,0x7100091f,0x54000c01
    };

    const uintptr_t first = gImage.base + 0xad596c0;
    const uintptr_t second = gImage.base + 0xad79040;
    const uintptr_t factoryAddress = gImage.base + 0xad59934;
    if (!wordsAt(gImage, first, selector) ||
        !wordsAt(gImage, second, selector) ||
        !wordsAt(gImage, factoryAddress, factory) ||
        !gImage.isExecutable(first, 0x1c0) ||
        !gImage.isExecutable(second, 0x1c0) ||
        !gImage.isExecutable(factoryAddress, 0x588)) return false;

    uint32_t firstRole = 0, secondRole = 0, firstContext = 0, secondContext = 0;
    if (!readInstruction(gImage, first + 0x7c, firstRole) ||
        !readInstruction(gImage, second + 0x7c, secondRole) ||
        !readInstruction(gImage, first + 0x110, firstContext) ||
        !readInstruction(gImage, second + 0x110, secondContext) ||
        firstRole != 0x39407114 || secondRole != 0x39407514 ||
        firstContext != 0xf944c268 || secondContext != 0xf946e268) return false;

    for (const uintptr_t selectorAddress : {first, second}) {
        uint32_t v = 0;
        constexpr std::array<std::pair<uintptr_t, uint32_t>, 11> checks{{
            {0xd4,0x39666268},{0xd8,0x6b34011f},{0x118,0x911a8104},
            {0x11c,0x2a1403e1},{0x120,0xaa1603e2},{0x124,0xaa1503e3},
            {0x13c,0x3d800100},{0x1a8,0x39266274},{0x1bc,0x39266668},
            {0x138,0x3d826260},{0x1b4,0x52800028}
        }};
        for (const auto &[offset, expected] : checks) {
            if (!readInstruction(gImage, selectorAddress + offset, v) || v != expected) return false;
        }
        uint32_t call = 0;
        if (!readInstruction(gImage, selectorAddress + 0x128, call) ||
            branchTarget(selectorAddress + 0x128, call) != factoryAddress) return false;
        if (!readInstruction(gImage, selectorAddress + 0x1ac, call) ||
            !gImage.isExecutable(branchTarget(selectorAddress + 0x1ac, call))) return false;
    }

    uint32_t check = 0;
    if (!readInstruction(gImage, factoryAddress + 0xb0, check) || check != 0x71000d1f ||
        !readInstruction(gImage, factoryAddress + 0xb4, check) || check != 0x540006a0 ||
        !readInstruction(gImage, factoryAddress + 0x584, check) || check != 0xf90002e8) return false;

    uint32_t a0=0,a1=0,b0=0,b1=0;
    if (!readInstruction(gImage, factoryAddress + 0x57c, a0) ||
        !readInstruction(gImage, factoryAddress + 0x580, a1) ||
        !readInstruction(gImage, factoryAddress + 0x2cc, b0) ||
        !readInstruction(gImage, factoryAddress + 0x2d0, b1)) return false;
    const uintptr_t perspective = addressPair(factoryAddress + 0x57c, a0, a1);
    const uintptr_t manhattan = addressPair(factoryAddress + 0x2cc, b0, b1);
    if (perspective != gImage.base + 0x13be5988 ||
        manhattan != gImage.base + 0x13be5a30 ||
        !contains(gImage.relro, perspective, 0x58) ||
        !contains(gImage.relro, manhattan, 0x58)) return false;

    for (const uintptr_t table : {perspective, manhattan}) {
        for (unsigned slot = 0; slot < 3; ++slot) {
            uintptr_t function = 0;
            if (!readMemory(reinterpret_cast<void *>(table), slot * sizeof(uintptr_t), function) ||
                !gImage.isExecutable(function)) return false;
        }
    }

    gPerspectiveTable = perspective;
    gManhattanTable = manhattan;
    const bool firstHook = installHook(gChunkHook0, first, &selectCullerDetour<0>, gOriginalSelect0);
    const bool secondHook = firstHook &&
        installHook(gChunkHook1, second, &selectCullerDetour<1>, gOriginalSelect1);
    if (!firstHook || !secondHook) {
        gChunkHook0.reset();
        gChunkHook1.reset();
        gOriginalSelect0 = nullptr;
        gOriginalSelect1 = nullptr;
        return false;
    }
    return true;
}

using BeaconRender = void (*)(void *, void *, void *);
using BeaconSegment = void (*)(void *, const void *, const void *, float, float, float, float);
using BeaconGetter = void *(*)(void *);

BeaconRender gOriginalBeaconRender{};
BeaconSegment gOriginalBeaconSegment{};
pl::memory::HookHandle gBeaconRenderHook;
pl::memory::HookHandle gBeaconSegmentHook;
uintptr_t gBeaconSegmentCallPc{};

struct BeaconScope {
    void *context{};
    void *data{};
    bool checked{};
    bool far{};
};
thread_local BeaconScope *tBeaconScope{};

bool beaconOutside(const std::array<int, 3> &block,
                   const std::array<float, 3> &eye) noexcept {
    for (unsigned i = 0; i < 3; ++i) {
        if (!std::isfinite(eye[i]) || std::abs(eye[i]) > 31000000.0f ||
            std::abs(static_cast<double>(block[i])) > 31000000.0) return false;
    }
    const double dx = static_cast<double>(block[0]) + 0.5 - eye[0];
    const double dz = static_cast<double>(block[2]) + 0.5 - eye[2];
    return dx * dx + dz * dz > 256.0;
}

bool beaconFarVerified(BeaconScope &scope) noexcept {
    void *handle = nullptr;
    void *actor = nullptr;
    void *camera = nullptr;
    uintptr_t table = 0;
    uintptr_t getterAddress = 0;
    std::array<int, 3> position{};
    std::array<float, 3> eye{};
    unsigned char type = 0;

    if (!readMemory(scope.data, 8, handle) || !handle ||
        !readMemory(handle, 0, table) || !contains(gImage.relro, table, sizeof(uintptr_t)) ||
        !readMemory(reinterpret_cast<void *>(table), 0, getterAddress) ||
        !gImage.isExecutable(getterAddress)) return false;

    actor = reinterpret_cast<BeaconGetter>(getterAddress)(handle);
    if (!actor || !readMemory(actor, 0x14, type) || type != 21 ||
        !readMemory(actor, 8, position) ||
        !readMemory(scope.context, 0xa8, camera) || !camera ||
        !readMemory(camera, 0x2c, eye)) return false;

    return beaconOutside(position, eye);
}

__attribute__((noinline))
void beaconRenderDetour(void *self, void *context, void *data) {
    if (!gOriginalBeaconRender) return;
    if (!gRuntimeEnabled.load(std::memory_order_relaxed) ||
        !gBeaconRequested.load(std::memory_order_relaxed) ||
        !gOriginalBeaconSegment || !self || !context || !data) {
        gOriginalBeaconRender(self, context, data);
        return;
    }

    BeaconScope scope{context, data, false, false};
    BeaconScope *previous = tBeaconScope;
    tBeaconScope = &scope;
    gOriginalBeaconRender(self, context, data);
    tBeaconScope = previous;
}

__attribute__((noinline))
void beaconSegmentDetour(void *tessellator, const void *position,
                         const void *color, float height, float v, float t, float scale) {
    if (!gOriginalBeaconSegment) return;
    const auto pc = reinterpret_cast<uintptr_t>(
        __builtin_extract_return_addr(__builtin_return_address(0)));
    auto *scope = tBeaconScope;
    if (scope && gRuntimeEnabled.load(std::memory_order_relaxed) &&
        gBeaconRequested.load(std::memory_order_relaxed) &&
        pc == gBeaconSegmentCallPc && tessellator && position && color) {
        if (!scope->checked) {
            scope->checked = true;
            scope->far = beaconFarVerified(*scope);
        }
        if (scope->far) return;
    }
    gOriginalBeaconSegment(tessellator, position, color, height, v, t, scale);
}

bool installBeaconCulling() {
    constexpr uint32_t constructor[] = {
        0xf004e008,0x91012108,0xaa1303f5,0x910062c9,
        0xf10002df,0xf907d7f4,0xf80b86a8
    };
    constexpr uint32_t opaque[] = {0x90fbfd49,0x91336d29};
    constexpr uint32_t transparent[] = {0x90fc0909,0x91358529};
    constexpr uint32_t render[] = {
        0xd10303ff,0x6d042beb,0x6d0523e9,0xa9067bfd,0xf9003bfb,
        0xa90867fa,0xa9095ff8,0xa90a57f6,0xa90b4ff4,0x910183fd
    };
    constexpr uint32_t segment[] = {
        0xd10203ff,0x6d013bef,0x6d0233ed,0x6d032beb,0x6d0423e9,
        0xa9057bfd,0xf90033f5,0xa9074ff4,0x910143fd
    };
    constexpr uint32_t camera[] = {0xf9405408,0x9100b100,0xd65f03c0};
    constexpr uint32_t position[] = {0x91002000,0xd65f03c0};
    constexpr uint32_t actorGetter[] = {
        0xf94002e8,0xaa1703e0,0x1e204008,0xf9400108,0xd63f0100,
        0xf9400008,0xaa0003f7,0xf9404508,0x528002a1,0xd63f0100
    };

    const uintptr_t renderAddress = gImage.base + 0x9f7b1b8;
    const uintptr_t segmentAddress = gImage.base + 0x9f7b550;
    const uintptr_t tableSlot = gImage.base + 0x13b80048;
    uintptr_t renderSlot = 0;
    if (!wordsAt(gImage, gImage.base + 0x9f7d6a8, constructor) ||
        !wordsAt(gImage, gImage.base + 0x9f7d7bc, opaque) ||
        !wordsAt(gImage, gImage.base + 0x9f7d838, transparent) ||
        !wordsAt(gImage, renderAddress, render) ||
        !wordsAt(gImage, segmentAddress, segment) ||
        !wordsAt(gImage, gImage.base + 0xa278f60, camera) ||
        !wordsAt(gImage, gImage.base + 0x1086a498, position) ||
        !wordsAt(gImage, gImage.base + 0x9f7b250, actorGetter) ||
        !contains(gImage.relro, tableSlot, 32) ||
        !readMemory(reinterpret_cast<void *>(tableSlot), 24, renderSlot) ||
        renderSlot != renderAddress ||
        !branchAtTargets(gImage, gImage.base + 0x9f7b2a0, gImage.base + 0xa278f60) ||
        !branchAtTargets(gImage, gImage.base + 0x9f7b2ac, gImage.base + 0x1086a498) ||
        !branchAtTargets(gImage, gImage.base + 0x9f7b3b8, segmentAddress)) return false;

    gBeaconSegmentCallPc = gImage.base + 0x9f7b3bc;
    const bool segmentHook = installHook(
        gBeaconSegmentHook, segmentAddress, &beaconSegmentDetour, gOriginalBeaconSegment);
    const bool renderHook = segmentHook && installHook(
        gBeaconRenderHook, renderAddress, &beaconRenderDetour, gOriginalBeaconRender);
    if (!segmentHook || !renderHook) {
        gBeaconSegmentHook.reset();
        gBeaconRenderHook.reset();
        gOriginalBeaconSegment = nullptr;
        gOriginalBeaconRender = nullptr;
        gBeaconSegmentCallPc = 0;
        return false;
    }
    return true;
}

struct AtlasMeta {
    uint32_t width{};
    uint32_t height{};
    uint32_t levels{};
    uint32_t padding{};
    uint32_t shift{};
    uint64_t bytes{};
};

constexpr bool isPowerOfTwo(uint32_t value) noexcept {
    return value && !(value & (value - 1));
}
constexpr uint64_t atlasArea(const AtlasMeta &meta) noexcept {
    return static_cast<uint64_t>(meta.width) * meta.height;
}
constexpr bool validAtlas(const AtlasMeta &meta) noexcept {
    return isPowerOfTwo(meta.width) && isPowerOfTwo(meta.height) &&
        meta.width >= 64 && meta.height >= 64 &&
        meta.width <= 4096 && meta.height <= 4096 &&
        meta.levels >= 1 && meta.levels <= 13 &&
        (meta.width >> (meta.levels - 1)) &&
        (meta.height >> (meta.levels - 1)) &&
        meta.padding < meta.width / 2 && meta.padding < meta.height / 2 &&
        meta.shift <= 1 && meta.bytes > 0 && meta.bytes <= 96ull * 1024 * 1024;
}

constexpr uint32_t atlasBudgetTarget(const AtlasMeta &meta, uint32_t original) noexcept {
    if (!validAtlas(meta) || meta.shift || meta.width < 128 ||
        meta.height < 128 || !original || atlasArea(meta) > original) return 0;
    const auto cap = atlasArea(meta) / 4;
    return cap < original ? static_cast<uint32_t>(cap) : 0;
}
constexpr bool atlasResultAccepted(const AtlasMeta &before,
                                   const AtlasMeta &after,
                                   uint32_t cap) noexcept {
    return validAtlas(before) && validAtlas(after) && cap &&
        atlasArea(after) <= cap && after.width <= before.width &&
        after.height <= before.height && after.bytes < before.bytes;
}

using TerrainPack = void (*)(void *, const void *, uint32_t, uint64_t, uint32_t, uint32_t);
TerrainPack gOriginalTerrainPack{};
pl::memory::HookHandle gTerrainPackHook;
uintptr_t gTerrainPackCallPc{};

bool isTerrainAtlas(void *self) noexcept {
    const auto address = reinterpret_cast<uintptr_t>(self);
    if (!self || (address & 0x00ffffffffffffffULL) < 0x170) return false;
    const auto *parent = reinterpret_cast<const void *>(address - 0x170);
    uintptr_t vtable = 0;
    std::array<uint8_t, 24> name{};
    if (!readMemory(parent, 0, vtable) ||
        vtable != gImage.base + 0x13be4a38 ||
        !readMemory(parent, 0x58, name)) return false;

    constexpr char expected[] = "atlas.terrain";
    if (!(name[0] & 1)) {
        return (name[0] >> 1) == sizeof(expected) - 1 &&
               std::memcmp(name.data() + 1, expected, sizeof(expected)) == 0;
    }

    uint64_t length = 0;
    uintptr_t data = 0;
    std::memcpy(&length, name.data() + 8, sizeof(length));
    std::memcpy(&data, name.data() + 16, sizeof(data));
    std::array<char, sizeof(expected)> actual{};
    return length == sizeof(expected) - 1 && data &&
           readMemory(reinterpret_cast<void *>(data), 0, actual) &&
           std::memcmp(actual.data(), expected, sizeof(expected)) == 0;
}

bool atlasVector(const void *object, std::size_t offset, std::size_t stride,
                 std::size_t maximum, std::size_t &count,
                 uintptr_t &data) noexcept {
    std::array<uintptr_t, 3> vector{};
    if (!stride || !readMemory(object, offset, vector) ||
        !vector[0] || vector[1] < vector[0] || vector[2] < vector[1] ||
        (vector[1] - vector[0]) % stride ||
        (vector[2] - vector[0]) % stride) return false;
    count = (vector[1] - vector[0]) / stride;
    data = vector[0];
    return count && count <= maximum &&
           (vector[2] - vector[0]) / stride <= maximum * 4;
}

bool readAtlasMeta(void *self, std::size_t tiles, AtlasMeta &meta) noexcept {
    std::array<uint32_t, 9> fields{};
    if (!readMemory(self, 0x30, fields) ||
        !readMemory(self, 0x58, meta.bytes)) return false;
    meta.width = fields[0];
    meta.height = fields[1];
    meta.levels = fields[5];
    meta.padding = fields[6];
    meta.shift = fields[8];
    if (fields[2] != 28 || !validAtlas(meta)) return false;

    std::size_t levelCount = 0, uvCount = 0;
    uintptr_t buffers = 0, uvData = 0;
    if (!atlasVector(self, 0, 0x30, 13, levelCount, buffers) ||
        levelCount != meta.levels ||
        !atlasVector(self, 0x18, 16, 65536, uvCount, uvData) ||
        uvCount != tiles) return false;

    uint64_t totalBytes = 0;
    for (std::size_t i = 0; i < levelCount; ++i) {
        uintptr_t pixels = 0;
        uint64_t bytes = 0;
        std::array<uint32_t, 2> dimensions{};
        const auto *buffer = reinterpret_cast<const void *>(buffers + i * 0x30);
        if (!readMemory(buffer, 0, pixels) || !pixels ||
            !readMemory(buffer, 0x10, bytes) || !bytes ||
            !readMemory(buffer, 0x18, dimensions) ||
            dimensions[0] != (meta.width >> i) ||
            dimensions[1] != (meta.height >> i) ||
            bytes > meta.bytes - totalBytes) return false;
        totalBytes += bytes;
    }
    if (totalBytes != meta.bytes) return false;

    for (std::size_t i = 0; i < uvCount;) {
        std::array<std::array<float, 4>, 64> group{};
        const std::size_t count = std::min(group.size(), uvCount - i);
        if (!readBytes(reinterpret_cast<const void *>(uvData),
                       i * sizeof(group[0]), group.data(),
                       count * sizeof(group[0]))) return false;
        for (std::size_t j = 0; j < count; ++j) {
            for (float value : group[j]) {
                if (!std::isfinite(value) || value < -0.00001f || value > 1.00001f)
                    return false;
            }
            if (group[j][0] == group[j][2] || group[j][1] == group[j][3])
                return false;
        }
        i += count;
    }
    return true;
}

__attribute__((noinline))
void terrainPackDetour(void *self, const void *tiles, uint32_t budget,
                       uint64_t flags, uint32_t mode, uint32_t mips) {
    if (!gOriginalTerrainPack) return;
    const auto pc = reinterpret_cast<uintptr_t>(
        __builtin_extract_return_addr(__builtin_return_address(0)));
    if (!gRuntimeEnabled.load(std::memory_order_relaxed) ||
        !gTerrainRequested.load(std::memory_order_relaxed) ||
        pc != gTerrainPackCallPc || !self || !tiles || !budget ||
        !isTerrainAtlas(self)) {
        gOriginalTerrainPack(self, tiles, budget, flags, mode, mips);
        return;
    }

    std::size_t tileCount = 0;
    uintptr_t tileData = 0;
    const bool eligible = atlasVector(tiles, 0, 12, 65536, tileCount, tileData);
    (void)tileData;

    // Build the native atlas once with the original budget before attempting
    // the reduced budget. Any failed verification restores the original build.
    gOriginalTerrainPack(self, tiles, budget, flags, mode, mips);
    if (!eligible) return;

    AtlasMeta before{};
    if (mips < 1 || mips > 13 || !readAtlasMeta(self, tileCount, before)) return;
    const uint32_t reducedBudget = atlasBudgetTarget(before, budget);
    if (!reducedBudget || !gTerrainRequested.load(std::memory_order_acquire)) return;

    gOriginalTerrainPack(self, tiles, reducedBudget, flags, mode, mips);

    AtlasMeta after{};
    if (!readAtlasMeta(self, tileCount, after) ||
        !atlasResultAccepted(before, after, reducedBudget)) {
        gOriginalTerrainPack(self, tiles, budget, flags, mode, mips);
        return;
    }
}

bool installTerrainAtlasDownscaling() {
    constexpr uint32_t prologue[] = {
        0xd10283ff,0xfd0023e8,0xa904fbfd,0xf9002ffb,
        0xa90667fa,0xa9075ff8,0xa90857f6,0xa9094ff4,
        0x910123fd,0xd53bd056,0x12001c88,0x2a0203f4
    };
    constexpr uint32_t caller[] = {
        0xb9416b68,0xb940d369,0x1b187f02,0x7100011f,
        0x1a9f17e8,0x1a9f0129,0xaa088123,0xb9406be4,
        0xb940dbe5,0x9105c360,0x910683e1,0x94b45969
    };
    constexpr uint32_t constructor[] = {0xd0047808,0x9128e108,0xa9000268};
    constexpr uint32_t name[] = {
        0xd0fb9a61,0x911f0421,0x9100c260,0x528001a2,0x94b43fb0
    };
    constexpr uint32_t limit[] = {0x1b017c49,0xb900527f,0x6b14013f,0x54000469};
    constexpr uint32_t result[] = {0xb900526a,0x2906326b,0xb9004a69};
    constexpr uint32_t resample[] = {
        0xb9405268,0xb81243ab,0x0b1b0108,0xbd00cff5,
        0x1e21cc87,0x1e24cc30,0x1e2220d0,0x1e201860,0x1ac82294
    };

    const uintptr_t target = gImage.base + 0x135d5d38;
    uint32_t resamplerCall = 0;
    const bool proof =
        wordsAt(gImage, target, prologue) &&
        wordsAt(gImage, gImage.base + 0xace869c, caller) &&
        wordsAt(gImage, gImage.base + 0xace22d4, constructor) &&
        wordsAt(gImage, gImage.base + 0xacebfc0, name) &&
        wordsAt(gImage, gImage.base + 0x135d63c4, limit) &&
        wordsAt(gImage, gImage.base + 0x135d6450, result) &&
        wordsAt(gImage, gImage.base + 0x135d6c1c, resample) &&
        readInstruction(gImage, gImage.base + 0xd9fec6c, resamplerCall) &&
        resamplerCall == 0x156f5c33 &&
        branchAtTargets(gImage, gImage.base + 0xace86c8, gImage.base + 0xd9fec6c) &&
        branchAtTargets(gImage, gImage.base + 0x135d6518, gImage.base + 0x135de950) &&
        contains(gImage.relro, gImage.base + 0x13be4a38, 24);
    if (!proof) return false;

    gTerrainPackCallPc = gImage.base + 0xace86cc;
    return installHook(gTerrainPackHook, target, &terrainPackDetour, gOriginalTerrainPack);
}

bool gInstalled{};

} // namespace

bool install(bool arkeDetected, bool catalystDetected) {
    if (gInstalled) return gImage.buildIdMatches;
    if (arkeDetected) {
        gInstalled = true;
        gStatus = "Paused: shader renderer detected; native rendering hooks were not installed.";
        return false;
    }

    dl_iterate_phdr(&inspectGameImage, &gImage);
    if (!gImage.found) {
        gStatus = "Unavailable: the game library was not found yet; a later settings refresh may retry.";
        return false;
    }
    gInstalled = true;
    if (!gImage.buildIdMatches) {
        gStatus = gImage.buildIdPresent
            ? "Unavailable on this Bedrock build; the native code signature does not match."
            : "Unavailable: the game library has no readable build identifier.";
        return false;
    }

    const bool chunkRequested = gChunkRequested.load(std::memory_order_relaxed);
    const bool beaconRequested = gBeaconRequested.load(std::memory_order_relaxed);
    const bool terrainRequested = gTerrainRequested.load(std::memory_order_relaxed);
    const bool chunk = !catalystDetected && chunkRequested && installChunkCulling();
    const bool beacon = beaconRequested && installBeaconCulling();
    const bool terrain = terrainRequested && installTerrainAtlasDownscaling();

    gStatus = std::string("Bedrock 1.26.70 verified | Native chunk selector: ") +
        (catalystDetected ? "yielded to Catalyst" :
         (!chunkRequested ? "OFF" : (chunk ? "ready" : "unavailable"))) +
        " | Beacon beam culling: " +
        (beaconRequested ? (beacon ? "ready" : "unavailable") : "OFF") +
        " | Terrain atlas reduction: " +
        (terrainRequested ? (terrain ? "ready (optional)" : "unavailable") : "OFF");
    return chunk || beacon || terrain;
}

void configure(bool moduleEnabled, bool arkeDetected, bool catalystDetected,
               bool chunkCulling, bool beaconCulling,
               bool terrainAtlasDownscale) {
    gChunkRequested.store(chunkCulling && !catalystDetected, std::memory_order_relaxed);
    gBeaconRequested.store(beaconCulling, std::memory_order_relaxed);
    gTerrainRequested.store(terrainAtlasDownscale, std::memory_order_relaxed);

    const bool wantsAnyNativeOptimization =
        chunkCulling || beaconCulling || terrainAtlasDownscale;
    if (!gInstalled && moduleEnabled && !arkeDetected && wantsAnyNativeOptimization) {
        install(arkeDetected, catalystDetected);
    }
    const bool runtime =
        moduleEnabled && !arkeDetected && gInstalled && gImage.buildIdMatches;
    gRuntimeEnabled.store(runtime, std::memory_order_release);
}

void shutdown() {
    gRuntimeEnabled.store(false, std::memory_order_release);
    gTerrainPackHook.reset();
    gBeaconRenderHook.reset();
    gBeaconSegmentHook.reset();
    gChunkHook1.reset();
    gChunkHook0.reset();

    gOriginalTerrainPack = nullptr;
    gOriginalBeaconRender = nullptr;
    gOriginalBeaconSegment = nullptr;
    gOriginalSelect0 = nullptr;
    gOriginalSelect1 = nullptr;
    gBeaconSegmentCallPc = 0;
    gTerrainPackCallPc = 0;
    gInstalled = false;
    gChunkQuarantined.store(false, std::memory_order_relaxed);
    gPerspectiveSelectorSwitches.store(0, std::memory_order_relaxed);
    gVerifiedCullerObject0.store(0, std::memory_order_relaxed);
    gVerifiedCullerObject1.store(0, std::memory_order_relaxed);
    gImage = {};
    gStatus = "Native rendering optimizations have not been initialized.";
}

std::string status() {
    std::string result = gStatus;
    result += " | Perspective selector: ";
    if (!gChunkRequested.load(std::memory_order_relaxed)) {
        result += "OFF";
    } else if (gChunkQuarantined.load(std::memory_order_relaxed)) {
        result += "QUARANTINED (native selector verification failed)";
    } else if (gChunkHook0.installed() && gChunkHook1.installed() &&
               gRuntimeEnabled.load(std::memory_order_relaxed)) {
        result += "ACTIVE | confirmed switches: ";
        result += std::to_string(
            gPerspectiveSelectorSwitches.load(std::memory_order_relaxed));
    } else {
        result += "REQUESTED BUT UNAVAILABLE";
    }
    return result;
}

} // namespace bedrock_sodium::native_render
