// Benchmarks for the Sodium+ Android EGL/GLES hook detours.
//
// Every GL state call Minecraft makes goes through one of these detours, so
// their cost is paid thousands of times per frame. The detours are compiled
// from src/mod/BedrockSodium.cpp unchanged and called directly; the "original"
// GL entry points are replaced by a fake driver that only records the state.

#include "SodiumHooks.h"

#include <benchmark/benchmark.h>

#include <array>
#include <cstdint>
#include <vector>
#include <thread>

namespace sodium = bedrock_sodium::detail;

// ---------------------------------------------------------------------------
// Fake EGL/GLES driver
// ---------------------------------------------------------------------------
namespace {

int gDisplayStorage;
int gSurfaceStorage;
std::array<int, 2> gContextStorage;

EGLDisplay fakeDisplay() { return &gDisplayStorage; }
EGLSurface fakeSurface() { return &gSurfaceStorage; }
EGLContext fakeContext(int index) { return &gContextStorage[static_cast<std::size_t>(index)]; }

struct FakeGlState {
    EGLContext current{EGL_NO_CONTEXT};
    GLuint program{};
    GLenum activeTexture{GL_TEXTURE0};
    GLuint texture{};
    GLuint arrayBuffer{};
    GLuint otherBuffer{};
    GLuint vertexArray{};
    GLuint drawFramebuffer{};
    GLuint readFramebuffer{};
    std::uint64_t driverCalls{};
    std::uint64_t textureBindCalls{};
    std::uint64_t stateQueries{};
};
FakeGlState gGl;

EGLBoolean fakeSwapBuffers(EGLDisplay, EGLSurface) {
    ++gGl.driverCalls;
    return EGL_TRUE;
}
EGLBoolean fakeSwapInterval(EGLDisplay, EGLint) {
    ++gGl.driverCalls;
    return EGL_TRUE;
}
EGLBoolean fakeMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext context) {
    ++gGl.driverCalls;
    gGl.current = context;
    return EGL_TRUE;
}
EGLBoolean fakeDestroyContext(EGLDisplay, EGLContext) {
    ++gGl.driverCalls;
    return EGL_TRUE;
}
void fakeUseProgram(GLuint program) {
    ++gGl.driverCalls;
    gGl.program = program;
}
void fakeProgramOp(GLuint) { ++gGl.driverCalls; }
void fakeActiveTexture(GLenum texture) {
    ++gGl.driverCalls;
    gGl.activeTexture = texture;
}
void fakeBindTexture(GLenum, GLuint texture) {
    ++gGl.driverCalls;
    ++gGl.textureBindCalls;
    gGl.texture = texture;
}
void fakeBindBuffer(GLenum target, GLuint buffer) {
    ++gGl.driverCalls;
    if (target == GL_ARRAY_BUFFER) gGl.arrayBuffer = buffer;
    else gGl.otherBuffer = buffer;
}
void fakeBindVertexArray(GLuint array) {
    ++gGl.driverCalls;
    gGl.vertexArray = array;
}
void fakeBindFramebuffer(GLenum target, GLuint framebuffer) {
    ++gGl.driverCalls;
    if (target != GL_READ_FRAMEBUFFER) gGl.drawFramebuffer = framebuffer;
    if (target != GL_DRAW_FRAMEBUFFER) gGl.readFramebuffer = framebuffer;
}
void fakeDeleteObjects(GLsizei, const GLuint *) { ++gGl.driverCalls; }
void fakeEnable(GLenum) { ++gGl.driverCalls; }
void fakeDisable(GLenum) { ++gGl.driverCalls; }

} // namespace

extern "C" EGLContext eglGetCurrentContext(void) { return gGl.current; }

extern "C" void glGetIntegerv(GLenum pname, GLint *data) {
    ++gGl.stateQueries;
    switch (pname) {
        case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: *data = 32; break;
        case GL_ACTIVE_TEXTURE: *data = static_cast<GLint>(gGl.activeTexture); break;
        case GL_ARRAY_BUFFER_BINDING: *data = static_cast<GLint>(gGl.arrayBuffer); break;
        case GL_VERTEX_ARRAY_BINDING: *data = static_cast<GLint>(gGl.vertexArray); break;
        case GL_DRAW_FRAMEBUFFER_BINDING: *data = static_cast<GLint>(gGl.drawFramebuffer); break;
        case GL_READ_FRAMEBUFFER_BINDING: *data = static_cast<GLint>(gGl.readFramebuffer); break;
        default: *data = 0; break;
    }
}

