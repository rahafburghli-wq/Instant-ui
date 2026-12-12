// Host stand-in for the LeviLauncher preloader hook API. Benchmarks call the
// detours directly, so no hook is ever installed.
#pragma once

namespace pl::memory {

class HookHandle {
public:
    HookHandle() = default;
    HookHandle(void *, void *, void **) {}
    [[nodiscard]] bool installed() const { return false; }
    void reset() {}
};

} // namespace pl::memory
