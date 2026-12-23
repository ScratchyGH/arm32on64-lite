#include "native_activity.h"
#include "android_numbers.h"
#include "gl_bridge.h"
#include "jni_bridge.h"
#include <android/native_activity.h>
#include <jni.h>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>
namespace arm32 {
namespace {
#define H(kind, x) handles().get(HandleKind::kind, x)
#define PUT(kind, x) handles().put(HandleKind::kind, x)
struct GuestActivity {
std::uint32_t callbacks;
std::uint32_t vm;
std::uint32_t env;
std::uint32_t clazz;
std::uint32_t internal_data_path;
std::uint32_t external_data_path;
std::int32_t sdk_version;
std::uint32_t instance;
std::uint32_t asset_manager;
std::uint32_t obb_path;
};
static_assert(sizeof(GuestActivity) == 40, "ANativeActivity is ten words for a 32-bit app");
enum Callback : unsigned {
kOnStart, kOnResume, kOnSaveInstanceState, kOnPause, kOnStop, kOnDestroy, kOnWindowFocusChanged,
kOnNativeWindowCreated, kOnNativeWindowResized, kOnNativeWindowRedrawNeeded, kOnNativeWindowDestroyed,
kOnInputQueueCreated, kOnInputQueueDestroyed, kOnContentRectChanged, kOnConfigurationChanged, kOnLowMemory,
kCallbackCount
};
static_assert(sizeof(ANativeActivityCallbacks) == kCallbackCount * sizeof(void*), "every host callback is listed");
constexpr std::uint32_t kCallbacksAt = sizeof(GuestActivity);
constexpr std::uint32_t kRectAt = kCallbacksAt + kCallbackCount * 4;
constexpr std::uint32_t kBlockSize = kRectAt + 16;
struct Activity {
ANativeActivity* host = nullptr;
gaddr guest = 0;
std::uint32_t clazz = 0;
std::vector<gaddr> strings;
};
std::mutex g_lock;
std::unordered_map<ANativeActivity*, Activity> g_by_host;
std::unordered_map<gaddr, ANativeActivity*> g_by_guest;
bool find(ANativeActivity* host, Callback which, gaddr& guest, gaddr& fn) {
std::lock_guard<std::mutex> l(g_lock);
auto it = g_by_host.find(host);
if (it == g_by_host.end()) return false;
guest = it->second.guest;
fn = *gmem().ptr<std::uint32_t>(guest + kCallbacksAt + which * 4);
return true;
}
void forward(ANativeActivity* host, Callback which, std::initializer_list<std::uint32_t> args = {}) {
gaddr guest = 0, fn = 0;
if (!find(host, which, guest, fn) || !fn) return;
std::uint32_t words[4] = {guest, 0, 0, 0};
std::size_t n = 1;
for (std::uint32_t a : args) words[n++] = a;
switch (n) {
case 1: jni_call_native(fn, {words[0]}); break;
case 2: jni_call_native(fn, {words[0], words[1]}); break;
default: jni_call_native(fn, {words[0], words[1], words[2]}); break;
}
}
void on_start(ANativeActivity* a) { forward(a, kOnStart); }
void on_resume(ANativeActivity* a) { forward(a, kOnResume); }
void on_pause(ANativeActivity* a) { forward(a, kOnPause); }
void on_stop(ANativeActivity* a) { forward(a, kOnStop); }
void on_configuration_changed(ANativeActivity* a) { forward(a, kOnConfigurationChanged); }
void on_low_memory(ANativeActivity* a) { forward(a, kOnLowMemory); }
void on_window_focus_changed(ANativeActivity* a, int focused) {
forward(a, kOnWindowFocusChanged, {static_cast<std::uint32_t>(focused)});
}
void on_window_created(ANativeActivity* a, ANativeWindow* w) { forward(a, kOnNativeWindowCreated, {PUT(kWindow, w)}); }
void on_window_resized(ANativeActivity* a, ANativeWindow* w) {
forward(a, kOnNativeWindowResized, {PUT(kWindow, w)});
}
void on_window_redraw_needed(ANativeActivity* a, ANativeWindow* w) { forward(a, kOnNativeWindowRedrawNeeded, {PUT(kWindow, w)}); }
void on_window_destroyed(ANativeActivity* a, ANativeWindow* w) { forward(a, kOnNativeWindowDestroyed, {PUT(kWindow, w)}); }
void on_input_queue_created(ANativeActivity* a, AInputQueue* q) { forward(a, kOnInputQueueCreated, {PUT(kInputQueue, q)}); }
void on_input_queue_destroyed(ANativeActivity* a, AInputQueue* q) {
const std::uint32_t h = PUT(kInputQueue, q);
forward(a, kOnInputQueueDestroyed, {h});
handles().drop(HandleKind::kInputQueue, h);
}
void on_content_rect_changed(ANativeActivity* a, const ARect* rect) {
gaddr guest = 0, fn = 0;
if (!find(a, kOnContentRectChanged, guest, fn) || !fn || !rect) return;
std::memcpy(gmem().host(guest + kRectAt), rect, sizeof(ARect));
jni_call_native(fn, {guest, guest + kRectAt});
}
void* on_save_instance_state(ANativeActivity* a, size_t* out_size) {
*out_size = 0;
gaddr guest = 0, fn = 0;
if (!find(a, kOnSaveInstanceState, guest, fn) || !fn) return nullptr;
Guest& g = Guest::get();
const gaddr size_word = g.malloc(4);
if (!size_word) return nullptr;
*gmem().ptr<std::uint32_t>(size_word) = 0;
const auto state = static_cast<gaddr>(jni_call_native(fn, {guest, size_word}));
const std::uint32_t size = *gmem().ptr<std::uint32_t>(size_word);
g.free(size_word);
if (!state) return nullptr;
void* copy = size ? std::malloc(size) : nullptr;
if (copy) {
std::memcpy(copy, gmem().host(state), size);
*out_size = size;
}
g.free(state);
return copy;
}
void on_destroy(ANativeActivity* a) {
forward(a, kOnDestroy);
Activity gone;
{
std::lock_guard<std::mutex> l(g_lock);
auto it = g_by_host.find(a);
if (it == g_by_host.end()) return;
gone = std::move(it->second);
g_by_host.erase(it);
g_by_guest.erase(gone.guest);
}
Guest& g = Guest::get();
for (gaddr s : gone.strings) g.free(s);
g.free(gone.guest);
jni_delete_global(gone.clazz);
}
std::uint32_t path_copy(Activity& act, const char* path) {
if (!path) return 0;
const gaddr s = Guest::get().strdup(path);
if (s) act.strings.push_back(s);
return s;
}
ANativeActivity* host_activity(std::uint32_t guest) {
std::lock_guard<std::mutex> l(g_lock);
auto it = g_by_guest.find(guest);
return it == g_by_guest.end() ? nullptr : it->second;
}
std::uint64_t a_ANativeActivity_finish(Thread& t) {
Words w{t};
if (ANativeActivity* a = host_activity(w.u32())) ANativeActivity_finish(a);
return 0;
}
std::uint64_t a_ANativeActivity_setWindowFormat(Thread& t) {
Words w{t};
ANativeActivity* a = host_activity(w.u32());
const auto format = static_cast<int32_t>(w.u32());
if (a) ANativeActivity_setWindowFormat(a, format);
return 0;
}
std::uint64_t a_ANativeActivity_setWindowFlags(Thread& t) {
Words w{t};
ANativeActivity* a = host_activity(w.u32());
const std::uint32_t add = w.u32();
const std::uint32_t remove = w.u32();
if (a) ANativeActivity_setWindowFlags(a, add, remove);
return 0;
}
std::uint64_t a_ANativeActivity_showSoftInput(Thread& t) {
Words w{t};
ANativeActivity* a = host_activity(w.u32());
const std::uint32_t flags = w.u32();
if (a) ANativeActivity_showSoftInput(a, flags);
return 0;
}
std::uint64_t a_ANativeActivity_hideSoftInput(Thread& t) {
Words w{t};
ANativeActivity* a = host_activity(w.u32());
const std::uint32_t flags = w.u32();
if (a) ANativeActivity_hideSoftInput(a, flags);
return 0;
}
}
bool native_activity_create(ANativeActivity* host, gaddr on_create, const void* saved, std::size_t saved_size) {
Guest& g = Guest::get();
if (!g.try_current()) return false;
const gaddr block = g.malloc(kBlockSize);
if (!block) return false;
std::memset(gmem().host(block), 0, kBlockSize);
Activity act;
act.host = host;
act.guest = block;
act.clazz = jni_new_global(host->clazz);
GuestActivity ga{};
ga.callbacks = block + kCallbacksAt;
ga.vm = jni_guest_vm();
ga.env = jni_guest_env();
ga.clazz = act.clazz;
ga.internal_data_path = path_copy(act, host->internalDataPath);
ga.external_data_path = path_copy(act, host->externalDataPath);
ga.sdk_version = host->sdkVersion;
ga.asset_manager = PUT(kAssetManager, host->assetManager);
ga.obb_path = path_copy(act, host->obbPath);
std::memcpy(gmem().host(block), &ga, sizeof ga);
{
std::lock_guard<std::mutex> l(g_lock);
g_by_host[host] = act;
g_by_guest[block] = host;
}
ANativeActivityCallbacks* cb = host->callbacks;
cb->onStart = on_start;
cb->onResume = on_resume;
cb->onSaveInstanceState = on_save_instance_state;
cb->onPause = on_pause;
cb->onStop = on_stop;
cb->onDestroy = on_destroy;
cb->onWindowFocusChanged = on_window_focus_changed;
cb->onNativeWindowCreated = on_window_created;
cb->onNativeWindowResized = on_window_resized;
cb->onNativeWindowRedrawNeeded = on_window_redraw_needed;
cb->onNativeWindowDestroyed = on_window_destroyed;
cb->onInputQueueCreated = on_input_queue_created;
cb->onInputQueueDestroyed = on_input_queue_destroyed;
cb->onContentRectChanged = on_content_rect_changed;
cb->onConfigurationChanged = on_configuration_changed;
cb->onLowMemory = on_low_memory;
gaddr state = 0;
if (saved && saved_size) {
state = g.malloc(static_cast<std::uint32_t>(saved_size));
if (state) std::memcpy(gmem().host(state), saved, saved_size);
}
jni_call_native(on_create, {block, state, state ? static_cast<std::uint32_t>(saved_size) : 0});
if (state) g.free(state);
return true;
}
void native_activity_register() {
#define R(name) register_host_fn(kAndroid_##name, &a_##name)
R(ANativeActivity_finish);
R(ANativeActivity_setWindowFormat);
R(ANativeActivity_setWindowFlags);
R(ANativeActivity_showSoftInput);
R(ANativeActivity_hideSoftInput);
#undef R
}
}