template <typename Function>
static void *asVoid(Function function) {
    return reinterpret_cast<void *>(function);
}

// Mirrors BedrockSodiumMod::installHooks() + applyAutomaticProfile() on a
// device where every hook installed: the originals point at the fake driver and
// each state cache is enabled or disabled as requested.
static void installFakeDriver(bool cachesEnabled) {
    sodium::gOriginalSwapBuffers = asVoid(&fakeSwapBuffers);
    sodium::gOriginalSwapInterval = asVoid(&fakeSwapInterval);
    sodium::gOriginalMakeCurrent = asVoid(&fakeMakeCurrent);
    sodium::gOriginalDestroyContext = asVoid(&fakeDestroyContext);
    sodium::gOriginalUseProgram = asVoid(&fakeUseProgram);
    sodium::gOriginalDeleteProgram = asVoid(&fakeProgramOp);
    sodium::gOriginalLinkProgram = asVoid(&fakeProgramOp);
    sodium::gOriginalActiveTexture = asVoid(&fakeActiveTexture);
    sodium::gOriginalBindTexture = asVoid(&fakeBindTexture);
    sodium::gOriginalDeleteTextures = asVoid(&fakeDeleteObjects);
    sodium::gOriginalBindBuffer = asVoid(&fakeBindBuffer);
    sodium::gOriginalDeleteBuffers = asVoid(&fakeDeleteObjects);
    sodium::gOriginalBindVertexArray = asVoid(&fakeBindVertexArray);
    sodium::gOriginalDeleteVertexArrays = asVoid(&fakeDeleteObjects);
    sodium::gOriginalBindFramebuffer = asVoid(&fakeBindFramebuffer);
    sodium::gOriginalDeleteFramebuffers = asVoid(&fakeDeleteObjects);
    sodium::gOriginalEnable = asVoid(&fakeEnable);
    sodium::gOriginalDisable = asVoid(&fakeDisable);

    for (auto *ready : {&sodium::gProgramBindCacheReady, &sodium::gTextureBindCacheReady,
                        &sodium::gBufferBindCacheReady, &sodium::gVertexArrayBindCacheReady,
                        &sodium::gFramebufferBindCacheReady,
                        &sodium::gPipelineStateCacheReady}) {
        ready->store(true, std::memory_order_release);
    }
    for (auto *enabled : {&sodium::gProgramBindCache, &sodium::gTextureBindCache,
                          &sodium::gBufferBindCache, &sodium::gVertexArrayBindCache,
                          &sodium::gFramebufferBindCache,
                          &sodium::gPipelineStateCache}) {
        enabled->store(cachesEnabled, std::memory_order_relaxed);
    }
    sodium::gModuleEnabled.store(true, std::memory_order_relaxed);
    sodium::refreshActiveGlCacheMask();
    sodium::refreshTrackGlStats();

    gGl = FakeGlState{};
    sodium::makeCurrentDetour(fakeDisplay(), fakeSurface(), fakeSurface(), fakeContext(0));
    sodium::invalidateGlStateCaches();
}

constexpr int kCallsPerIteration = 4096;

// ---------------------------------------------------------------------------
// Synthetic frame: the GL state-call stream of one Minecraft frame
// ---------------------------------------------------------------------------
enum class Op : std::uint8_t {
    UseProgram,
    ActiveTexture,
    BindTexture,
    BindArrayBuffer,
    BindElementBuffer,
    BindVertexArray,
    BindFramebuffer,
};

struct Command {
    Op op;
    GLuint value;
};

