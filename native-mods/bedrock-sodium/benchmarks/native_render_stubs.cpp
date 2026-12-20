// Host-only stubs for native renderer hooks. The host benchmark measures
// EGL/GLES state-call detours and must not attempt to install Android game hooks.
#include "optimizer/NativeRenderOptimizations.h"

namespace bedrock_sodium::native_render {

bool install(bool, bool) { return false; }

void configure(bool, bool, bool, bool, bool) {}

void shutdown() {}

std::string status() {
    return "native renderer hooks are not part of host GL benchmarks";
}

} // namespace bedrock_sodium::native_render
