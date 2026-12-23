#pragma once
#include "guest.h"
#include "handles.h"
#include <array>
#include <cstring>
#define GL_GLEXT_PROTOTYPES 1
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <unordered_map>
namespace arm32 {
struct Words {
Thread& t;
unsigned i = 0;
const std::uint32_t* regs = t.call_regs();
std::uint32_t u32() {
if (i < 4) return regs[i++];
const gaddr at = regs[13] + 8 + (i - 4) * 4;
if (i++ == 4 || !(at & 0xfff)) return t.arg(i - 1);
return *t.proc.mem.ptr<std::uint32_t>(at);
}
std::uint64_t u64() {
if (i & 1) ++i;
std::uint64_t lo = u32();
return lo | (std::uint64_t{u32()} << 32);
}
};
inline float as_float(std::uint32_t bits) {
float f;
std::memcpy(&f, &bits, 4);
return f;
}
inline std::uint32_t float_bits(float f) {
std::uint32_t b;
std::memcpy(&b, &f, 4);
return b;
}
inline Memory& gmem() { return Guest::get().proc.mem; }
void* gl_ptr(std::uint32_t v);
inline void* guest_ptr(std::uint32_t v) { return v ? gmem().host(v) : nullptr; }
gaddr guest_addr(const void* host);
gaddr arena_alloc(std::size_t size);
gaddr arena_string(const char* s);
void* gl_proc(const char* name);
std::uint64_t gl_missing(const char* name);
void gl_register();
const char* gl_name(unsigned index);
#define ARM32_GL_SPECIALS(X)                                                                     \
X(glGetString) X(glGetStringi) X(glGetIntegerv) X(glGetInteger64v) X(glMapBufferRange)       \
X(glMapBufferRangeEXT) X(glMapBufferOES) X(glUnmapBuffer) X(glUnmapBufferOES)                \
X(glFlushMappedBufferRange) X(glFlushMappedBufferRangeEXT) X(glGetBufferPointerv)            \
X(glGetBufferPointervOES) X(glGetPointerv) X(glGetPointervKHR) X(glGetVertexAttribPointerv)  \
X(glShaderSource) X(glTransformFeedbackVaryings) X(glGetUniformIndices)                      \
X(glCreateShaderProgramv) X(glCreateShaderProgramvEXT) X(glFenceSync) X(glFenceSyncAPPLE)    \
X(glDeleteSync) X(glDeleteSyncAPPLE) X(glIsSync) X(glIsSyncAPPLE) X(glClientWaitSync)        \
X(glClientWaitSyncAPPLE) X(glWaitSync) X(glWaitSyncAPPLE) X(glGetSynciv) X(glGetSyncivAPPLE) \
X(glDebugMessageCallback) X(glDebugMessageCallbackKHR) X(glEGLImageTargetTexture2DOES)       \
X(glEGLImageTargetRenderbufferStorageOES) X(glDeleteBuffers) X(glMultiDrawElementsEXT)       \
X(glMultiDrawElementsBaseVertexEXT) X(glExtGetBufferPointervQCOM)
#define ARM32_DECLARE(name) std::uint64_t gl_special_##name(Thread& t);
ARM32_GL_SPECIALS(ARM32_DECLARE)
#undef ARM32_DECLARE
void egl_register();
void android_register();
void android_newer_register();
void input_register();
void native_activity_register();
void opensl_register();
void pixels_register();
void aaudio_register();
void media_register();
}