// Deterministic (fixed-seed LCG) stream shaped like a mobile frame: an opaque
// and a translucent world pass into an offscreen target, then a HUD/UI pass to
// the default framebuffer. Engines rebind the full material state per draw, so
// most program, texture and framebuffer binds are redundant, while chunk VAOs
// and vertex buffers change on almost every draw.
static std::vector<Command> buildFrameTrace() {
    std::uint32_t seed = 0x5eed1234u;
    auto next = [&seed](std::uint32_t bound) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % bound;
    };

    struct Pass {
        GLuint framebuffer;
        int draws;
        int drawsPerProgram;
        GLuint firstProgram;
    };
    constexpr std::array<Pass, 3> passes{{
        {1, 1200, 40, 10},  // opaque chunks + entities
        {1, 300, 25, 20},   // translucent / water
        {0, 250, 10, 30},   // HUD and menus
    }};

    std::vector<Command> trace;
    trace.reserve(16 * 1800);
    GLuint vertexArray = 100;
    for (const Pass &pass : passes) {
        GLuint program = pass.firstProgram;
        for (int draw = 0; draw < pass.draws; ++draw) {
            if (draw % pass.drawsPerProgram == 0) program = pass.firstProgram + next(6);
            const GLuint atlas = next(16) == 0 ? 3 + next(4) : 2;
            vertexArray = next(8) == 0 ? vertexArray : 100 + next(512);

            trace.push_back({Op::BindFramebuffer, pass.framebuffer});
            trace.push_back({Op::UseProgram, program});
            trace.push_back({Op::ActiveTexture, GL_TEXTURE0});
            trace.push_back({Op::BindTexture, atlas});
            trace.push_back({Op::ActiveTexture, GL_TEXTURE0 + 1});
            trace.push_back({Op::BindTexture, 1});  // lightmap
            trace.push_back({Op::BindVertexArray, vertexArray});
            trace.push_back({Op::BindArrayBuffer, vertexArray + 1000});
            trace.push_back({Op::BindElementBuffer, 7});
        }
    }
    return trace;
}

static void replay(const std::vector<Command> &trace) {
    for (const Command &command : trace) {
        switch (command.op) {
            case Op::UseProgram: sodium::useProgramDetour(command.value); break;
            case Op::ActiveTexture: sodium::activeTextureDetour(command.value); break;
            case Op::BindTexture: sodium::bindTextureDetour(GL_TEXTURE_2D, command.value); break;
            case Op::BindArrayBuffer: sodium::bindBufferDetour(GL_ARRAY_BUFFER, command.value); break;
            case Op::BindElementBuffer:
                sodium::bindBufferDetour(GL_ELEMENT_ARRAY_BUFFER, command.value);
                break;
            case Op::BindVertexArray: sodium::bindVertexArrayDetour(command.value); break;
            case Op::BindFramebuffer:
                sodium::bindFramebufferDetour(GL_FRAMEBUFFER, command.value);
                break;
        }
    }
}

// One frame of state calls followed by eglSwapBuffers, with the caches on (the
// Balanced / Maximum FPS profiles) or off (passthrough: Conservative profile,
// Arke compatibility, or caches disabled in the menu).
static void BM_FrameTrace(benchmark::State &state, bool cachesEnabled) {
    const std::vector<Command> trace = buildFrameTrace();
    installFakeDriver(cachesEnabled);
    replay(trace);  // warm the caches like the previous frame would
    for (auto _ : state) {
        replay(trace);
        sodium::swapBuffersDetour(fakeDisplay(), fakeSurface());
        benchmark::DoNotOptimize(gGl.driverCalls);
        benchmark::ClobberMemory();
    }
    if (cachesEnabled && gGl.driverCalls >= trace.size() * (state.iterations() + 1)) {
        state.SkipWithError("state caches did not skip any redundant call");
    }
    state.counters["gl_calls_per_frame"] = static_cast<double>(trace.size());
}
BENCHMARK_CAPTURE(BM_FrameTrace, caches_on, true);
BENCHMARK_CAPTURE(BM_FrameTrace, caches_off, false);

// ---------------------------------------------------------------------------
// Per-hook costs
// ---------------------------------------------------------------------------
// redundant: every call repeats the cached state, so the detour skips the driver.
// changing:  every call changes the state, so the detour forwards and records it.
enum class Pattern { Redundant, Changing };

