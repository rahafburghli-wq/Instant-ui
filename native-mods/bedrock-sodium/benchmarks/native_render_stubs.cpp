// Host-only stubs for native renderer hooks. The host benchmark measures
// EGL/GLES state-call detours and must not attempt to install Android game hooks.
#include "optimizer/NativeRenderOptimizations.h"
#include "optimizer/EntityCulling.h"

namespace bedrock_sodium::native_render {

bool install(bool, bool) { return false; }

void configure(bool, bool, bool, bool, bool, bool) {}

void shutdown() {}

std::string status() {
    return "native renderer hooks are not part of host GL benchmarks";
}

} // namespace bedrock_sodium::native_render

namespace bedrock_sodium::entity_culling {

// The host benchmark intentionally omits the Android/ARM64 Bedrock camera hook.
// These inert stubs satisfy the shared module interface without affecting the
// GL detour benchmarks or pretending that engine-side culling ran on the host.
void setEnabled(bool) noexcept {}
bool ensureInstalled() noexcept { return false; }
void shutdown() noexcept {}
bool ready() noexcept { return false; }
std::uint64_t culledDrawCalls() noexcept { return 0; }
std::string status() {
    return "entity culling is Android-only and unavailable in host GL benchmarks";
}

} // namespace bedrock_sodium::entity_culling
