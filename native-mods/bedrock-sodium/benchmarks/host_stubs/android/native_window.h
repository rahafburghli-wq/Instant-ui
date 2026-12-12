// Minimal Android native-window declarations used only by host benchmarks.
// The production Android mod builds against the real NDK header.
#pragma once

#include <cstdint>

struct ANativeWindow {
    int32_t width{};
    int32_t height{};
    int32_t format{};
};

inline void ANativeWindow_acquire(ANativeWindow *) noexcept {}
inline void ANativeWindow_release(ANativeWindow *) noexcept {}
inline int32_t ANativeWindow_getWidth(ANativeWindow *window) noexcept {
    return window ? window->width : 0;
}
inline int32_t ANativeWindow_getHeight(ANativeWindow *window) noexcept {
    return window ? window->height : 0;
}
inline int32_t ANativeWindow_getFormat(ANativeWindow *window) noexcept {
    return window ? window->format : 0;
}