static GLuint valueFor(Pattern pattern, int i) {
    return pattern == Pattern::Redundant ? 5u : static_cast<GLuint>(5 + (i & 1));
}

static void BM_UseProgram(benchmark::State &state, Pattern pattern) {
    installFakeDriver(true);
    for (auto _ : state) {
        for (int i = 0; i < kCallsPerIteration; ++i) sodium::useProgramDetour(valueFor(pattern, i));
        benchmark::DoNotOptimize(gGl.program);
    }
}
BENCHMARK_CAPTURE(BM_UseProgram, redundant, Pattern::Redundant);
BENCHMARK_CAPTURE(BM_UseProgram, changing, Pattern::Changing);

static void BM_BindTexture(benchmark::State &state, Pattern pattern) {
    installFakeDriver(true);
    sodium::activeTextureDetour(GL_TEXTURE0);
    for (auto _ : state) {
        for (int i = 0; i < kCallsPerIteration; ++i) {
            sodium::bindTextureDetour(GL_TEXTURE_2D, valueFor(pattern, i));
        }
        benchmark::DoNotOptimize(gGl.texture);
    }
}
BENCHMARK_CAPTURE(BM_BindTexture, redundant, Pattern::Redundant);
BENCHMARK_CAPTURE(BM_BindTexture, changing, Pattern::Changing);

static void BM_ActiveTexture(benchmark::State &state, Pattern pattern) {
    installFakeDriver(true);
    for (auto _ : state) {
        for (int i = 0; i < kCallsPerIteration; ++i) {
            sodium::activeTextureDetour(GL_TEXTURE0 + valueFor(pattern, i) - 5);
        }
        benchmark::DoNotOptimize(gGl.activeTexture);
    }
}
BENCHMARK_CAPTURE(BM_ActiveTexture, redundant, Pattern::Redundant);
BENCHMARK_CAPTURE(BM_ActiveTexture, changing, Pattern::Changing);

static void BM_BindArrayBuffer(benchmark::State &state, Pattern pattern) {
    installFakeDriver(true);
    for (auto _ : state) {
        for (int i = 0; i < kCallsPerIteration; ++i) {
            sodium::bindBufferDetour(GL_ARRAY_BUFFER, valueFor(pattern, i));
        }
        benchmark::DoNotOptimize(gGl.arrayBuffer);
    }
}
BENCHMARK_CAPTURE(BM_BindArrayBuffer, redundant, Pattern::Redundant);
BENCHMARK_CAPTURE(BM_BindArrayBuffer, changing, Pattern::Changing);

static void BM_BindVertexArray(benchmark::State &state, Pattern pattern) {
    installFakeDriver(true);
    for (auto _ : state) {
        for (int i = 0; i < kCallsPerIteration; ++i) {
            sodium::bindVertexArrayDetour(valueFor(pattern, i));
        }
        benchmark::DoNotOptimize(gGl.vertexArray);
    }
}
BENCHMARK_CAPTURE(BM_BindVertexArray, redundant, Pattern::Redundant);
BENCHMARK_CAPTURE(BM_BindVertexArray, changing, Pattern::Changing);

static void BM_BindFramebuffer(benchmark::State &state, Pattern pattern) {
    installFakeDriver(true);
    for (auto _ : state) {
        for (int i = 0; i < kCallsPerIteration; ++i) {
            sodium::bindFramebufferDetour(GL_FRAMEBUFFER, valueFor(pattern, i));
        }
        benchmark::DoNotOptimize(gGl.drawFramebuffer);
    }
}
BENCHMARK_CAPTURE(BM_BindFramebuffer, redundant, Pattern::Redundant);
BENCHMARK_CAPTURE(BM_BindFramebuffer, changing, Pattern::Changing);

static void BM_EnableDisable(benchmark::State &state, Pattern pattern) {
    installFakeDriver(true);
    for (auto _ : state) {
        for (int i = 0; i < kCallsPerIteration; ++i) {
            if (pattern == Pattern::Redundant) {
                sodium::disableDetour(GL_DEPTH_TEST);
            } else if ((i & 1) == 0) {
                sodium::enableDetour(GL_DEPTH_TEST);
            } else {
                sodium::disableDetour(GL_DEPTH_TEST);
            }
        }
        benchmark::DoNotOptimize(gGl.driverCalls);
    }
}
BENCHMARK_CAPTURE(BM_EnableDisable, redundant, Pattern::Redundant);
BENCHMARK_CAPTURE(BM_EnableDisable, changing, Pattern::Changing);

