#include "android_numbers.h"
#include "gl_bridge.h"
#include "looper_callbacks.h"
#include "own_fds.h"
#include "settings.h"
#include <android/input.h>
#include <android/keycodes.h>
#include <android/looper.h>
#include <atomic>
#include <deque>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
namespace arm32 {
namespace {
#define H(kind, x) handles().get(HandleKind::kind, x)
#define PUT(kind, x) handles().put(HandleKind::kind, x)
void* as_host(std::uint32_t g) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(g)); }
std::uint32_t as_guest(void* p) { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(p)); }
struct GuestCallback {
gaddr fn;
gaddr data;
};
std::mutex g_callbacks_lock;
std::map<std::uintptr_t, GuestCallback> g_callbacks;
std::map<std::pair<const void*, int>, std::uintptr_t> g_callback_owners;
int call_guest_callback(int fd, int events, void* p) {
GuestCallback cb;
{
std::lock_guard<std::mutex> l(g_callbacks_lock);
auto it = g_callbacks.find(reinterpret_cast<std::uintptr_t>(p));
if (it == g_callbacks.end()) return 1;
cb = it->second;
}
Thread* t = Guest::get().try_current();
if (!t) return 0;
return static_cast<int>(static_cast<std::uint32_t>(t->call(cb.fn, {static_cast<std::uint32_t>(fd), static_cast<std::uint32_t>(events), cb.data})));
}
}
LooperCallback add_looper_callback(gaddr fn, gaddr data) {
if (!fn) return {nullptr, as_host(data)};
std::lock_guard<std::mutex> l(g_callbacks_lock);
static std::uintptr_t next = 1;
g_callbacks[next] = {fn, data};
return {&call_guest_callback, reinterpret_cast<void*>(next++)};
}
void keep_looper_callback(const LooperCallback& cb, const void* owner, int fd) {
drop_looper_callback(owner, fd);
if (!cb.fn) return;
std::lock_guard<std::mutex> l(g_callbacks_lock);
g_callback_owners[{owner, fd}] = reinterpret_cast<std::uintptr_t>(cb.data);
}
void drop_looper_callback(const LooperCallback& cb) {
if (!cb.fn) return;
std::lock_guard<std::mutex> l(g_callbacks_lock);
g_callbacks.erase(reinterpret_cast<std::uintptr_t>(cb.data));
}
void drop_looper_callback(const void* owner, int fd) {
std::lock_guard<std::mutex> l(g_callbacks_lock);
auto it = g_callback_owners.find({owner, fd});
if (it == g_callback_owners.end()) return;
g_callbacks.erase(it->second);
g_callback_owners.erase(it);
}
namespace {
std::uint64_t a_ALooper_forThread(Thread&) { return PUT(kLooper, ALooper_forThread()); }
std::uint64_t a_ALooper_prepare(Thread& t) {
Words w{t};
return PUT(kLooper, ALooper_prepare(static_cast<int>(w.u32())));
}
std::uint64_t a_ALooper_acquire(Thread& t) {
Words w{t};
ALooper_acquire(static_cast<ALooper*>(H(kLooper, w.u32())));
return 0;
}
std::uint64_t a_ALooper_release(Thread& t) {
Words w{t};
ALooper_release(static_cast<ALooper*>(H(kLooper, w.u32())));
return 0;
}
std::uint64_t a_ALooper_wake(Thread& t) {
Words w{t};
ALooper_wake(static_cast<ALooper*>(H(kLooper, w.u32())));
return 0;
}
std::uint64_t a_ALooper_addFd(Thread& t) {
Words w{t};
auto* looper = static_cast<ALooper*>(H(kLooper, w.u32()));
const auto fd = static_cast<int>(w.u32());
const auto ident = static_cast<int>(w.u32());
const auto events = static_cast<int>(w.u32());
const gaddr fn = w.u32();
const gaddr data = w.u32();
const LooperCallback cb = add_looper_callback(fn, data);
const int r = ALooper_addFd(looper, fd, ident, events, cb.fn, cb.data);
if (r == 1) keep_looper_callback(cb, looper, fd);
else drop_looper_callback(cb);
return static_cast<std::uint32_t>(r);
}
std::uint64_t a_ALooper_removeFd(Thread& t) {
Words w{t};
auto* looper = static_cast<ALooper*>(H(kLooper, w.u32()));
const auto fd = static_cast<int>(w.u32());
const int r = ALooper_removeFd(looper, fd);
drop_looper_callback(looper, fd);
return static_cast<std::uint32_t>(r);
}
template <class Poll>
std::uint64_t poll(Thread& t, Poll fn) {
Words w{t};
const auto timeout = static_cast<int>(w.u32());
auto* out_fd = static_cast<int*>(guest_ptr(w.u32()));
auto* out_events = static_cast<int*>(guest_ptr(w.u32()));
const gaddr out_data = w.u32();
void* data = nullptr;
const int r = fn(timeout, out_fd, out_events, &data);
if (out_data) *gmem().ptr<std::uint32_t>(out_data) = as_guest(data);
return static_cast<std::uint32_t>(r);
}
std::uint64_t a_ALooper_pollOnce(Thread& t) { return poll(t, ALooper_pollOnce); }
std::uint64_t a_ALooper_pollAll(Thread& t) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
return poll(t, ALooper_pollOnce);
#pragma clang diagnostic pop
}
std::uint64_t a_AInputQueue_attachLooper(Thread& t) {
Words w{t};
auto* queue = static_cast<AInputQueue*>(H(kInputQueue, w.u32()));
auto* looper = static_cast<ALooper*>(H(kLooper, w.u32()));
const auto ident = static_cast<int>(w.u32());
const gaddr fn = w.u32();
const gaddr data = w.u32();
const LooperCallback cb = add_looper_callback(fn, data);
AInputQueue_attachLooper(queue, looper, ident, cb.fn, cb.data);
keep_looper_callback(cb, queue, -1);
return 0;
}
std::uint64_t a_AInputQueue_detachLooper(Thread& t) {
Words w{t};
auto* queue = static_cast<AInputQueue*>(H(kInputQueue, w.u32()));
AInputQueue_detachLooper(queue);
drop_looper_callback(queue, -1);
return 0;
}
std::uint64_t a_AInputQueue_hasEvents(Thread& t) {
Words w{t};
auto* queue = static_cast<AInputQueue*>(H(kInputQueue, w.u32()));
return static_cast<std::uint32_t>(AInputQueue_hasEvents(queue));
}
std::uint64_t a_AInputQueue_getEvent(Thread& t) {
Words w{t};
auto* queue = static_cast<AInputQueue*>(H(kInputQueue, w.u32()));
const gaddr out = w.u32();
AInputEvent* given = nullptr;
const int r = AInputQueue_getEvent(queue, &given);
if (out) *gmem().ptr<std::uint32_t>(out) = r >= 0 ? PUT(kInputEvent, given) : 0;
return static_cast<std::uint32_t>(r);
}
std::uint64_t a_AInputQueue_preDispatchEvent(Thread& t) {
Words w{t};
auto* queue = static_cast<AInputQueue*>(H(kInputQueue, w.u32()));
const std::uint32_t h = w.u32();
const int r = AInputQueue_preDispatchEvent(queue, static_cast<AInputEvent*>(handles().part(HandleKind::kInputEvent, h)));
if (r) handles().drop(HandleKind::kInputEvent, h);
else handles().join(HandleKind::kInputEvent, h);
return static_cast<std::uint32_t>(r);
}
std::uint64_t a_AInputQueue_finishEvent(Thread& t) {
Words w{t};
auto* queue = static_cast<AInputQueue*>(H(kInputQueue, w.u32()));
const std::uint32_t h = w.u32();
auto handled = static_cast<int>(w.u32());
auto* real = static_cast<AInputEvent*>(handles().part(HandleKind::kInputEvent, h));
if (real) AInputQueue_finishEvent(queue, real, handled);
handles().drop(HandleKind::kInputEvent, h);
return 0;
}
const AInputEvent* event(std::uint32_t h) { return static_cast<const AInputEvent*>(H(kInputEvent, h)); }
#define EVENT_GETTER(name, result)                       \
std::uint64_t a_##name(Thread& t) {                 \
Words w{t};                                      \
return result(name(event(w.u32())));             \
}
#define EVENT_I32(name) EVENT_GETTER(name, static_cast<std::uint32_t>)
#define EVENT_I64(name) EVENT_GETTER(name, static_cast<std::uint64_t>)
#define EVENT_F(name) EVENT_GETTER(name, float_bits)
#define POINTER_F(name)                                  \
std::uint64_t a_##name(Thread& t) {                 \
Words w{t};                                      \
const AInputEvent* e = event(w.u32());           \
return float_bits(name(e, w.u32()));             \
}
#define HISTORY_F(name)                                  \
std::uint64_t a_##name(Thread& t) {                 \
Words w{t};                                      \
const AInputEvent* e = event(w.u32());           \
const std::size_t p = w.u32();                   \
return float_bits(name(e, p, w.u32()));          \
}
EVENT_I32(AInputEvent_getType)
EVENT_I32(AInputEvent_getDeviceId)
EVENT_I32(AInputEvent_getSource)
EVENT_I32(AKeyEvent_getAction)
EVENT_I32(AKeyEvent_getFlags)
EVENT_I32(AKeyEvent_getKeyCode)
EVENT_I32(AKeyEvent_getScanCode)
EVENT_I32(AKeyEvent_getMetaState)
EVENT_I32(AKeyEvent_getRepeatCount)
EVENT_I64(AKeyEvent_getDownTime)
EVENT_I64(AKeyEvent_getEventTime)
EVENT_I32(AMotionEvent_getAction)
EVENT_I32(AMotionEvent_getFlags)
EVENT_I32(AMotionEvent_getMetaState)
EVENT_I32(AMotionEvent_getButtonState)
EVENT_I32(AMotionEvent_getEdgeFlags)
EVENT_I64(AMotionEvent_getDownTime)
EVENT_I64(AMotionEvent_getEventTime)
EVENT_F(AMotionEvent_getXOffset)
EVENT_F(AMotionEvent_getYOffset)
EVENT_F(AMotionEvent_getXPrecision)
EVENT_F(AMotionEvent_getYPrecision)
EVENT_I32(AMotionEvent_getPointerCount)
EVENT_I32(AMotionEvent_getHistorySize)
POINTER_F(AMotionEvent_getRawX)
POINTER_F(AMotionEvent_getRawY)
POINTER_F(AMotionEvent_getX)
POINTER_F(AMotionEvent_getY)
POINTER_F(AMotionEvent_getPressure)
POINTER_F(AMotionEvent_getSize)
POINTER_F(AMotionEvent_getTouchMajor)
POINTER_F(AMotionEvent_getTouchMinor)
POINTER_F(AMotionEvent_getToolMajor)
POINTER_F(AMotionEvent_getToolMinor)
POINTER_F(AMotionEvent_getOrientation)
HISTORY_F(AMotionEvent_getHistoricalRawX)
HISTORY_F(AMotionEvent_getHistoricalRawY)
HISTORY_F(AMotionEvent_getHistoricalX)
HISTORY_F(AMotionEvent_getHistoricalY)
HISTORY_F(AMotionEvent_getHistoricalPressure)
HISTORY_F(AMotionEvent_getHistoricalSize)
HISTORY_F(AMotionEvent_getHistoricalTouchMajor)
HISTORY_F(AMotionEvent_getHistoricalTouchMinor)
HISTORY_F(AMotionEvent_getHistoricalToolMajor)
HISTORY_F(AMotionEvent_getHistoricalToolMinor)
HISTORY_F(AMotionEvent_getHistoricalOrientation)
std::uint64_t a_AMotionEvent_getPointerId(Thread& t) {
Words w{t};
const AInputEvent* e = event(w.u32());
const std::size_t p = w.u32();
return static_cast<std::uint32_t>(AMotionEvent_getPointerId(e, p));
}
std::uint64_t a_AMotionEvent_getToolType(Thread& t) {
Words w{t};
const AInputEvent* e = event(w.u32());
const std::size_t p = w.u32();
return static_cast<std::uint32_t>(AMotionEvent_getToolType(e, p));
}
std::uint64_t a_AMotionEvent_getHistoricalEventTime(Thread& t) {
Words w{t};
const AInputEvent* e = event(w.u32());
const std::size_t h = w.u32();
return static_cast<std::uint64_t>(AMotionEvent_getHistoricalEventTime(e, h));
}
std::uint64_t a_AMotionEvent_getAxisValue(Thread& t) {
Words w{t};
const AInputEvent* e = event(w.u32());
const auto axis = static_cast<std::int32_t>(w.u32());
const std::size_t p = w.u32();
return float_bits(AMotionEvent_getAxisValue(e, axis, p));
}
std::uint64_t a_AMotionEvent_getHistoricalAxisValue(Thread& t) {
Words w{t};
const AInputEvent* e = event(w.u32());
const auto axis = static_cast<std::int32_t>(w.u32());
const std::size_t p = w.u32();
const std::size_t h = w.u32();
return float_bits(AMotionEvent_getHistoricalAxisValue(e, axis, p, h));
}
}
void input_register() {
#define R(name) register_host_fn(kAndroid_##name, &a_##name)
R(ALooper_forThread);
R(ALooper_prepare);
R(ALooper_acquire);
R(ALooper_release);
R(ALooper_wake);
R(ALooper_addFd);
R(ALooper_removeFd);
R(ALooper_pollOnce);
R(ALooper_pollAll);
R(AInputQueue_attachLooper);
R(AInputQueue_detachLooper);
R(AInputQueue_hasEvents);
R(AInputQueue_getEvent);
R(AInputQueue_preDispatchEvent);
R(AInputQueue_finishEvent);
R(AInputEvent_getType);
R(AInputEvent_getDeviceId);
R(AInputEvent_getSource);
R(AKeyEvent_getAction);
R(AKeyEvent_getFlags);
R(AKeyEvent_getKeyCode);
R(AKeyEvent_getScanCode);
R(AKeyEvent_getMetaState);
R(AKeyEvent_getRepeatCount);
R(AKeyEvent_getDownTime);
R(AKeyEvent_getEventTime);
R(AMotionEvent_getAction);
R(AMotionEvent_getFlags);
R(AMotionEvent_getMetaState);
R(AMotionEvent_getButtonState);
R(AMotionEvent_getEdgeFlags);
R(AMotionEvent_getDownTime);
R(AMotionEvent_getEventTime);
R(AMotionEvent_getXOffset);
R(AMotionEvent_getYOffset);
R(AMotionEvent_getXPrecision);
R(AMotionEvent_getYPrecision);
R(AMotionEvent_getPointerCount);
R(AMotionEvent_getHistorySize);
R(AMotionEvent_getRawX);
R(AMotionEvent_getRawY);
R(AMotionEvent_getX);
R(AMotionEvent_getY);
R(AMotionEvent_getPressure);
R(AMotionEvent_getSize);
R(AMotionEvent_getTouchMajor);
R(AMotionEvent_getTouchMinor);
R(AMotionEvent_getToolMajor);
R(AMotionEvent_getToolMinor);
R(AMotionEvent_getOrientation);
R(AMotionEvent_getHistoricalRawX);
R(AMotionEvent_getHistoricalRawY);
R(AMotionEvent_getHistoricalX);
R(AMotionEvent_getHistoricalY);
R(AMotionEvent_getHistoricalPressure);
R(AMotionEvent_getHistoricalSize);
R(AMotionEvent_getHistoricalTouchMajor);
R(AMotionEvent_getHistoricalTouchMinor);
R(AMotionEvent_getHistoricalToolMajor);
R(AMotionEvent_getHistoricalToolMinor);
R(AMotionEvent_getHistoricalOrientation);
R(AMotionEvent_getPointerId);
R(AMotionEvent_getToolType);
R(AMotionEvent_getHistoricalEventTime);
R(AMotionEvent_getAxisValue);
R(AMotionEvent_getHistoricalAxisValue);
#undef R
}
}
