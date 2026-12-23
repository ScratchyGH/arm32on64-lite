#include "egl_numbers.h"
#include "gl_bridge.h"
#include "gl_extensions.h"
#include "gl_textures.h"
#include "settings.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>
namespace arm32 {
namespace {
void* egl_proc(const char* name) {
static void* lib = dlopen(kHostEgl, RTLD_NOW | RTLD_LOCAL);
void* f = lib ? dlsym(lib, name) : nullptr;
if (!f && lib) {
static auto get = reinterpret_cast<void* (*)(const char*)>(dlsym(lib, "eglGetProcAddress"));
if (get) f = get(name);
}
return f;
}
#define FN(type, name) static auto fn = reinterpret_cast<type>(egl_proc(#name))
template <class T>
T* ptr(std::uint32_t g) { return static_cast<T*>(guest_ptr(g)); }
void* dpy(std::uint32_t h) { return handles().get(HandleKind::kEglDisplay, h); }
void* cfg(std::uint32_t h) { return handles().get(HandleKind::kEglConfig, h); }
void* ctx(std::uint32_t h) { return handles().get(HandleKind::kEglContext, h); }
void* srf(std::uint32_t h) { return handles().get(HandleKind::kEglSurface, h); }
void* img(std::uint32_t h) { return handles().get(HandleKind::kEglImage, h); }
void* syn(std::uint32_t h) { return handles().get(HandleKind::kEglSync, h); }
std::uint32_t put(HandleKind kind, const void* p) { return handles().put(kind, p); }
EGLBoolean freed(HandleKind kind, std::uint32_t h, EGLBoolean ok) {
if (ok) handles().drop(kind, h);
else handles().join(kind, h);
return ok;
}
thread_local EGLint t_traced_error = EGL_SUCCESS;
EGLint host_error() {
static auto fn = reinterpret_cast<EGLint (*)()>(egl_proc("eglGetError"));
const EGLint error = fn ? fn() : EGL_SUCCESS;
if (error != EGL_SUCCESS) t_traced_error = error;
return error;
}
std::uint64_t missing(const char* name) {
gl_missing(name);
return 0;
}
void put_configs(gaddr out, const std::vector<EGLConfig>& configs, EGLint n) {
for (EGLint i = 0; i < n && out; ++i) *gmem().ptr<std::uint32_t>(out + static_cast<gaddr>(i) * 4) = put(HandleKind::kEglConfig, configs[static_cast<std::size_t>(i)]);
}
std::uint64_t egl_GetDisplay(Thread&) {
FN(EGLDisplay (*)(EGLNativeDisplayType), eglGetDisplay);
return fn ? put(HandleKind::kEglDisplay, fn(EGL_DEFAULT_DISPLAY)) : missing("eglGetDisplay");
}
constexpr EGLint kGuestEglMinor = 4;
constexpr const char* kGuestEglVersion = "1.4 Android META-EGL";
std::uint64_t egl_Initialize(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLint*, EGLint*), eglInitialize);
Words w{t};
void* d = dpy(w.u32());
auto major = ptr<EGLint>(w.u32());
auto minor = ptr<EGLint>(w.u32());
if (!fn) return missing("eglInitialize");
const EGLBoolean ok = fn(d, major, minor);
if (ok && major && minor && *major == 1 && *minor > kGuestEglMinor) *minor = kGuestEglMinor;
return ok;
}
std::uint64_t egl_Terminate(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay), eglTerminate);
Words w{t};
return fn ? fn(dpy(w.u32())) : 0;
}
std::uint64_t egl_QueryString(Thread& t) {
FN(const char* (*)(EGLDisplay, EGLint), eglQueryString);
Words w{t};
void* d = dpy(w.u32());
auto name = static_cast<EGLint>(w.u32());
if (!fn) return 0;
const char* s = fn(d, name);
if (!s) return 0;
if (name == EGL_VERSION) return arena_string(kGuestEglVersion);
if (name == EGL_EXTENSIONS) return arena_string(egl_offered_extensions(s).c_str());
return arena_string(s);
}
std::uint64_t egl_GetConfigs(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLConfig*, EGLint, EGLint*), eglGetConfigs);
Words w{t};
void* d = dpy(w.u32());
gaddr configs = w.u32();
auto size = static_cast<EGLint>(w.u32());
gaddr num = w.u32();
if (!fn) return missing("eglGetConfigs");
std::vector<EGLConfig> host(static_cast<std::size_t>(size > 0 ? size : 0));
EGLint n = 0;
EGLBoolean ok = fn(d, configs ? host.data() : nullptr, size, &n);
if (ok) put_configs(configs, host, n);
if (num) *gmem().ptr<EGLint>(num) = n;
return ok;
}
std::uint64_t egl_ChooseConfig(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*), eglChooseConfig);
Words w{t};
void* d = dpy(w.u32());
auto attribs = ptr<const EGLint>(w.u32());
gaddr configs = w.u32();
auto size = static_cast<EGLint>(w.u32());
gaddr num = w.u32();
if (!fn) return missing("eglChooseConfig");
std::vector<EGLConfig> host(static_cast<std::size_t>(size > 0 ? size : 0));
EGLint n = 0;
EGLBoolean ok = fn(d, attribs, configs ? host.data() : nullptr, size, &n);
if (ok) put_configs(configs, host, configs ? std::min(n, size) : 0);
if (num) *gmem().ptr<EGLint>(num) = n;
return ok;
}
std::uint64_t egl_GetConfigAttrib(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLConfig, EGLint, EGLint*), eglGetConfigAttrib);
Words w{t};
void* d = dpy(w.u32());
void* c = cfg(w.u32());
auto attr = static_cast<EGLint>(w.u32());
return fn ? fn(d, c, attr, ptr<EGLint>(w.u32())) : 0;
}
std::uint64_t egl_CreateWindowSurface(Thread& t) {
FN(EGLSurface (*)(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint*), eglCreateWindowSurface);
Words w{t};
void* d = dpy(w.u32());
void* c = cfg(w.u32());
void* win = handles().get(HandleKind::kWindow, w.u32());
const EGLint* asked = ptr<const EGLint>(w.u32());
EGLSurface s = fn ? fn(d, c, static_cast<EGLNativeWindowType>(win), asked) : nullptr;
if (g_trace) log("trace: eglCreateWindowSurface(window %p) -> %p, error %#x", win, s, host_error());
return put(HandleKind::kEglSurface, s);
}
std::uint64_t egl_CreatePbufferSurface(Thread& t) {
FN(EGLSurface (*)(EGLDisplay, EGLConfig, const EGLint*), eglCreatePbufferSurface);
Words w{t};
void* d = dpy(w.u32());
void* c = cfg(w.u32());
return fn ? put(HandleKind::kEglSurface, fn(d, c, ptr<const EGLint>(w.u32()))) : 0;
}
std::uint64_t egl_CreatePixmapSurface(Thread&) {
return 0;
}
std::uint64_t egl_CreatePbufferFromClientBuffer(Thread& t) {
FN(EGLSurface (*)(EGLDisplay, EGLenum, EGLClientBuffer, EGLConfig, const EGLint*), eglCreatePbufferFromClientBuffer);
Words w{t};
void* d = dpy(w.u32());
auto type = static_cast<EGLenum>(w.u32());
void* buffer = handles().get(HandleKind::kAny, w.u32());
void* c = cfg(w.u32());
return fn ? put(HandleKind::kEglSurface, fn(d, type, buffer, c, ptr<const EGLint>(w.u32()))) : 0;
}
std::uint64_t egl_DestroySurface(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSurface), eglDestroySurface);
Words w{t};
void* d = dpy(w.u32());
std::uint32_t s = w.u32();
void* surface = handles().part(HandleKind::kEglSurface, s);
return freed(HandleKind::kEglSurface, s, fn ? fn(d, surface) : EGL_FALSE);
}
std::uint64_t egl_QuerySurface(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, EGLint*), eglQuerySurface);
Words w{t};
void* d = dpy(w.u32());
void* s = srf(w.u32());
auto attr = static_cast<EGLint>(w.u32());
auto* value = ptr<EGLint>(w.u32());
const EGLBoolean ok = fn ? fn(d, s, attr, value) : 0;
return ok;
}
std::uint64_t egl_SurfaceAttrib(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint, EGLint), eglSurfaceAttrib);
Words w{t};
void* d = dpy(w.u32());
void* s = srf(w.u32());
auto attr = static_cast<EGLint>(w.u32());
auto value = static_cast<EGLint>(w.u32());
const EGLBoolean ok = fn ? fn(d, s, attr, value) : 0;
return ok;
}
std::uint64_t egl_BindTexImage(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint), eglBindTexImage);
Words w{t};
void* d = dpy(w.u32());
void* s = srf(w.u32());
return fn ? fn(d, s, static_cast<EGLint>(w.u32())) : 0;
}
std::uint64_t egl_ReleaseTexImage(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSurface, EGLint), eglReleaseTexImage);
Words w{t};
void* d = dpy(w.u32());
void* s = srf(w.u32());
return fn ? fn(d, s, static_cast<EGLint>(w.u32())) : 0;
}
std::uint64_t egl_SwapInterval(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLint), eglSwapInterval);
Words w{t};
void* d = dpy(w.u32());
auto interval = static_cast<EGLint>(w.u32());
return fn ? fn(d, interval) : 0;
}
std::uint64_t egl_CreateContext(Thread& t) {
FN(EGLContext (*)(EGLDisplay, EGLConfig, EGLContext, const EGLint*), eglCreateContext);
Words w{t};
void* d = dpy(w.u32());
void* c = cfg(w.u32());
void* share = ctx(w.u32());
const EGLint* asked = ptr<const EGLint>(w.u32());
if (!fn) return 0;
EGLContext made = fn(d, c, share, asked);
textures_context_created(made);
return put(HandleKind::kEglContext, made);
}
std::uint64_t egl_DestroyContext(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLContext), eglDestroyContext);
Words w{t};
void* d = dpy(w.u32());
std::uint32_t c = w.u32();
void* context = handles().part(HandleKind::kEglContext, c);
return freed(HandleKind::kEglContext, c, fn ? fn(d, context) : EGL_FALSE);
}
std::uint64_t egl_MakeCurrent(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSurface, EGLSurface, EGLContext), eglMakeCurrent);
Words w{t};
void* d = dpy(w.u32());
void* draw = srf(w.u32());
void* read = srf(w.u32());
void* context = ctx(w.u32());
EGLBoolean ok = fn ? fn(d, draw, read, context) : EGL_FALSE;
if (g_trace) log("trace: eglMakeCurrent(draw %p, ctx %p) on %d -> %d", draw, context, t.tid, ok);
return ok;
}
std::uint64_t egl_GetCurrentContext(Thread&) {
FN(EGLContext (*)(), eglGetCurrentContext);
return fn ? put(HandleKind::kEglContext, fn()) : 0;
}
std::uint64_t egl_GetCurrentSurface(Thread& t) {
FN(EGLSurface (*)(EGLint), eglGetCurrentSurface);
Words w{t};
return fn ? put(HandleKind::kEglSurface, fn(static_cast<EGLint>(w.u32()))) : 0;
}
std::uint64_t egl_GetCurrentDisplay(Thread&) {
FN(EGLDisplay (*)(), eglGetCurrentDisplay);
return fn ? put(HandleKind::kEglDisplay, fn()) : 0;
}
std::uint64_t egl_QueryContext(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLContext, EGLint, EGLint*), eglQueryContext);
Words w{t};
void* d = dpy(w.u32());
void* c = ctx(w.u32());
auto attr = static_cast<EGLint>(w.u32());
return fn ? fn(d, c, attr, ptr<EGLint>(w.u32())) : 0;
}
std::uint64_t egl_SwapBuffers(Thread& t) {
Words w{t};
void* d = dpy(w.u32());
void* s = srf(w.u32());
FN(EGLBoolean (*)(EGLDisplay, EGLSurface), eglSwapBuffers);
EGLBoolean ok = fn ? fn(d, s) : EGL_FALSE;
note_frame();
unsigned n = static_cast<unsigned>(g_frames.load());
if (g_trace && (n <= 3 || n % 120 == 0 || !ok)) {
const EGLint error = ok ? EGL_SUCCESS : host_error();
log("trace: eglSwapBuffers #%u (surface %p) -> %d, error %#x", n, s, ok, error);
}
return ok;
}
std::uint64_t egl_CopyBuffers(Thread&) { return EGL_FALSE; }
std::uint64_t egl_GetError(Thread&) {
FN(EGLint (*)(), eglGetError);
if (t_traced_error != EGL_SUCCESS) {
EGLint e = t_traced_error;
t_traced_error = EGL_SUCCESS;
return static_cast<std::uint32_t>(e);
}
return fn ? static_cast<std::uint32_t>(fn()) : EGL_SUCCESS;
}
std::uint64_t egl_BindAPI(Thread& t) {
FN(EGLBoolean (*)(EGLenum), eglBindAPI);
Words w{t};
return fn ? fn(static_cast<EGLenum>(w.u32())) : 0;
}
std::uint64_t egl_QueryAPI(Thread&) {
FN(EGLenum (*)(), eglQueryAPI);
return fn ? fn() : EGL_OPENGL_ES_API;
}
std::uint64_t egl_ReleaseThread(Thread&) {
FN(EGLBoolean (*)(), eglReleaseThread);
EGLBoolean ok = fn ? fn() : EGL_TRUE;
return ok;
}
std::uint64_t egl_WaitClient(Thread&) {
FN(EGLBoolean (*)(), eglWaitClient);
return fn ? fn() : EGL_TRUE;
}
std::uint64_t egl_WaitGL(Thread&) {
FN(EGLBoolean (*)(), eglWaitGL);
return fn ? fn() : EGL_TRUE;
}
std::uint64_t egl_WaitNative(Thread& t) {
FN(EGLBoolean (*)(EGLint), eglWaitNative);
Words w{t};
return fn ? fn(static_cast<EGLint>(w.u32())) : EGL_TRUE;
}
std::uint64_t egl_CreateImageKHR(Thread& t) {
FN(EGLImageKHR (*)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint*), eglCreateImageKHR);
Words w{t};
void* d = dpy(w.u32());
void* c = ctx(w.u32());
auto target = static_cast<EGLenum>(w.u32());
std::uint32_t b = w.u32();
void* buffer = (b & 0xf0000000) == 0x70000000 ? handles().get(HandleKind::kAny, b) : reinterpret_cast<void*>(static_cast<std::uintptr_t>(b));
return fn ? put(HandleKind::kEglImage, fn(d, c, target, buffer, ptr<const EGLint>(w.u32()))) : 0;
}
std::uint64_t egl_DestroyImageKHR(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLImageKHR), eglDestroyImageKHR);
Words w{t};
void* d = dpy(w.u32());
std::uint32_t i = w.u32();
void* image = handles().part(HandleKind::kEglImage, i);
return freed(HandleKind::kEglImage, i, fn ? fn(d, image) : EGL_FALSE);
}
std::uint64_t egl_CreateSyncKHR(Thread& t) {
FN(EGLSyncKHR (*)(EGLDisplay, EGLenum, const EGLint*), eglCreateSyncKHR);
Words w{t};
void* d = dpy(w.u32());
auto type = static_cast<EGLenum>(w.u32());
return fn ? put(HandleKind::kEglSync, fn(d, type, ptr<const EGLint>(w.u32()))) : 0;
}
std::uint64_t egl_DestroySyncKHR(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSyncKHR), eglDestroySyncKHR);
Words w{t};
void* d = dpy(w.u32());
std::uint32_t s = w.u32();
void* sync = handles().part(HandleKind::kEglSync, s);
return freed(HandleKind::kEglSync, s, fn ? fn(d, sync) : EGL_FALSE);
}
std::uint64_t egl_ClientWaitSyncKHR(Thread& t) {
FN(EGLint (*)(EGLDisplay, EGLSyncKHR, EGLint, EGLTimeKHR), eglClientWaitSyncKHR);
Words w{t};
void* d = dpy(w.u32());
void* s = syn(w.u32());
auto flags = static_cast<EGLint>(w.u32());
auto timeout = static_cast<EGLTimeKHR>(w.u64());
return fn ? static_cast<std::uint32_t>(fn(d, s, flags, timeout)) : 0;
}
std::uint64_t egl_WaitSyncKHR(Thread& t) {
FN(EGLint (*)(EGLDisplay, EGLSyncKHR, EGLint), eglWaitSyncKHR);
Words w{t};
void* d = dpy(w.u32());
void* s = syn(w.u32());
return fn ? static_cast<std::uint32_t>(fn(d, s, static_cast<EGLint>(w.u32()))) : 0;
}
std::uint64_t egl_SignalSyncKHR(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSyncKHR, EGLenum), eglSignalSyncKHR);
Words w{t};
void* d = dpy(w.u32());
void* s = syn(w.u32());
return fn ? fn(d, s, static_cast<EGLenum>(w.u32())) : 0;
}
std::uint64_t egl_GetSyncAttribKHR(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSyncKHR, EGLint, EGLint*), eglGetSyncAttribKHR);
Words w{t};
void* d = dpy(w.u32());
void* s = syn(w.u32());
auto attr = static_cast<EGLint>(w.u32());
return fn ? fn(d, s, attr, ptr<EGLint>(w.u32())) : 0;
}
std::uint64_t egl_PresentationTimeANDROID(Thread& t) {
FN(EGLBoolean (*)(EGLDisplay, EGLSurface, EGLnsecsANDROID), eglPresentationTimeANDROID);
Words w{t};
void* d = dpy(w.u32());
void* s = srf(w.u32());
auto time = static_cast<EGLnsecsANDROID>(w.u64());
return fn ? fn(d, s, time) : 0;
}
std::uint64_t egl_LockSurfaceKHR(Thread&) { return EGL_FALSE; }
std::uint64_t egl_UnlockSurfaceKHR(Thread&) { return EGL_FALSE; }
std::uint64_t egl_GetSystemTimeFrequencyNV(Thread&) {
FN(EGLuint64NV (*)(), eglGetSystemTimeFrequencyNV);
return fn ? fn() : 0;
}
std::uint64_t egl_GetSystemTimeNV(Thread&) {
FN(EGLuint64NV (*)(), eglGetSystemTimeNV);
return fn ? fn() : 0;
}
std::uint64_t egl_GetProcAddress(Thread& t) {
Words w{t};
gaddr name_ptr = w.u32();
auto* name = static_cast<const char*>(gl_ptr(name_ptr));
if (!name) return 0;
bool is_egl = std::strncmp(name, "egl", 3) == 0;
if (is_egl ? !egl_proc(name) : gl_withheld_function(name) || !gl_proc(name)) return 0;
static gaddr gles = 0, gles1 = 0, egl = 0;
Guest& g = Guest::get();
if (!gles) gles = g.dlopen("libGLESv3.so", RTLD_NOW);
if (!egl) egl = g.dlopen("libEGL.so", RTLD_NOW);
if (is_egl) return g.dlsym(egl, name);
gaddr f = g.dlsym(gles, name);
if (f) return f;
if (!gles1) gles1 = g.dlopen("libGLESv1_CM.so", RTLD_NOW);
return gles1 ? g.dlsym(gles1, name) : 0;
}
}
void egl_register() {
#define R(name) register_host_fn(kEgl_egl##name, &egl_##name)
R(BindAPI);
R(BindTexImage);
R(ChooseConfig);
R(ClientWaitSyncKHR);
R(CopyBuffers);
R(CreateContext);
R(CreateImageKHR);
R(CreatePbufferFromClientBuffer);
R(CreatePbufferSurface);
R(CreatePixmapSurface);
R(CreateSyncKHR);
R(CreateWindowSurface);
R(DestroyContext);
R(DestroyImageKHR);
R(DestroySurface);
R(DestroySyncKHR);
R(GetConfigAttrib);
R(GetConfigs);
R(GetCurrentContext);
R(GetCurrentDisplay);
R(GetCurrentSurface);
R(GetDisplay);
R(GetError);
R(GetProcAddress);
R(GetSyncAttribKHR);
R(GetSystemTimeFrequencyNV);
R(GetSystemTimeNV);
R(Initialize);
R(LockSurfaceKHR);
R(MakeCurrent);
R(PresentationTimeANDROID);
R(QueryAPI);
R(QueryContext);
R(QueryString);
R(QuerySurface);
R(ReleaseTexImage);
R(ReleaseThread);
R(SignalSyncKHR);
R(SurfaceAttrib);
R(SwapBuffers);
R(SwapInterval);
R(Terminate);
R(UnlockSurfaceKHR);
R(WaitClient);
R(WaitGL);
R(WaitNative);
R(WaitSyncKHR);
#undef R
}
}