// Cost of a detour when its cache is disabled: the price every user pays for
// the hook itself.
static void BM_BindTexturePassthrough(benchmark::State &state) {
    installFakeDriver(false);
    for (auto _ : state) {
        for (int i = 0; i < kCallsPerIteration; ++i) {
            sodium::bindTextureDetour(GL_TEXTURE_2D, valueFor(Pattern::Changing, i));
        }
        benchmark::DoNotOptimize(gGl.texture);
    }
}
BENCHMARK(BM_BindTexturePassthrough);

// ---------------------------------------------------------------------------
// Cache invalidation
// ---------------------------------------------------------------------------
// Alternating between two EGL contexts (for example a loader thread context)
// invalidates every cache, so the next binds re-query state with glGetIntegerv.
static void BM_ContextSwitchRebind(benchmark::State &state) {
    installFakeDriver(true);
    constexpr int kSwitches = 256;
    for (auto _ : state) {
        for (int i = 0; i < kSwitches; ++i) {
            sodium::makeCurrentDetour(fakeDisplay(), fakeSurface(), fakeSurface(),
                                      fakeContext(i & 1));
            sodium::useProgramDetour(11);
            sodium::activeTextureDetour(GL_TEXTURE0);
            sodium::bindTextureDetour(GL_TEXTURE_2D, 2);
            sodium::bindVertexArrayDetour(100);
            sodium::bindBufferDetour(GL_ARRAY_BUFFER, 1100);
            sodium::bindFramebufferDetour(GL_FRAMEBUFFER, 1);
        }
        benchmark::DoNotOptimize(gGl.stateQueries);
    }
}
BENCHMARK(BM_ContextSwitchRebind);

// Texture streaming: each small glDeleteTextures batch advances the shared
// texture epoch. The render thread should invalidate only the deleted binding,
// while preserving unaffected item, atlas and HUD texture bindings.
static void BM_DeleteTexturesRebind(benchmark::State &state) {
    installFakeDriver(true);
    constexpr int kDeletes = 256;
    const GLuint deleted = 9;
    for (auto _ : state) {
        for (int i = 0; i < kDeletes; ++i) {
            sodium::deleteTexturesDetour(1, &deleted);
            sodium::activeTextureDetour(GL_TEXTURE0);
            sodium::bindTextureDetour(GL_TEXTURE_2D, 2);
            sodium::activeTextureDetour(GL_TEXTURE0 + 1);
            sodium::bindTextureDetour(GL_TEXTURE_2D, 1);
        }
        benchmark::DoNotOptimize(gGl.stateQueries);
    }
}
BENCHMARK(BM_DeleteTexturesRebind);

// Models a moving-gameplay resource churn burst: stable world/item/UI textures
// remain bound on several texture units while a transient streamed texture is
// repeatedly deleted and rebound. A correct targeted invalidation forwards
// only the deleted texture's bind; unrelated cached bindings remain hot.
static void BM_TextureChurnPreserveStableBindings(benchmark::State &state) {
    installFakeDriver(true);
    constexpr GLuint deleted = 900;
    constexpr int kStableUnits = 8;

    for (int unit = 0; unit < kStableUnits; ++unit) {
        sodium::activeTextureDetour(GL_TEXTURE0 + static_cast<GLenum>(unit));
        sodium::bindTextureDetour(GL_TEXTURE_2D, static_cast<GLuint>(100 + unit));
    }
    sodium::activeTextureDetour(GL_TEXTURE0 + kStableUnits);
    sodium::bindTextureDetour(GL_TEXTURE_2D, deleted);

    for (auto _ : state) {
        const std::uint64_t before = gGl.textureBindCalls;
        sodium::deleteTexturesDetour(1, &deleted);

        for (int unit = 0; unit < kStableUnits; ++unit) {
            sodium::activeTextureDetour(GL_TEXTURE0 + static_cast<GLenum>(unit));
            sodium::bindTextureDetour(GL_TEXTURE_2D, static_cast<GLuint>(100 + unit));
        }

        sodium::activeTextureDetour(GL_TEXTURE0 + kStableUnits);
        sodium::bindTextureDetour(GL_TEXTURE_2D, deleted);
        const std::uint64_t forwarded = gGl.textureBindCalls - before;
        if (forwarded != 1) {
            state.SkipWithError("Texture deletion invalidated an unrelated binding or retained the deleted binding.");
            break;
        }
        benchmark::DoNotOptimize(&gGl.textureBindCalls);
    }
}
BENCHMARK(BM_TextureChurnPreserveStableBindings);


