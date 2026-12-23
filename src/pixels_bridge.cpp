#include "android_numbers.h"
#include "gl_bridge.h"
#include "jni_bridge.h"
#include "jnigraphics_numbers.h"
#include "settings.h"
#include <algorithm>
#include <android/bitmap.h>
#include <android/native_window.h>
#include <cerrno>
#include <dlfcn.h>
#include <mutex>
#include <vector>
namespace arm32 {
namespace {
#define H(kind, x) handles().get(HandleKind::kind, x)
std::mutex g_lock;
struct Copy {
gaddr at = 0;
std::uint32_t size = 0;
};
constexpr std::size_t kSpares = 2;
std::vector<Copy> g_spares;
Copy take_copy(std::uint32_t size) {
for (std::size_t i = 0; i < g_spares.size(); ++i) {
if (g_spares[i].size >= size) {
Copy c = g_spares[i];
g_spares.erase(g_spares.begin() + static_cast<std::ptrdiff_t>(i));
return c;
}
}
const std::uint32_t bytes = size ? size : 1;
std::int64_t at = gmem().map(0, bytes, kProtRead | kProtWrite, false, "[pixels]");
if (at < 0) return {};
return {static_cast<gaddr>(at), bytes};
}
void give_back(Copy c) {
if (!c.at) return;
g_spares.push_back(c);
if (g_spares.size() <= kSpares) return;
auto smallest = std::min_element(g_spares.begin(), g_spares.end(), [](const Copy& a, const Copy& b) { return a.size < b.size; });
gmem().unmap(smallest->at, smallest->size);
g_spares.erase(smallest);
}
std::size_t pixel_bytes(std::int32_t format) {
switch (format) {
case WINDOW_FORMAT_RGB_565: return 2;
case 3: return 3;
case 0x16: return 8;
default: return 4;
}
}
struct WindowLock {
Copy copy;
std::uint8_t* bits = nullptr;
std::size_t from = 0, bytes = 0;
};
std::unordered_map<ANativeWindow*, WindowLock> g_windows;
struct GuestWindowBuffer {
std::int32_t width, height, stride, format;
std::uint32_t bits;
std::uint32_t reserved[6];
};
std::uint64_t a_ANativeWindow_lock(Thread& t) {
Words w{t};
auto* win = static_cast<ANativeWindow*>(H(kWindow, w.u32()));
gaddr out = w.u32();
auto* dirty = static_cast<ARect*>(guest_ptr(w.u32()));
if (!win || !out) return static_cast<std::uint32_t>(-EINVAL);
ANativeWindow_Buffer b{};
std::int32_t r = ANativeWindow_lock(win, &b, dirty);
if (r != 0) return static_cast<std::uint32_t>(r);
const std::size_t row = static_cast<std::size_t>(b.stride) * pixel_bytes(b.format);
WindowLock lock;
lock.bits = static_cast<std::uint8_t*>(b.bits);
std::int32_t top = 0, bottom = b.height;
if (dirty) {
top = std::clamp(dirty->top, 0, b.height);
bottom = std::clamp(dirty->bottom, top, b.height);
}
lock.from = static_cast<std::size_t>(top) * row;
lock.bytes = static_cast<std::size_t>(bottom - top) * row;
{
std::lock_guard<std::mutex> l(g_lock);
lock.copy = take_copy(static_cast<std::uint32_t>(row * static_cast<std::size_t>(b.height)));
if (lock.copy.at) g_windows[win] = lock;
}
if (!lock.copy.at) {
ANativeWindow_unlockAndPost(win);
return static_cast<std::uint32_t>(-ENOMEM);
}
std::memcpy(gmem().host(lock.copy.at) + lock.from, lock.bits + lock.from, lock.bytes);
auto* g = gmem().ptr<GuestWindowBuffer>(out);
g->width = b.width;
g->height = b.height;
g->stride = b.stride;
g->format = b.format;
g->bits = lock.copy.at;
std::memset(g->reserved, 0, sizeof g->reserved);
return 0;
}
std::uint64_t a_ANativeWindow_unlockAndPost(Thread& t) {
Words w{t};
auto* win = static_cast<ANativeWindow*>(H(kWindow, w.u32()));
if (!win) return static_cast<std::uint32_t>(-EINVAL);
WindowLock lock;
{
std::lock_guard<std::mutex> l(g_lock);
auto it = g_windows.find(win);
if (it != g_windows.end()) {
lock = it->second;
g_windows.erase(it);
}
}
if (lock.copy.at) {
std::memcpy(lock.bits + lock.from, gmem().host(lock.copy.at) + lock.from, lock.bytes);
std::lock_guard<std::mutex> l(g_lock);
give_back(lock.copy);
}
std::int32_t r = ANativeWindow_unlockAndPost(win);
if (r == 0) {
note_frame();
}
return static_cast<std::uint32_t>(r);
}
struct BitmapLock {
jobject bitmap;
void* pixels;
Copy copy;
std::uint32_t size;
int count;
};
std::vector<BitmapLock> g_bitmaps;
std::vector<BitmapLock>::iterator find_bitmap(JNIEnv* e, jobject bitmap) {
return std::find_if(g_bitmaps.begin(), g_bitmaps.end(), [&](const BitmapLock& b) { return e->IsSameObject(b.bitmap, bitmap); });
}
std::uint64_t b_AndroidBitmap_getInfo(Thread& t) {
static_assert(sizeof(AndroidBitmapInfo) == 20, "AndroidBitmapInfo must keep its 32-bit layout");
Words w{t};
w.u32();
jobject bitmap = jni_object(w.u32());
auto* info = static_cast<AndroidBitmapInfo*>(guest_ptr(w.u32()));
return static_cast<std::uint32_t>(AndroidBitmap_getInfo(jni_env(), bitmap, info));
}
std::uint64_t b_AndroidBitmap_lockPixels(Thread& t) {
Words w{t};
w.u32();
jobject bitmap = jni_object(w.u32());
gaddr addr = w.u32();
JNIEnv* e = jni_env();
AndroidBitmapInfo info{};
int r = AndroidBitmap_getInfo(e, bitmap, &info);
if (r != ANDROID_BITMAP_RESULT_SUCCESS) return static_cast<std::uint32_t>(r);
void* pixels = nullptr;
r = AndroidBitmap_lockPixels(e, bitmap, &pixels);
if (r != ANDROID_BITMAP_RESULT_SUCCESS) return static_cast<std::uint32_t>(r);
const auto size = static_cast<std::uint32_t>(std::size_t{info.stride} * info.height);
std::lock_guard<std::mutex> l(g_lock);
auto it = find_bitmap(e, bitmap);
if (it != g_bitmaps.end()) {
++it->count;
} else {
Copy c = take_copy(size);
if (!c.at) {
AndroidBitmap_unlockPixels(e, bitmap);
return static_cast<std::uint32_t>(ANDROID_BITMAP_RESULT_ALLOCATION_FAILED);
}
std::memcpy(gmem().host(c.at), pixels, size);
it = g_bitmaps.insert(g_bitmaps.end(), BitmapLock{e->NewGlobalRef(bitmap), pixels, c, size, 1});
}
if (addr) *gmem().ptr<std::uint32_t>(addr) = it->copy.at;
return ANDROID_BITMAP_RESULT_SUCCESS;
}
std::uint64_t b_AndroidBitmap_unlockPixels(Thread& t) {
Words w{t};
w.u32();
jobject bitmap = jni_object(w.u32());
JNIEnv* e = jni_env();
{
std::lock_guard<std::mutex> l(g_lock);
auto it = find_bitmap(e, bitmap);
if (it != g_bitmaps.end()) {
const void* copy = gmem().host(it->copy.at);
if (std::memcmp(it->pixels, copy, it->size) != 0) std::memcpy(it->pixels, copy, it->size);
if (--it->count == 0) {
give_back(it->copy);
e->DeleteGlobalRef(it->bitmap);
g_bitmaps.erase(it);
}
}
}
return static_cast<std::uint32_t>(AndroidBitmap_unlockPixels(e, bitmap));
}
std::uint64_t b_AndroidBitmap_getDataSpace(Thread& t) {
Words w{t};
w.u32();
jobject bitmap = jni_object(w.u32());
using Fn = std::int32_t (*)(JNIEnv*, jobject);
static auto fn = reinterpret_cast<Fn>(dlsym(RTLD_DEFAULT, "AndroidBitmap_getDataSpace"));
return fn ? static_cast<std::uint32_t>(fn(jni_env(), bitmap)) : 0;
}
}
void pixels_register() {
register_host_fn(kAndroid_ANativeWindow_lock, &a_ANativeWindow_lock);
register_host_fn(kAndroid_ANativeWindow_unlockAndPost, &a_ANativeWindow_unlockAndPost);
#define R(name) register_host_fn(kBitmap_##name, &b_##name)
R(AndroidBitmap_getInfo);
R(AndroidBitmap_lockPixels);
R(AndroidBitmap_unlockPixels);
R(AndroidBitmap_getDataSpace);
#undef R
}
}
