#include "android_numbers.h"
#include "gl_bridge.h"
#include "jni_bridge.h"
#include "looper_callbacks.h"
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/configuration.h>
#include <android/native_window_jni.h>
#include <android/sensor.h>
#include <android/trace.h>
#include <climits>
#include <cstdlib>
#include <mutex>
namespace arm32 {
namespace {
#define H(kind, x) handles().get(HandleKind::kind, x)
#define PUT(kind, x) handles().put(HandleKind::kind, x)
template <class T>
T* ptr(std::uint32_t g) { return static_cast<T*>(guest_ptr(g)); }
std::mutex g_copies_lock;
std::unordered_map<std::uint32_t, std::pair<gaddr, std::uint32_t>> g_copies;
void forget_copy(std::uint32_t h) {
std::lock_guard<std::mutex> l(g_copies_lock);
auto it = g_copies.find(h);
if (it == g_copies.end()) return;
gmem().unmap(it->second.first, it->second.second);
g_copies.erase(it);
}
gaddr copy_for(std::uint32_t h, const void* data, std::size_t size) {
{
std::lock_guard<std::mutex> l(g_copies_lock);
auto it = g_copies.find(h);
if (it != g_copies.end()) return it->second.first;
}
std::int64_t g = gmem().map(0, static_cast<std::uint32_t>(size ? size : 1), kProtRead | kProtWrite, false, "[asset]");
if (g < 0) return 0;
if (size && data) std::memcpy(gmem().host(static_cast<gaddr>(g)), data, size);
std::lock_guard<std::mutex> l(g_copies_lock);
g_copies[h] = {static_cast<gaddr>(g), static_cast<std::uint32_t>(size ? size : 1)};
return static_cast<gaddr>(g);
}
std::uint64_t a_AAssetManager_fromJava(Thread& t) {
Words w{t};
w.u32();
return PUT(kAssetManager, AAssetManager_fromJava(jni_env(), jni_object(w.u32())));
}
std::uint64_t a_AAssetManager_open(Thread& t) {
Words w{t};
auto* m = static_cast<AAssetManager*>(H(kAssetManager, w.u32()));
auto* name = ptr<const char>(w.u32());
return PUT(kAsset, AAssetManager_open(m, name, static_cast<int>(w.u32())));
}
std::uint64_t a_AAssetManager_openDir(Thread& t) {
Words w{t};
auto* m = static_cast<AAssetManager*>(H(kAssetManager, w.u32()));
return PUT(kAssetDir, AAssetManager_openDir(m, ptr<const char>(w.u32())));
}
std::uint64_t a_AAssetDir_getNextFileName(Thread& t) {
Words w{t};
std::uint32_t h = w.u32();
const char* name = AAssetDir_getNextFileName(static_cast<AAssetDir*>(H(kAssetDir, h)));
if (!name) return 0;
gaddr buf = copy_for(h, nullptr, PATH_MAX);
if (!buf) return 0;
std::strncpy(reinterpret_cast<char*>(gmem().host(buf)), name, PATH_MAX - 1);
return buf;
}
std::uint64_t a_AAssetDir_rewind(Thread& t) {
Words w{t};
AAssetDir_rewind(static_cast<AAssetDir*>(H(kAssetDir, w.u32())));
return 0;
}
std::uint64_t a_AAssetDir_close(Thread& t) {
Words w{t};
std::uint32_t h = w.u32();
AAssetDir_close(static_cast<AAssetDir*>(handles().part(HandleKind::kAssetDir, h)));
forget_copy(h);
handles().drop(HandleKind::kAssetDir, h);
return 0;
}
std::uint64_t a_AAsset_close(Thread& t) {
Words w{t};
std::uint32_t h = w.u32();
AAsset_close(static_cast<AAsset*>(handles().part(HandleKind::kAsset, h)));
forget_copy(h);
handles().drop(HandleKind::kAsset, h);
return 0;
}
std::uint64_t a_AAsset_read(Thread& t) {
Words w{t};
auto* a = static_cast<AAsset*>(H(kAsset, w.u32()));
void* buf = guest_ptr(w.u32());
return static_cast<std::uint32_t>(AAsset_read(a, buf, w.u32()));
}
std::uint64_t a_AAsset_seek(Thread& t) {
Words w{t};
auto* a = static_cast<AAsset*>(H(kAsset, w.u32()));
auto offset = static_cast<std::int32_t>(w.u32());
return static_cast<std::uint32_t>(AAsset_seek(a, offset, static_cast<int>(w.u32())));
}
std::uint64_t a_AAsset_seek64(Thread& t) {
Words w{t};
auto* a = static_cast<AAsset*>(H(kAsset, w.u32()));
auto offset = static_cast<off64_t>(w.u64());
return static_cast<std::uint64_t>(AAsset_seek64(a, offset, static_cast<int>(w.u32())));
}
std::uint64_t a_AAsset_getLength(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(AAsset_getLength(static_cast<AAsset*>(H(kAsset, w.u32()))));
}
std::uint64_t a_AAsset_getLength64(Thread& t) {
Words w{t};
return static_cast<std::uint64_t>(AAsset_getLength64(static_cast<AAsset*>(H(kAsset, w.u32()))));
}
std::uint64_t a_AAsset_getRemainingLength(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(AAsset_getRemainingLength(static_cast<AAsset*>(H(kAsset, w.u32()))));
}
std::uint64_t a_AAsset_getRemainingLength64(Thread& t) {
Words w{t};
return static_cast<std::uint64_t>(AAsset_getRemainingLength64(static_cast<AAsset*>(H(kAsset, w.u32()))));
}
std::uint64_t a_AAsset_getBuffer(Thread& t) {
Words w{t};
std::uint32_t h = w.u32();
auto* a = static_cast<AAsset*>(H(kAsset, h));
const void* data = AAsset_getBuffer(a);
if (!data) return 0;
return copy_for(h, data, static_cast<std::size_t>(AAsset_getLength64(a)));
}
std::uint64_t a_AAsset_isAllocated(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(AAsset_isAllocated(static_cast<AAsset*>(H(kAsset, w.u32()))));
}
std::uint64_t a_AAsset_openFileDescriptor(Thread& t) {
Words w{t};
auto* a = static_cast<AAsset*>(H(kAsset, w.u32()));
gaddr start = w.u32(), length = w.u32();
off_t s = 0, n = 0;
int fd = AAsset_openFileDescriptor(a, &s, &n);
if (start) *gmem().ptr<std::int32_t>(start) = static_cast<std::int32_t>(s);
if (length) *gmem().ptr<std::int32_t>(length) = static_cast<std::int32_t>(n);
return static_cast<std::uint32_t>(fd);
}
std::uint64_t a_AAsset_openFileDescriptor64(Thread& t) {
Words w{t};
auto* a = static_cast<AAsset*>(H(kAsset, w.u32()));
auto* start = ptr<off64_t>(w.u32());
auto* length = ptr<off64_t>(w.u32());
return static_cast<std::uint32_t>(AAsset_openFileDescriptor64(a, start, length));
}
std::uint64_t a_AConfiguration_new(Thread&) { return PUT(kConfiguration, AConfiguration_new()); }
std::uint64_t a_AConfiguration_delete(Thread& t) {
Words w{t};
std::uint32_t h = w.u32();
AConfiguration_delete(static_cast<AConfiguration*>(handles().part(HandleKind::kConfiguration, h)));
handles().drop(HandleKind::kConfiguration, h);
return 0;
}
std::uint64_t a_AConfiguration_fromAssetManager(Thread& t) {
Words w{t};
auto* c = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
AConfiguration_fromAssetManager(c, static_cast<AAssetManager*>(H(kAssetManager, w.u32())));
return 0;
}
std::uint64_t a_AConfiguration_getDensity(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(AConfiguration_getDensity(static_cast<AConfiguration*>(H(kConfiguration, w.u32()))));
}
std::uint64_t a_AConfiguration_getOrientation(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(AConfiguration_getOrientation(static_cast<AConfiguration*>(H(kConfiguration, w.u32()))));
}
#define CONFIG_I32(name)                                                                  \
std::uint64_t a_AConfiguration_##name(Thread& t) {                                   \
Words w{t};                                                                       \
return static_cast<std::uint32_t>(                                                \
AConfiguration_##name(static_cast<AConfiguration*>(H(kConfiguration, w.u32())))); \
}
CONFIG_I32(getMcc)
CONFIG_I32(getMnc)
CONFIG_I32(getTouchscreen)
CONFIG_I32(getKeyboard)
CONFIG_I32(getNavigation)
CONFIG_I32(getKeysHidden)
CONFIG_I32(getNavHidden)
CONFIG_I32(getSdkVersion)
CONFIG_I32(getScreenSize)
CONFIG_I32(getScreenLong)
CONFIG_I32(getUiModeType)
CONFIG_I32(getUiModeNight)
CONFIG_I32(getScreenWidthDp)
CONFIG_I32(getScreenHeightDp)
CONFIG_I32(getSmallestScreenWidthDp)
CONFIG_I32(getLayoutDirection)
#undef CONFIG_I32
#define CONFIG_SET(name)                                                                  \
std::uint64_t a_AConfiguration_##name(Thread& t) {                                   \
Words w{t};                                                                       \
auto* c = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));               \
AConfiguration_##name(c, static_cast<int32_t>(w.u32()));                          \
return 0;                                                                         \
}
CONFIG_SET(setMcc)
CONFIG_SET(setMnc)
CONFIG_SET(setOrientation)
CONFIG_SET(setTouchscreen)
CONFIG_SET(setDensity)
CONFIG_SET(setKeyboard)
CONFIG_SET(setNavigation)
CONFIG_SET(setKeysHidden)
CONFIG_SET(setNavHidden)
CONFIG_SET(setSdkVersion)
CONFIG_SET(setScreenSize)
CONFIG_SET(setScreenLong)
CONFIG_SET(setUiModeType)
CONFIG_SET(setUiModeNight)
CONFIG_SET(setScreenWidthDp)
CONFIG_SET(setScreenHeightDp)
CONFIG_SET(setSmallestScreenWidthDp)
CONFIG_SET(setLayoutDirection)
#undef CONFIG_SET
std::uint64_t a_AConfiguration_setLanguage(Thread& t) {
Words w{t};
auto* c = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
AConfiguration_setLanguage(c, ptr<const char>(w.u32()));
return 0;
}
std::uint64_t a_AConfiguration_setCountry(Thread& t) {
Words w{t};
auto* c = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
AConfiguration_setCountry(c, ptr<const char>(w.u32()));
return 0;
}
std::uint64_t a_AConfiguration_copy(Thread& t) {
Words w{t};
auto* out = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
auto* in = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
AConfiguration_copy(out, in);
return 0;
}
std::uint64_t a_AConfiguration_diff(Thread& t) {
Words w{t};
auto* a = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
auto* b = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
return static_cast<std::uint32_t>(AConfiguration_diff(a, b));
}
std::uint64_t a_AConfiguration_match(Thread& t) {
Words w{t};
auto* base = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
auto* requested = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
return static_cast<std::uint32_t>(AConfiguration_match(base, requested));
}
std::uint64_t a_AConfiguration_isBetterThan(Thread& t) {
Words w{t};
auto* base = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
auto* test = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
auto* requested = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
return static_cast<std::uint32_t>(AConfiguration_isBetterThan(base, test, requested));
}
std::uint64_t a_AConfiguration_getLanguage(Thread& t) {
Words w{t};
auto* c = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
AConfiguration_getLanguage(c, ptr<char>(w.u32()));
return 0;
}
std::uint64_t a_AConfiguration_getCountry(Thread& t) {
Words w{t};
auto* c = static_cast<AConfiguration*>(H(kConfiguration, w.u32()));
AConfiguration_getCountry(c, ptr<char>(w.u32()));
return 0;
}
std::uint64_t a_ANativeWindow_fromSurface(Thread& t) {
Words w{t};
w.u32();
ANativeWindow* win = ANativeWindow_fromSurface(jni_env(), jni_object(w.u32()));
return PUT(kWindow, win);
}
std::uint64_t a_ANativeWindow_acquire(Thread& t) {
Words w{t};
ANativeWindow_acquire(static_cast<ANativeWindow*>(H(kWindow, w.u32())));
return 0;
}
std::uint64_t a_ANativeWindow_release(Thread& t) {
Words w{t};
ANativeWindow_release(static_cast<ANativeWindow*>(H(kWindow, w.u32())));
return 0;
}
std::uint64_t a_ANativeWindow_getWidth(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ANativeWindow_getWidth(static_cast<ANativeWindow*>(H(kWindow, w.u32()))));
}
std::uint64_t a_ANativeWindow_getHeight(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ANativeWindow_getHeight(static_cast<ANativeWindow*>(H(kWindow, w.u32()))));
}
std::uint64_t a_ANativeWindow_getFormat(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ANativeWindow_getFormat(static_cast<ANativeWindow*>(H(kWindow, w.u32()))));
}
std::uint64_t a_ANativeWindow_setBuffersGeometry(Thread& t) {
Words w{t};
auto* win = static_cast<ANativeWindow*>(H(kWindow, w.u32()));
auto width = static_cast<int32_t>(w.u32());
auto height = static_cast<int32_t>(w.u32());
return static_cast<std::uint32_t>(ANativeWindow_setBuffersGeometry(win, width, height, static_cast<int32_t>(w.u32())));
}
std::uint64_t a_ASensorManager_getInstance(Thread&) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
return PUT(kSensorManager, ASensorManager_getInstance());
#pragma clang diagnostic pop
}
std::uint64_t a_ASensorManager_getSensorList(Thread& t) {
Words w{t};
auto* m = static_cast<ASensorManager*>(H(kSensorManager, w.u32()));
gaddr out = w.u32();
ASensorList list = nullptr;
int n = ASensorManager_getSensorList(m, &list);
if (n < 0) return static_cast<std::uint32_t>(n);
gaddr array = arena_alloc(static_cast<std::size_t>(n) * 4 + 4);
for (int i = 0; i < n; ++i) *gmem().ptr<std::uint32_t>(array + static_cast<gaddr>(i) * 4) = PUT(kSensor, list[i]);
if (out) *gmem().ptr<std::uint32_t>(out) = array;
return static_cast<std::uint32_t>(n);
}
std::uint64_t a_ASensorManager_getDefaultSensor(Thread& t) {
Words w{t};
auto* m = static_cast<ASensorManager*>(H(kSensorManager, w.u32()));
return PUT(kSensor, ASensorManager_getDefaultSensor(m, static_cast<int>(w.u32())));
}
std::uint64_t a_ASensorManager_getDefaultSensorEx(Thread& t) {
Words w{t};
auto* m = static_cast<ASensorManager*>(H(kSensorManager, w.u32()));
auto type = static_cast<int>(w.u32());
return PUT(kSensor, ASensorManager_getDefaultSensorEx(m, type, (w.u32() & 0xff) != 0));
}
std::uint64_t a_ASensorManager_createEventQueue(Thread& t) {
Words w{t};
auto* m = static_cast<ASensorManager*>(H(kSensorManager, w.u32()));
auto* looper = static_cast<ALooper*>(H(kLooper, w.u32()));
auto ident = static_cast<int>(w.u32());
gaddr fn = w.u32();
gaddr data = w.u32();
const LooperCallback cb = add_looper_callback(fn, data);
ASensorEventQueue* q = ASensorManager_createEventQueue(m, looper, ident, cb.fn, cb.data);
if (q) keep_looper_callback(cb, q, -1);
else drop_looper_callback(cb);
return PUT(kSensorQueue, q);
}
std::uint64_t a_ASensorManager_destroyEventQueue(Thread& t) {
Words w{t};
auto* m = static_cast<ASensorManager*>(H(kSensorManager, w.u32()));
std::uint32_t q = w.u32();
auto* queue = static_cast<ASensorEventQueue*>(handles().part(HandleKind::kSensorQueue, q));
drop_looper_callback(queue, -1);
int r = ASensorManager_destroyEventQueue(m, queue);
handles().drop(HandleKind::kSensorQueue, q);
return static_cast<std::uint32_t>(r);
}
std::uint64_t a_ASensorEventQueue_enableSensor(Thread& t) {
Words w{t};
auto* q = static_cast<ASensorEventQueue*>(H(kSensorQueue, w.u32()));
return static_cast<std::uint32_t>(ASensorEventQueue_enableSensor(q, static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensorEventQueue_disableSensor(Thread& t) {
Words w{t};
auto* q = static_cast<ASensorEventQueue*>(H(kSensorQueue, w.u32()));
return static_cast<std::uint32_t>(ASensorEventQueue_disableSensor(q, static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensorEventQueue_setEventRate(Thread& t) {
Words w{t};
auto* q = static_cast<ASensorEventQueue*>(H(kSensorQueue, w.u32()));
auto* s = static_cast<const ASensor*>(H(kSensor, w.u32()));
return static_cast<std::uint32_t>(ASensorEventQueue_setEventRate(q, s, static_cast<int32_t>(w.u32())));
}
std::uint64_t a_ASensorEventQueue_hasEvents(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ASensorEventQueue_hasEvents(static_cast<ASensorEventQueue*>(H(kSensorQueue, w.u32()))));
}
std::uint64_t a_ASensorEventQueue_getEvents(Thread& t) {
static_assert(sizeof(ASensorEvent) == 104, "ASensorEvent must keep its 32-bit layout");
Words w{t};
auto* q = static_cast<ASensorEventQueue*>(H(kSensorQueue, w.u32()));
auto* events = ptr<ASensorEvent>(w.u32());
return static_cast<std::uint32_t>(ASensorEventQueue_getEvents(q, events, w.u32()));
}
std::uint64_t a_ASensor_getName(Thread& t) {
Words w{t};
return arena_string(ASensor_getName(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_getVendor(Thread& t) {
Words w{t};
return arena_string(ASensor_getVendor(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_getType(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ASensor_getType(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_getResolution(Thread& t) {
Words w{t};
return float_bits(ASensor_getResolution(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_getMinDelay(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ASensor_getMinDelay(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_getFifoMaxEventCount(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ASensor_getFifoMaxEventCount(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_getFifoReservedEventCount(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ASensor_getFifoReservedEventCount(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_getReportingMode(Thread& t) {
Words w{t};
return static_cast<std::uint32_t>(ASensor_getReportingMode(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_getStringType(Thread& t) {
Words w{t};
return arena_string(ASensor_getStringType(static_cast<const ASensor*>(H(kSensor, w.u32()))));
}
std::uint64_t a_ASensor_isWakeUpSensor(Thread& t) {
Words w{t};
return ASensor_isWakeUpSensor(static_cast<const ASensor*>(H(kSensor, w.u32())));
}
std::uint64_t a_ATrace_beginSection(Thread& t) {
Words w{t};
ATrace_beginSection(ptr<const char>(w.u32()));
return 0;
}
std::uint64_t a_ATrace_endSection(Thread&) {
ATrace_endSection();
return 0;
}
std::uint64_t a_ATrace_isEnabled(Thread&) { return ATrace_isEnabled(); }
}
void android_register() {
#define R(name) register_host_fn(kAndroid_##name, &a_##name)
R(AAssetManager_fromJava);
R(AAssetManager_open);
R(AAssetManager_openDir);
R(AAssetDir_getNextFileName);
R(AAssetDir_close);
R(AAsset_close);
R(AAsset_read);
R(AAsset_seek);
R(AAsset_seek64);
R(AAsset_getLength);
R(AAsset_getLength64);
R(AAsset_getRemainingLength);
R(AAsset_getRemainingLength64);
R(AAsset_getBuffer);
R(AAsset_openFileDescriptor);
R(AAsset_openFileDescriptor64);
R(AConfiguration_new);
R(AConfiguration_delete);
R(AConfiguration_fromAssetManager);
R(AConfiguration_getDensity);
R(AConfiguration_getOrientation);
R(AConfiguration_getLanguage);
R(AConfiguration_getCountry);
R(AConfiguration_getMcc);
R(AConfiguration_getMnc);
R(AConfiguration_getTouchscreen);
R(AConfiguration_getKeyboard);
R(AConfiguration_getNavigation);
R(AConfiguration_getKeysHidden);
R(AConfiguration_getNavHidden);
R(AConfiguration_getSdkVersion);
R(AConfiguration_getScreenSize);
R(AConfiguration_getScreenLong);
R(AConfiguration_getUiModeType);
R(AConfiguration_getUiModeNight);
R(AConfiguration_getScreenWidthDp);
R(AConfiguration_getScreenHeightDp);
R(AConfiguration_getSmallestScreenWidthDp);
R(AConfiguration_getLayoutDirection);
R(AConfiguration_copy);
R(AConfiguration_diff);
R(AConfiguration_match);
R(AConfiguration_isBetterThan);
R(ANativeWindow_fromSurface);
R(ANativeWindow_acquire);
R(ANativeWindow_release);
R(ANativeWindow_getWidth);
R(ANativeWindow_getHeight);
R(ANativeWindow_getFormat);
R(ANativeWindow_setBuffersGeometry);
R(ASensorManager_getInstance);
R(ASensorManager_getSensorList);
R(ASensorManager_getDefaultSensor);
R(ASensorManager_createEventQueue);
R(ASensorManager_destroyEventQueue);
R(ASensorEventQueue_enableSensor);
R(ASensorEventQueue_disableSensor);
R(ASensorEventQueue_setEventRate);
R(ASensorEventQueue_hasEvents);
R(ASensorEventQueue_getEvents);
R(ASensor_getName);
R(ASensor_getVendor);
R(ASensor_getType);
R(ASensor_getResolution);
R(ASensor_getMinDelay);
R(AAsset_isAllocated);
R(AAssetDir_rewind);
R(AConfiguration_setMcc);
R(AConfiguration_setMnc);
R(AConfiguration_setLanguage);
R(AConfiguration_setCountry);
R(AConfiguration_setOrientation);
R(AConfiguration_setTouchscreen);
R(AConfiguration_setDensity);
R(AConfiguration_setKeyboard);
R(AConfiguration_setNavigation);
R(AConfiguration_setKeysHidden);
R(AConfiguration_setNavHidden);
R(AConfiguration_setSdkVersion);
R(AConfiguration_setScreenSize);
R(AConfiguration_setScreenLong);
R(AConfiguration_setUiModeType);
R(AConfiguration_setUiModeNight);
R(AConfiguration_setScreenWidthDp);
R(AConfiguration_setScreenHeightDp);
R(AConfiguration_setSmallestScreenWidthDp);
R(AConfiguration_setLayoutDirection);
R(ASensorManager_getDefaultSensorEx);
R(ASensor_getFifoMaxEventCount);
R(ASensor_getFifoReservedEventCount);
R(ASensor_getReportingMode);
R(ASensor_getStringType);
R(ASensor_isWakeUpSensor);
R(ATrace_beginSection);
R(ATrace_endSection);
R(ATrace_isEnabled);
#undef R
}
}