// Exercises the direct-match replay path with the maximum supported small
// delete batch. Stable world/UI bindings must stay cached while all four
// deleted streamed textures are forwarded again when rebound.
static void BM_TextureSmallBatchChurnPreserveStableBindings(benchmark::State &state) {
    installFakeDriver(true);
    constexpr std::array<GLuint, 4> deleted{{910, 911, 912, 913}};
    constexpr int kStableUnits = 8;
    constexpr int kTransientStartUnit = kStableUnits;

    for (int unit = 0; unit < kStableUnits; ++unit) {
        sodium::activeTextureDetour(GL_TEXTURE0 + static_cast<GLenum>(unit));
        sodium::bindTextureDetour(GL_TEXTURE_2D, static_cast<GLuint>(200 + unit));
    }
    for (std::size_t i = 0; i < deleted.size(); ++i) {
        sodium::activeTextureDetour(
            GL_TEXTURE0 + static_cast<GLenum>(kTransientStartUnit + i));
        sodium::bindTextureDetour(GL_TEXTURE_2D, deleted[i]);
    }

    for (auto _ : state) {
        const std::uint64_t before = gGl.textureBindCalls;
        sodium::deleteTexturesDetour(
            static_cast<GLsizei>(deleted.size()), deleted.data());

        for (int unit = 0; unit < kStableUnits; ++unit) {
            sodium::activeTextureDetour(GL_TEXTURE0 + static_cast<GLenum>(unit));
            sodium::bindTextureDetour(GL_TEXTURE_2D, static_cast<GLuint>(200 + unit));
        }
        for (std::size_t i = 0; i < deleted.size(); ++i) {
            sodium::activeTextureDetour(
                GL_TEXTURE0 + static_cast<GLenum>(kTransientStartUnit + i));
            sodium::bindTextureDetour(GL_TEXTURE_2D, deleted[i]);
        }

        const std::uint64_t forwarded = gGl.textureBindCalls - before;
        if (forwarded != deleted.size()) {
            state.SkipWithError(
                "Small-batch texture deletion disturbed stable bindings or retained a deleted binding.");
            break;
        }
        benchmark::DoNotOptimize(&gGl.textureBindCalls);
    }
}
BENCHMARK(BM_TextureSmallBatchChurnPreserveStableBindings);


