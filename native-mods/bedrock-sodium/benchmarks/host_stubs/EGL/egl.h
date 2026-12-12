// Minimal subset of the Khronos EGL API used by Sodium+, for host benchmark
// builds only. Values match the official <EGL/egl.h>.
#pragma once

#include <cstdint>
#include <android/native_window.h>

typedef unsigned int EGLBoolean;
typedef std::int32_t EGLint;
typedef void *EGLDisplay;
typedef void *EGLSurface;
typedef void *EGLContext;
typedef void *EGLConfig;
typedef ANativeWindow *EGLNativeWindowType;

#define EGL_FALSE 0
#define EGL_TRUE 1
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_SURFACE ((EGLSurface)0)

extern "C" EGLContext eglGetCurrentContext(void);
