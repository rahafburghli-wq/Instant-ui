// Declarations of the Sodium+ hook internals defined in src/mod/BedrockSodium.cpp.
// They have external linkage in bedrock_sodium::detail, so the benchmarks can
// drive the detours exactly as the hook trampolines do on device.
#pragma once

#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <atomic>
#include <string_view>

namespace bedrock_sodium::detail {

extern std::atomic<bool> gModuleEnabled;
extern std::atomic<bool> gProgramBindCache;
extern std::atomic<bool> gProgramBindCacheReady;
extern std::atomic<bool> gTextureBindCache;
extern std::atomic<bool> gTextureBindCacheReady;
extern std::atomic<bool> gBufferBindCache;
extern std::atomic<bool> gBufferBindCacheReady;
extern std::atomic<bool> gVertexArrayBindCache;
extern std::atomic<bool> gVertexArrayBindCacheReady;
extern std::atomic<bool> gFramebufferBindCache;
extern std::atomic<bool> gFramebufferBindCacheReady;
extern std::atomic<bool> gRenderbufferBindCache;
extern std::atomic<bool> gRenderbufferBindCacheReady;
extern std::atomic<bool> gPipelineStateCache;
extern std::atomic<bool> gPipelineStateCacheReady;

extern void *gOriginalSwapBuffers;
extern void *gOriginalSwapInterval;
extern void *gOriginalMakeCurrent;
extern void *gOriginalDestroyContext;
extern void *gOriginalUseProgram;
extern void *gOriginalDeleteProgram;
extern void *gOriginalLinkProgram;
extern void *gOriginalActiveTexture;
extern void *gOriginalBindTexture;
extern void *gOriginalDeleteTextures;
extern void *gOriginalBindBuffer;
extern void *gOriginalDeleteBuffers;
extern void *gOriginalBindVertexArray;
extern void *gOriginalDeleteVertexArrays;
extern void *gOriginalBindFramebuffer;
extern void *gOriginalDeleteFramebuffers;
extern void *gOriginalBindRenderbuffer;
extern void *gOriginalDeleteRenderbuffers;
extern void *gOriginalEnable;
extern void *gOriginalDisable;

void refreshActiveGlCacheMask() noexcept;
void refreshTrackGlStats() noexcept;
void invalidateGlStateCaches();

EGLBoolean swapBuffersDetour(EGLDisplay display, EGLSurface surface);
EGLBoolean swapIntervalDetour(EGLDisplay display, EGLint interval);
EGLBoolean makeCurrentDetour(EGLDisplay display, EGLSurface draw,
                             EGLSurface read, EGLContext context);
void useProgramDetour(GLuint program);
void linkProgramDetour(GLuint program);
void activeTextureDetour(GLenum texture);
void bindTextureDetour(GLenum target, GLuint texture);
void deleteTexturesDetour(GLsizei count, const GLuint *textures);
void bindBufferDetour(GLenum target, GLuint buffer);
void deleteBuffersDetour(GLsizei count, const GLuint *buffers);
void bindVertexArrayDetour(GLuint array);
void deleteVertexArraysDetour(GLsizei count, const GLuint *arrays);
void bindFramebufferDetour(GLenum target, GLuint framebuffer);
void deleteFramebuffersDetour(GLsizei count, const GLuint *framebuffers);
void bindRenderbufferDetour(GLenum target, GLuint renderbuffer);
void deleteRenderbuffersDetour(GLsizei count, const GLuint *renderbuffers);
void enableDetour(GLenum capability);
void disableDetour(GLenum capability);

} // namespace bedrock_sodium::detail