// Exercises the retained hash-set replay path (more than the eight-object
// direct-match limit) without invalidating unrelated stable world/UI bindings.
static void BM_TextureHashBatchChurnPreserveStableBindings(benchmark::State &state) {
    installFakeDriver(true);
    // Each event is capped at four names, so three events accumulate nine
    // names before the render thread replays them and takes the hash-set path.
    constexpr std::array<std::array<GLuint, 3>, 3> deleted{{
        {{920, 921, 922}},
        {{923, 924, 925}},
        {{926, 927, 928}},
    }};
    constexpr int kStableUnits = 8;
    constexpr int kTransientStartUnit = kStableUnits;

    for (int unit = 0; unit < kStableUnits; ++unit) {
        sodium::activeTextureDetour(GL_TEXTURE0 + static_cast<GLenum>(unit));
        sodium::bindTextureDetour(GL_TEXTURE_2D, static_cast<GLuint>(300 + unit));
    }
    for (std::size_t group = 0; group < deleted.size(); ++group) {
        for (std::size_t i = 0; i < deleted[group].size(); ++i) {
            sodium::activeTextureDetour(GL_TEXTURE0 +
                static_cast<GLenum>(kTransientStartUnit + group * deleted[group].size() + i));
            sodium::bindTextureDetour(GL_TEXTURE_2D, deleted[group][i]);
        }
    }

    for (auto _ : state) {
        const std::uint64_t before = gGl.textureBindCalls;
        for (const auto &group : deleted) {
            sodium::deleteTexturesDetour(
                static_cast<GLsizei>(group.size()), group.data());
        }

        for (int unit = 0; unit < kStableUnits; ++unit) {
            sodium::activeTextureDetour(GL_TEXTURE0 + static_cast<GLenum>(unit));
            sodium::bindTextureDetour(GL_TEXTURE_2D, static_cast<GLuint>(300 + unit));
        }
        for (std::size_t group = 0; group < deleted.size(); ++group) {
            for (std::size_t i = 0; i < deleted[group].size(); ++i) {
                sodium::activeTextureDetour(GL_TEXTURE0 +
                    static_cast<GLenum>(kTransientStartUnit + group * deleted[group].size() + i));
                sodium::bindTextureDetour(GL_TEXTURE_2D, deleted[group][i]);
            }
        }

        const std::uint64_t forwarded = gGl.textureBindCalls - before;
        if (forwarded != 9) {
            state.SkipWithError(
                "Nine-name hash-set replay disturbed stable bindings or retained deleted bindings.");
            break;
        }
        benchmark::DoNotOptimize(&gGl.textureBindCalls);
    }
}

BENCHMARK(BM_TextureHashBatchChurnPreserveStableBindings);

// A resource worker may delete a texture while the render thread retains its
// own TLS cache for the same EGL context. Verify the render thread replays
// that deletion and preserves unrelated terrain/lightmap/UI bindings.
static void BM_SharedContextTextureChurnPreserveBindings(benchmark::State &state) {
    installFakeDriver(true);
    constexpr GLuint deleted = 901;
    constexpr int kStableUnits = 8;

    for (int unit = 0; unit < kStableUnits; ++unit) {
        sodium::activeTextureDetour(GL_TEXTURE0 + static_cast<GLenum>(unit));
        sodium::bindTextureDetour(GL_TEXTURE_2D, static_cast<GLuint>(200 + unit));
    }
    sodium::activeTextureDetour(GL_TEXTURE0 + kStableUnits);
    sodium::bindTextureDetour(GL_TEXTURE_2D, deleted);

    for (auto _ : state) {
        state.PauseTiming();
        std::thread resourceWorker([&] {
            // eglGetCurrentContext() resolves to the same fake shared context.
            sodium::deleteTexturesDetour(1, &deleted);
        });
        resourceWorker.join();
        state.ResumeTiming();

        const std::uint64_t before = gGl.textureBindCalls;
        for (int unit = 0; unit < kStableUnits; ++unit) {
            sodium::activeTextureDetour(GL_TEXTURE0 + static_cast<GLenum>(unit));
            sodium::bindTextureDetour(GL_TEXTURE_2D, static_cast<GLuint>(200 + unit));
        }
        sodium::activeTextureDetour(GL_TEXTURE0 + kStableUnits);
        sodium::bindTextureDetour(GL_TEXTURE_2D, deleted);

        const std::uint64_t forwarded = gGl.textureBindCalls - before;
        if (forwarded != 1) {
            state.SkipWithError("Worker-thread deletion flushed stable bindings or retained the deleted texture.");
            break;
        }
        benchmark::DoNotOptimize(&gGl.textureBindCalls);
    }
}
BENCHMARK(BM_SharedContextTextureChurnPreserveBindings);

// Models held-item switching while world and UI textures remain stable:
// only the item texture unit changes, while the terrain atlas, lightmap and
// UI texture bindings should remain cached across each switch.
static void BM_ItemSwitchKeepsWorldBindingsWarm(benchmark::State &state) {
    installFakeDriver(true);

    sodium::activeTextureDetour(GL_TEXTURE0);
    sodium::bindTextureDetour(GL_TEXTURE_2D, 2);  // terrain atlas
    sodium::activeTextureDetour(GL_TEXTURE0 + 1);
    sodium::bindTextureDetour(GL_TEXTURE_2D, 1);  // lightmap
    sodium::activeTextureDetour(GL_TEXTURE0 + 2);
    sodium::bindTextureDetour(GL_TEXTURE_2D, 300); // current held item
    sodium::activeTextureDetour(GL_TEXTURE0 + 3);
    sodium::bindTextureDetour(GL_TEXTURE_2D, 4);  // HUD/UI

    GLuint nextItemTexture = 301;
    for (auto _ : state) {
        const std::uint64_t before = gGl.textureBindCalls;

        sodium::activeTextureDetour(GL_TEXTURE0 + 2);
        sodium::bindTextureDetour(GL_TEXTURE_2D, nextItemTexture);
        nextItemTexture = nextItemTexture == 301 ? 300 : 301;

        sodium::activeTextureDetour(GL_TEXTURE0);
        sodium::bindTextureDetour(GL_TEXTURE_2D, 2);
        sodium::activeTextureDetour(GL_TEXTURE0 + 1);
        sodium::bindTextureDetour(GL_TEXTURE_2D, 1);
        sodium::activeTextureDetour(GL_TEXTURE0 + 3);
        sodium::bindTextureDetour(GL_TEXTURE_2D, 4);

        const std::uint64_t forwarded = gGl.textureBindCalls - before;
        if (forwarded != 1) {
            state.SkipWithError("Switching the held-item texture also forwarded an unchanged world or UI texture bind.");
            break;
        }
        benchmark::DoNotOptimize(&gGl.textureBindCalls);
    }
}
BENCHMARK(BM_ItemSwitchKeepsWorldBindingsWarm);

// Bulk resource retirement can happen after the player has moved through many
// chunks. These cases make the extra hook work visible as deletion batches grow.
static std::vector<GLuint> makeDeleteBatch(std::size_t count) {
    std::vector<GLuint> objects(count);
    for (std::size_t i = 0; i < count; ++i)
        objects[i] = static_cast<GLuint>(10000 + i);
    return objects;
}

static void BM_DeleteBuffersBulk(benchmark::State &state) {
    installFakeDriver(true);
    const auto objects = makeDeleteBatch(static_cast<std::size_t>(state.range(0)));
    sodium::bindBufferDetour(GL_ARRAY_BUFFER, 7); // not present in the delete batch
    for (auto _ : state) {
        sodium::deleteBuffersDetour(static_cast<GLsizei>(objects.size()), objects.data());
        // Rebind after deletion to include the one-time cache refresh for large batches.
        sodium::bindBufferDetour(GL_ARRAY_BUFFER, 7);
        benchmark::DoNotOptimize(gGl.driverCalls);
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_DeleteBuffersBulk)->Arg(1)->Arg(64)->Arg(1024)->Arg(16384);

static void BM_DeleteVertexArraysBulk(benchmark::State &state) {
    installFakeDriver(true);
    const auto objects = makeDeleteBatch(static_cast<std::size_t>(state.range(0)));
    sodium::bindVertexArrayDetour(7); // not present in the delete batch
    for (auto _ : state) {
        sodium::deleteVertexArraysDetour(static_cast<GLsizei>(objects.size()), objects.data());
        sodium::bindVertexArrayDetour(7);
        benchmark::DoNotOptimize(gGl.driverCalls);
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_DeleteVertexArraysBulk)->Arg(1)->Arg(64)->Arg(1024)->Arg(16384);

static void BM_DeleteFramebuffersBulk(benchmark::State &state) {
    installFakeDriver(true);
    const auto objects = makeDeleteBatch(static_cast<std::size_t>(state.range(0)));
    sodium::bindFramebufferDetour(GL_FRAMEBUFFER, 7); // not present in the delete batch
    for (auto _ : state) {
        sodium::deleteFramebuffersDetour(static_cast<GLsizei>(objects.size()), objects.data());
        sodium::bindFramebufferDetour(GL_FRAMEBUFFER, 7);
        benchmark::DoNotOptimize(gGl.driverCalls);
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_DeleteFramebuffersBulk)->Arg(1)->Arg(64)->Arg(1024)->Arg(16384);

BENCHMARK_MAIN();
