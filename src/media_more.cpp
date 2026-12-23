#include "media_bridge.h"
#include "media_copy.h"
#include "media_numbers.h"
#include <algorithm>
#include <map>
#include <media/NdkImage.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaDrm.h>
#include <memory>
#include <mutex>
#include <vector>
struct AMediaCodecInfo;
struct ACodecAudioCapabilities;
struct ACodecVideoCapabilities;
struct ACodecEncoderCapabilities;
struct ACodecPerformancePoint;
namespace arm32 {
namespace {
#define H(kind, x) handles().get(HandleKind::kind, x)
#define PUT(kind, x) handles().put(HandleKind::kind, x)
template <class T>
T* ptr(std::uint32_t g) { return static_cast<T*>(guest_ptr(g)); }
std::uint64_t answer(std::int64_t value) { return static_cast<std::uint32_t>(value); }
struct Reader {
std::uintptr_t id = 0;
std::uint32_t handle = 0;
std::mutex lock;
gaddr on_image = 0, image_context = 0;
gaddr on_removed = 0, removed_context = 0;
std::vector<std::uint32_t> buffers;
};
std::mutex g_readers_lock;
std::unordered_map<std::uintptr_t, std::shared_ptr<Reader>> g_readers;
std::unordered_map<AImageReader*, std::uintptr_t> g_reader_ids;
std::unordered_map<AImage*, std::uintptr_t> g_image_readers;
std::uintptr_t g_next_reader = 1;
AImageReader* reader_of(std::uint32_t h) { return static_cast<AImageReader*>(H(kImageReader, h)); }
std::shared_ptr<Reader> reader_state(AImageReader* reader) {
std::lock_guard<std::mutex> l(g_readers_lock);
auto it = g_reader_ids.find(reader);
return it == g_reader_ids.end() ? nullptr : g_readers[it->second];
}
std::shared_ptr<Reader> reader_for(void* context) {
std::lock_guard<std::mutex> l(g_readers_lock);
auto it = g_readers.find(reinterpret_cast<std::uintptr_t>(context));
return it == g_readers.end() ? nullptr : it->second;
}
media_status_t opened(media_status_t r, AImageReader* reader, gaddr out) {
if (r != AMEDIA_OK || !reader) return r;
auto s = std::make_shared<Reader>();
s->handle = PUT(kImageReader, reader);
{
std::lock_guard<std::mutex> l(g_readers_lock);
s->id = g_next_reader++;
g_readers[s->id] = s;
g_reader_ids[reader] = s->id;
}
put_u32(out, s->handle);
return r;
}
std::uint64_t m_AImageReader_new(Thread& t) {
MEDIA_FN(media_status_t (*)(std::int32_t, std::int32_t, std::int32_t, std::int32_t, AImageReader**), AImageReader_new);
Words w{t};
std::int32_t a[4];
for (std::int32_t& v : a) v = static_cast<std::int32_t>(w.u32());
const gaddr out = w.u32();
if (!fn) return kMediaUnsupported;
if (!out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
AImageReader* reader = nullptr;
return answer(opened(fn(a[0], a[1], a[2], a[3], &reader), reader, out));
}
std::uint64_t m_AImageReader_newWithUsage(Thread& t) {
MEDIA_FN(media_status_t (*)(std::int32_t, std::int32_t, std::int32_t, std::uint64_t, std::int32_t, AImageReader**), AImageReader_newWithUsage);
Words w{t};
const auto width = static_cast<std::int32_t>(w.u32());
const auto height = static_cast<std::int32_t>(w.u32());
const auto format = static_cast<std::int32_t>(w.u32());
const std::uint64_t usage = w.u64();
const auto most = static_cast<std::int32_t>(w.u32());
const gaddr out = w.u32();
if (!fn) return kMediaUnsupported;
if (!out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
AImageReader* reader = nullptr;
return answer(opened(fn(width, height, format, usage, most, &reader), reader, out));
}
std::uint64_t m_AImageReader_newWithDataSpace(Thread& t) {
MEDIA_FN(media_status_t (*)(std::int32_t, std::int32_t, std::uint64_t, std::int32_t, std::uint32_t, std::int32_t, AImageReader**),
AImageReader_newWithDataSpace);
Words w{t};
const auto width = static_cast<std::int32_t>(w.u32());
const auto height = static_cast<std::int32_t>(w.u32());
const std::uint64_t usage = w.u64();
const auto most = static_cast<std::int32_t>(w.u32());
const std::uint32_t format = w.u32();
const auto space = static_cast<std::int32_t>(w.u32());
const gaddr out = w.u32();
if (!fn) return kMediaUnsupported;
if (!out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
AImageReader* reader = nullptr;
return answer(opened(fn(width, height, usage, most, format, space, &reader), reader, out));
}
std::uint64_t m_AImageReader_delete(Thread& t) {
MEDIA_FN(void (*)(AImageReader*), AImageReader_delete);
Words w{t};
const std::uint32_t h = w.u32();
auto* reader = static_cast<AImageReader*>(handles().part(HandleKind::kImageReader, h));
if (!reader) return 0;
std::shared_ptr<Reader> s;
{
std::lock_guard<std::mutex> l(g_readers_lock);
auto it = g_reader_ids.find(reader);
if (it != g_reader_ids.end()) {
s = g_readers[it->second];
g_readers.erase(it->second);
g_reader_ids.erase(it);
}
}
fn(reader);
handles().drop(HandleKind::kImageReader, h);
if (s) {
std::lock_guard<std::mutex> l(s->lock);
for (const std::uint32_t buffer : s->buffers) handles().drop(HandleKind::kHardwareBuffer, buffer);
}
return 0;
}
std::uint64_t m_AImageReader_getWindow(Thread& t) {
MEDIA_FN(media_status_t (*)(AImageReader*, ANativeWindow**), AImageReader_getWindow);
Words w{t};
AImageReader* reader = reader_of(w.u32());
const gaddr out = w.u32();
if (!reader || !out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
ANativeWindow* window = nullptr;
const media_status_t r = fn(reader, &window);
if (r == AMEDIA_OK) put_u32(out, PUT(kWindow, window));
return answer(r);
}
#define READER_NUMBER(name)                                                                     \
std::uint64_t m_AImageReader_##name(Thread& t) {                                            \
MEDIA_FN(media_status_t (*)(const AImageReader*, std::int32_t*), AImageReader_##name);  \
Words w{t};                                                                             \
AImageReader* reader = reader_of(w.u32());                                              \
auto* out = ptr<std::int32_t>(w.u32());                                                 \
return answer(reader && out ? fn(reader, out) : AMEDIA_ERROR_INVALID_PARAMETER);        \
}
READER_NUMBER(getWidth)
READER_NUMBER(getHeight)
READER_NUMBER(getFormat)
READER_NUMBER(getMaxImages)
#undef READER_NUMBER
media_status_t acquired(media_status_t r, AImageReader* reader, AImage* image, gaddr out) {
if (r != AMEDIA_OK || !image) return r;
{
std::lock_guard<std::mutex> l(g_readers_lock);
auto it = g_reader_ids.find(reader);
if (it != g_reader_ids.end()) g_image_readers[image] = it->second;
}
put_u32(out, PUT(kImage, image));
return r;
}
#define ACQUIRE(name)                                                                \
std::uint64_t m_AImageReader_##name(Thread& t) {                                 \
MEDIA_FN(media_status_t (*)(AImageReader*, AImage**), AImageReader_##name);  \
Words w{t};                                                                  \
AImageReader* reader = reader_of(w.u32());                                   \
const gaddr out = w.u32();                                                   \
if (!reader || !out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER); \
AImage* image = nullptr;                                                     \
return answer(acquired(fn(reader, &image), reader, image, out));             \
}
ACQUIRE(acquireNextImage)
ACQUIRE(acquireLatestImage)
#undef ACQUIRE
#define ACQUIRE_ASYNC(name)                                                               \
std::uint64_t m_AImageReader_##name(Thread& t) {                                      \
MEDIA_FN(media_status_t (*)(AImageReader*, AImage**, int*), AImageReader_##name); \
Words w{t};                                                                       \
AImageReader* reader = reader_of(w.u32());                                        \
const gaddr out = w.u32();                                                        \
auto* fence = ptr<int>(w.u32());                                                  \
if (!fn) return kMediaUnsupported;                                                \
if (!reader || !out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER); \
AImage* image = nullptr;                                                          \
return answer(acquired(fn(reader, &image, fence), reader, image, out));           \
}
ACQUIRE_ASYNC(acquireNextImageAsync)
ACQUIRE_ASYNC(acquireLatestImageAsync)
#undef ACQUIRE_ASYNC
void on_image_available(void* context, AImageReader*) {
auto r = reader_for(context);
if (!r) return;
gaddr fn = 0, data = 0;
{
std::lock_guard<std::mutex> l(r->lock);
fn = r->on_image;
data = r->image_context;
}
Thread* t = Guest::get().try_current();
if (fn && t) t->call(fn, {data, r->handle});
}
void on_buffer_removed(void* context, AImageReader*, AHardwareBuffer* buffer) {
auto r = reader_for(context);
if (!r) return;
gaddr fn = 0, data = 0;
std::uint32_t handle = 0;
{
std::lock_guard<std::mutex> l(r->lock);
fn = r->on_removed;
data = r->removed_context;
handle = PUT(kHardwareBuffer, buffer);
if (std::find(r->buffers.begin(), r->buffers.end(), handle) == r->buffers.end()) r->buffers.push_back(handle);
}
Thread* t = Guest::get().try_current();
if (fn && t) t->call(fn, {data, r->handle, handle});
}
std::uint64_t m_AImageReader_setImageListener(Thread& t) {
MEDIA_FN(media_status_t (*)(AImageReader*, AImageReader_ImageListener*), AImageReader_setImageListener);
Words w{t};
AImageReader* reader = reader_of(w.u32());
const gaddr listener = w.u32();
auto s = reader_state(reader);
if (!reader || !s) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
{
std::lock_guard<std::mutex> l(s->lock);
s->image_context = listener ? *gmem().ptr<std::uint32_t>(listener) : 0;
s->on_image = listener ? *gmem().ptr<std::uint32_t>(listener + 4) : 0;
}
AImageReader_ImageListener host{reinterpret_cast<void*>(s->id), &on_image_available};
return answer(fn(reader, listener ? &host : nullptr));
}
std::uint64_t m_AImageReader_setBufferRemovedListener(Thread& t) {
MEDIA_FN(media_status_t (*)(AImageReader*, AImageReader_BufferRemovedListener*), AImageReader_setBufferRemovedListener);
Words w{t};
AImageReader* reader = reader_of(w.u32());
const gaddr listener = w.u32();
auto s = reader_state(reader);
if (!fn) return kMediaUnsupported;
if (!reader || !s) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
{
std::lock_guard<std::mutex> l(s->lock);
s->removed_context = listener ? *gmem().ptr<std::uint32_t>(listener) : 0;
s->on_removed = listener ? *gmem().ptr<std::uint32_t>(listener + 4) : 0;
}
AImageReader_BufferRemovedListener host{reinterpret_cast<void*>(s->id), &on_buffer_removed};
return answer(fn(reader, listener ? &host : nullptr));
}
struct Planes {
MediaBuffer copy;
std::vector<std::pair<gaddr, std::int32_t>> at;
};
std::mutex g_images_lock;
std::unordered_map<AImage*, Planes> g_planes;
AImage* image_of(std::uint32_t h) { return static_cast<AImage*>(H(kImage, h)); }
void forget_image(std::uint32_t h, const std::function<void(AImage*)>& release) {
auto* image = static_cast<AImage*>(handles().part(HandleKind::kImage, h));
if (!image) return;
Planes planes;
{
std::lock_guard<std::mutex> l(g_images_lock);
auto it = g_planes.find(image);
if (it != g_planes.end()) {
planes = std::move(it->second);
g_planes.erase(it);
}
}
{
std::lock_guard<std::mutex> l(g_readers_lock);
g_image_readers.erase(image);
}
release(image);
handles().drop(HandleKind::kImage, h);
planes.copy.release();
}
std::uint64_t m_AImage_delete(Thread& t) {
MEDIA_FN(void (*)(AImage*), AImage_delete);
Words w{t};
forget_image(w.u32(), [](AImage* image) { fn(image); });
return 0;
}
std::uint64_t m_AImage_deleteAsync(Thread& t) {
MEDIA_FN(void (*)(AImage*, int), AImage_deleteAsync);
Words w{t};
const std::uint32_t h = w.u32();
const auto fence = static_cast<int>(w.u32());
if (fn) forget_image(h, [fence](AImage* image) { fn(image, fence); });
return 0;
}
#define IMAGE_NUMBER(name, type)                                                           \
std::uint64_t m_AImage_##name(Thread& t) {                                             \
MEDIA_FN(media_status_t (*)(const AImage*, type*), AImage_##name);                 \
Words w{t};                                                                        \
AImage* image = image_of(w.u32());                                                 \
auto* out = ptr<type>(w.u32());                                                    \
if (!fn) return kMediaUnsupported;                                                 \
return answer(image && out ? fn(image, out) : AMEDIA_ERROR_INVALID_PARAMETER);     \
}
IMAGE_NUMBER(getWidth, std::int32_t)
IMAGE_NUMBER(getHeight, std::int32_t)
IMAGE_NUMBER(getFormat, std::int32_t)
IMAGE_NUMBER(getNumberOfPlanes, std::int32_t)
IMAGE_NUMBER(getTimestamp, std::int64_t)
IMAGE_NUMBER(getCropRect, AImageCropRect)
IMAGE_NUMBER(getDataSpace, std::int32_t)
#undef IMAGE_NUMBER
#define PLANE_NUMBER(name)                                                                  \
std::uint64_t m_AImage_##name(Thread& t) {                                              \
MEDIA_FN(media_status_t (*)(const AImage*, int, std::int32_t*), AImage_##name);     \
Words w{t};                                                                         \
AImage* image = image_of(w.u32());                                                  \
const auto plane = static_cast<int>(w.u32());                                       \
auto* out = ptr<std::int32_t>(w.u32());                                             \
return answer(image && out ? fn(image, plane, out) : AMEDIA_ERROR_INVALID_PARAMETER); \
}
PLANE_NUMBER(getPlanePixelStride)
PLANE_NUMBER(getPlaneRowStride)
#undef PLANE_NUMBER
constexpr std::uint64_t kPlaneGap = 1u << 20;
media_status_t copy_planes(AImage* image, Planes& planes) {
static auto count = reinterpret_cast<media_status_t (*)(const AImage*, std::int32_t*)>(media_proc("AImage_getNumberOfPlanes"));
static auto data = reinterpret_cast<media_status_t (*)(const AImage*, int, std::uint8_t**, int*)>(media_proc("AImage_getPlaneData"));
std::int32_t n = 0;
media_status_t r = count(image, &n);
if (r != AMEDIA_OK) return r;
if (n <= 0 || n > 16) return AMEDIA_ERROR_UNSUPPORTED;
std::vector<MediaPlane> host(static_cast<std::size_t>(n));
for (int i = 0; i < n; ++i) {
std::uint8_t* at = nullptr;
int length = 0;
r = data(image, i, &at, &length);
if (r != AMEDIA_OK) return r;
host[static_cast<std::size_t>(i)] = {reinterpret_cast<std::uintptr_t>(at), std::max(length, 0)};
}
const MediaPlaces places = media_places(host, kPlaneGap, kPageSize);
if (places.size > kMediaMost || !planes.copy.reserve(places.size)) return AMEDIA_ERROR_UNKNOWN;
for (std::size_t i = 0; i < host.size(); ++i) {
std::memcpy(gmem().host(planes.copy.at) + places.offset[i], reinterpret_cast<const void*>(host[i].at), static_cast<std::size_t>(host[i].length));
planes.at.emplace_back(planes.copy.at + static_cast<gaddr>(places.offset[i]), static_cast<std::int32_t>(host[i].length));
}
return AMEDIA_OK;
}
std::uint64_t m_AImage_getPlaneData(Thread& t) {
Words w{t};
AImage* image = image_of(w.u32());
const auto plane = static_cast<std::int32_t>(w.u32());
const gaddr data_out = w.u32(), length_out = w.u32();
if (!image || !data_out || !length_out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
std::lock_guard<std::mutex> l(g_images_lock);
Planes& planes = g_planes[image];
if (planes.at.empty()) {
const media_status_t r = copy_planes(image, planes);
if (r != AMEDIA_OK) {
planes.copy.release();
planes.at.clear();
return answer(r);
}
}
if (plane < 0 || static_cast<std::size_t>(plane) >= planes.at.size()) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
put_u32(data_out, planes.at[static_cast<std::size_t>(plane)].first);
put_u32(length_out, static_cast<std::uint32_t>(planes.at[static_cast<std::size_t>(plane)].second));
return AMEDIA_OK;
}
std::uint64_t m_AImage_getHardwareBuffer(Thread& t) {
MEDIA_FN(media_status_t (*)(const AImage*, AHardwareBuffer**), AImage_getHardwareBuffer);
Words w{t};
AImage* image = image_of(w.u32());
const gaddr out = w.u32();
if (!fn) return kMediaUnsupported;
if (!image || !out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
AHardwareBuffer* buffer = nullptr;
const media_status_t r = fn(image, &buffer);
if (r != AMEDIA_OK) return answer(r);
const std::uint32_t handle = PUT(kHardwareBuffer, buffer);
std::shared_ptr<Reader> s;
{
std::lock_guard<std::mutex> l(g_readers_lock);
auto it = g_image_readers.find(image);
if (it != g_image_readers.end()) s = g_readers[it->second];
}
if (s) {
std::lock_guard<std::mutex> l(s->lock);
if (std::find(s->buffers.begin(), s->buffers.end(), handle) == s->buffers.end()) s->buffers.push_back(handle);
}
put_u32(out, handle);
return AMEDIA_OK;
}
struct Drm {
std::uint32_t handle = 0;
std::mutex lock;
gaddr on_event = 0, on_expiration = 0, on_keys = 0;
std::map<std::string, gaddr> kept;
};
std::mutex g_drms_lock;
std::unordered_map<AMediaDrm*, std::shared_ptr<Drm>> g_drms;
AMediaDrm* drm_of(std::uint32_t h) { return static_cast<AMediaDrm*>(H(kMediaDrm, h)); }
std::shared_ptr<Drm> drm_state(AMediaDrm* drm) {
std::lock_guard<std::mutex> l(g_drms_lock);
auto it = g_drms.find(drm);
return it == g_drms.end() ? nullptr : it->second;
}
AMediaDrmByteArray host_array(gaddr at) {
if (!at) return {};
const std::uint32_t data = *gmem().ptr<std::uint32_t>(at), size = *gmem().ptr<std::uint32_t>(at + 4);
return {data ? gmem().host(data) : nullptr, size};
}
gaddr keep(Drm& d, const std::string& what, const void* data, std::size_t size) {
const gaddr fresh = media_heap_copy(data, size);
gaddr old = 0;
{
std::lock_guard<std::mutex> l(d.lock);
old = d.kept[what];
d.kept[what] = fresh;
}
media_heap_free(old);
return fresh;
}
void put_array(Drm& d, const std::string& what, const AMediaDrmByteArray& array, gaddr out) {
const std::string name = what + std::string(reinterpret_cast<const char*>(array.ptr ? array.ptr : reinterpret_cast<const std::uint8_t*>("")),
array.ptr ? array.length : 0);
const gaddr copy = keep(d, name, array.ptr, array.length);
put_u32(out, copy);
put_u32(out + 4, static_cast<std::uint32_t>(array.length));
}
struct ListenerBlock {
gaddr block = 0, session = 0, data = 0;
~ListenerBlock() { media_heap_free(block); }
};
void fill_block(ListenerBlock& b, const AMediaDrmSessionId* session, const void* data, std::size_t size) {
const std::size_t id = session && session->ptr ? std::min<std::size_t>(session->length, kMediaMost) : 0;
size = std::min(size, kMediaMost);
std::vector<std::uint8_t> bytes(8 + id + size);
if (id) std::memcpy(bytes.data() + 8, session->ptr, id);
if (size && data) std::memcpy(bytes.data() + 8 + id, data, size);
b.block = media_heap_copy(bytes.data(), bytes.size());
if (!b.block) return;
if (session) {
b.session = b.block;
put_u32(b.block, b.block + 8);
put_u32(b.block + 4, static_cast<std::uint32_t>(id));
}
if (data) b.data = b.block + static_cast<gaddr>(8 + id);
}
void on_drm_event(AMediaDrm* drm, const AMediaDrmSessionId* session, AMediaDrmEventType type, int extra, const std::uint8_t* data, std::size_t size) {
auto d = drm_state(drm);
Thread* t = Guest::get().try_current();
if (!d || !t) return;
gaddr fn = 0;
{
std::lock_guard<std::mutex> l(d->lock);
fn = d->on_event;
}
if (!fn) return;
ListenerBlock b;
fill_block(b, session, data, size);
t->call(fn, {d->handle, b.session, static_cast<std::uint32_t>(type), static_cast<std::uint32_t>(extra), b.data, static_cast<std::uint32_t>(size)});
}
void on_drm_expiration(AMediaDrm* drm, const AMediaDrmSessionId* session, std::int64_t expiry) {
auto d = drm_state(drm);
Thread* t = Guest::get().try_current();
if (!d || !t) return;
gaddr fn = 0;
{
std::lock_guard<std::mutex> l(d->lock);
fn = d->on_expiration;
}
if (!fn) return;
ListenerBlock b;
fill_block(b, session, nullptr, 0);
const auto time = static_cast<std::uint64_t>(expiry);
t->call(fn, {d->handle, b.session, static_cast<std::uint32_t>(time), static_cast<std::uint32_t>(time >> 32)});
}
void on_drm_keys(AMediaDrm* drm, const AMediaDrmSessionId* session, const AMediaDrmKeyStatus* status, std::size_t count, bool usable) {
auto d = drm_state(drm);
Thread* t = Guest::get().try_current();
if (!d || !t) return;
gaddr fn = 0;
{
std::lock_guard<std::mutex> l(d->lock);
fn = d->on_keys;
}
if (!fn) return;
count = status ? std::min<std::size_t>(count, 1u << 12) : 0;
std::vector<std::uint8_t> bytes(count * 12);
std::vector<std::size_t> places(count);
for (std::size_t i = 0; i < count; ++i) {
places[i] = bytes.size();
const std::size_t n = status[i].keyId.ptr ? std::min<std::size_t>(status[i].keyId.length, 1u << 16) : 0;
bytes.insert(bytes.end(), status[i].keyId.ptr, status[i].keyId.ptr + n);
const auto size = static_cast<std::uint32_t>(n);
const auto type = static_cast<std::uint32_t>(status[i].keyType);
std::memcpy(bytes.data() + i * 12 + 4, &size, 4);
std::memcpy(bytes.data() + i * 12 + 8, &type, 4);
}
ListenerBlock b;
fill_block(b, session, bytes.data(), bytes.size());
if (!b.block) return;
for (std::size_t i = 0; i < count; ++i) put_u32(b.data + static_cast<gaddr>(i * 12), b.data + static_cast<gaddr>(places[i]));
t->call(fn, {d->handle, b.session, count ? b.data : 0, static_cast<std::uint32_t>(count), usable ? 1u : 0u});
}
std::uint64_t m_AMediaDrm_isCryptoSchemeSupported(Thread& t) {
MEDIA_FN(bool (*)(const std::uint8_t*, const char*), AMediaDrm_isCryptoSchemeSupported);
Words w{t};
const auto* uuid = ptr<const std::uint8_t>(w.u32());
const char* mime = ptr<const char>(w.u32());
return uuid && fn(uuid, mime);
}
std::uint64_t m_AMediaDrm_createByUUID(Thread& t) {
MEDIA_FN(AMediaDrm* (*)(const std::uint8_t*), AMediaDrm_createByUUID);
Words w{t};
const auto* uuid = ptr<const std::uint8_t>(w.u32());
AMediaDrm* drm = uuid ? fn(uuid) : nullptr;
if (!drm) return 0;
auto d = std::make_shared<Drm>();
d->handle = PUT(kMediaDrm, drm);
std::lock_guard<std::mutex> l(g_drms_lock);
g_drms[drm] = d;
return d->handle;
}
std::uint64_t m_AMediaDrm_release(Thread& t) {
MEDIA_FN(void (*)(AMediaDrm*), AMediaDrm_release);
Words w{t};
const std::uint32_t h = w.u32();
auto* drm = static_cast<AMediaDrm*>(handles().part(HandleKind::kMediaDrm, h));
if (!drm) return 0;
std::shared_ptr<Drm> d;
{
std::lock_guard<std::mutex> l(g_drms_lock);
auto it = g_drms.find(drm);
if (it != g_drms.end()) {
d = it->second;
g_drms.erase(it);
}
}
fn(drm);
handles().drop(HandleKind::kMediaDrm, h);
if (d) {
for (const auto& [what, copy] : d->kept) media_heap_free(copy);
}
return 0;
}
template <gaddr Drm::*Field, class Host>
std::uint64_t set_listener(Thread& t, const char* name, Host runtime) {
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const gaddr listener = w.u32();
auto* set = reinterpret_cast<media_status_t (*)(AMediaDrm*, Host)>(media_proc(name));
auto d = drm_state(drm);
if (!set) return kMediaUnsupported;
if (!drm || !d) return kMediaInvalid;
{
std::lock_guard<std::mutex> l(d->lock);
(*d).*Field = listener;
}
return answer(set(drm, listener ? runtime : nullptr));
}
std::uint64_t m_AMediaDrm_setOnEventListener(Thread& t) { return set_listener<&Drm::on_event>(t, "AMediaDrm_setOnEventListener", &on_drm_event); }
std::uint64_t m_AMediaDrm_setOnExpirationUpdateListener(Thread& t) {
return set_listener<&Drm::on_expiration>(t, "AMediaDrm_setOnExpirationUpdateListener", &on_drm_expiration);
}
std::uint64_t m_AMediaDrm_setOnKeysChangeListener(Thread& t) { return set_listener<&Drm::on_keys>(t, "AMediaDrm_setOnKeysChangeListener", &on_drm_keys); }
std::uint64_t m_AMediaDrm_openSession(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, AMediaDrmSessionId*), AMediaDrm_openSession);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const gaddr out = w.u32();
auto d = drm_state(drm);
if (!drm || !d || !out) return kMediaInvalid;
AMediaDrmSessionId id{};
const media_status_t r = fn(drm, &id);
if (r == AMEDIA_OK) put_array(*d, "session ", id, out);
return answer(r);
}
std::uint64_t m_AMediaDrm_closeSession(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmSessionId*), AMediaDrm_closeSession);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmSessionId id = host_array(w.u32());
auto d = drm_state(drm);
if (!drm || !d) return kMediaInvalid;
const media_status_t r = fn(drm, &id);
if (r == AMEDIA_OK && id.ptr) {
const std::string name = "session " + std::string(reinterpret_cast<const char*>(id.ptr), id.length);
gaddr copy = 0;
{
std::lock_guard<std::mutex> l(d->lock);
auto it = d->kept.find(name);
if (it != d->kept.end()) {
copy = it->second;
d->kept.erase(it);
}
}
media_heap_free(copy);
}
return answer(r);
}
std::vector<AMediaDrmKeyValue> host_pairs(gaddr at, std::uint32_t count) {
std::vector<AMediaDrmKeyValue> pairs(at ? std::min<std::uint32_t>(count, 1u << 12) : 0);
for (std::size_t i = 0; i < pairs.size(); ++i) {
pairs[i].mKey = ptr<const char>(*gmem().ptr<std::uint32_t>(at + static_cast<gaddr>(i * 8)));
pairs[i].mValue = ptr<const char>(*gmem().ptr<std::uint32_t>(at + static_cast<gaddr>(i * 8 + 4)));
}
return pairs;
}
void put_text(Drm& d, const std::string& what, const char* text, gaddr out) {
if (!out) return;
put_u32(out, text ? keep(d, what, text, std::strlen(text) + 1) : 0);
}
std::uint64_t key_request(Thread& t, bool more) {
using Request = media_status_t (*)(AMediaDrm*, const AMediaDrmScope*, const std::uint8_t*, std::size_t, const char*, AMediaDrmKeyType,
const AMediaDrmKeyValue*, std::size_t, const std::uint8_t**, std::size_t*);
using RequestMore = media_status_t (*)(AMediaDrm*, const AMediaDrmScope*, const std::uint8_t*, std::size_t, const char*, AMediaDrmKeyType,
const AMediaDrmKeyValue*, std::size_t, const std::uint8_t**, std::size_t*, const char**,
AMediaDrmKeyRequestType*);
static auto plain = reinterpret_cast<Request>(media_proc("AMediaDrm_getKeyRequest"));
static auto with_url = reinterpret_cast<RequestMore>(media_proc("AMediaDrm_getKeyRequestWithDefaultUrlAndType"));
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmScope scope = host_array(w.u32());
const auto* init = ptr<const std::uint8_t>(w.u32());
const std::size_t init_size = w.u32();
const char* mime = ptr<const char>(w.u32());
const auto type = static_cast<AMediaDrmKeyType>(w.u32());
const gaddr pairs_at = w.u32();
const std::uint32_t pair_count = w.u32();
const gaddr request_out = w.u32(), size_out = w.u32();
const gaddr url_out = more ? w.u32() : 0;
auto* kind_out = more ? ptr<AMediaDrmKeyRequestType>(w.u32()) : nullptr;
auto d = drm_state(drm);
if (more ? !with_url : !plain) return kMediaUnsupported;
if (!drm || !d) return kMediaInvalid;
const std::vector<AMediaDrmKeyValue> pairs = host_pairs(pairs_at, pair_count);
const std::uint8_t* request = nullptr;
std::size_t size = 0;
const char* url = nullptr;
const media_status_t r = more ? with_url(drm, &scope, init, init_size, mime, type, pairs.data(), pairs.size(), request_out ? &request : nullptr,
size_out ? &size : nullptr, url_out ? &url : nullptr, kind_out)
: plain(drm, &scope, init, init_size, mime, type, pairs.data(), pairs.size(), request_out ? &request : nullptr,
size_out ? &size : nullptr);
if (r != AMEDIA_OK) return answer(r);
put_u32(request_out, request ? keep(*d, "key request", request, size) : 0);
put_u32(size_out, static_cast<std::uint32_t>(size));
put_text(*d, "default URL", url, url_out);
return AMEDIA_OK;
}
std::uint64_t m_AMediaDrm_getKeyRequest(Thread& t) { return key_request(t, false); }
std::uint64_t m_AMediaDrm_getKeyRequestWithDefaultUrlAndType(Thread& t) { return key_request(t, true); }
std::uint64_t m_AMediaDrm_provideKeyResponse(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmScope*, const std::uint8_t*, std::size_t, AMediaDrmKeySetId*), AMediaDrm_provideKeyResponse);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmScope scope = host_array(w.u32());
const auto* response = ptr<const std::uint8_t>(w.u32());
const std::size_t size = w.u32();
const gaddr out = w.u32();
auto d = drm_state(drm);
if (!drm || !d) return kMediaInvalid;
AMediaDrmKeySetId id{};
const media_status_t r = fn(drm, &scope, response, size, out ? &id : nullptr);
if (r == AMEDIA_OK && out) put_array(*d, "key set ", id, out);
return answer(r);
}
std::uint64_t m_AMediaDrm_restoreKeys(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmSessionId*, const AMediaDrmKeySetId*), AMediaDrm_restoreKeys);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmSessionId session = host_array(w.u32());
const AMediaDrmKeySetId keys = host_array(w.u32());
return drm ? answer(fn(drm, &session, &keys)) : kMediaInvalid;
}
std::uint64_t m_AMediaDrm_removeKeys(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmSessionId*), AMediaDrm_removeKeys);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmKeySetId keys = host_array(w.u32());
return drm ? answer(fn(drm, &keys)) : kMediaInvalid;
}
std::uint64_t m_AMediaDrm_queryKeyStatus(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmSessionId*, AMediaDrmKeyValue*, std::size_t*), AMediaDrm_queryKeyStatus);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmSessionId session = host_array(w.u32());
const gaddr pairs_out = w.u32(), count_at = w.u32();
auto d = drm_state(drm);
if (!drm || !d) return kMediaInvalid;
if (!count_at) return answer(fn(drm, &session, nullptr, nullptr));
const std::size_t room = std::min<std::uint32_t>(*gmem().ptr<std::uint32_t>(count_at), 1u << 12);
std::vector<AMediaDrmKeyValue> pairs(room);
std::size_t count = room;
const media_status_t r = fn(drm, &session, pairs_out ? pairs.data() : nullptr, &count);
put_u32(count_at, static_cast<std::uint32_t>(count));
if (r != AMEDIA_OK || !pairs_out) return answer(r);
std::string strings;
std::vector<std::pair<std::size_t, std::size_t>> places;
for (std::size_t i = 0; i < std::min(count, room); ++i) {
places.emplace_back(strings.size(), strings.size() + std::strlen(pairs[i].mKey ? pairs[i].mKey : "") + 1);
strings += pairs[i].mKey ? pairs[i].mKey : "";
strings += '\0';
strings += pairs[i].mValue ? pairs[i].mValue : "";
strings += '\0';
}
const gaddr block = keep(*d, "key status", strings.data(), strings.size());
if (!block) return static_cast<std::uint32_t>(AMEDIA_ERROR_UNKNOWN);
for (std::size_t i = 0; i < places.size(); ++i) {
put_u32(pairs_out + static_cast<gaddr>(i * 8), block + static_cast<gaddr>(places[i].first));
put_u32(pairs_out + static_cast<gaddr>(i * 8 + 4), block + static_cast<gaddr>(places[i].second));
}
return AMEDIA_OK;
}
std::uint64_t m_AMediaDrm_getProvisionRequest(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const std::uint8_t**, std::size_t*, const char**), AMediaDrm_getProvisionRequest);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const gaddr request_out = w.u32(), size_out = w.u32(), url_out = w.u32();
auto d = drm_state(drm);
if (!drm || !d) return kMediaInvalid;
const std::uint8_t* request = nullptr;
std::size_t size = 0;
const char* url = nullptr;
const media_status_t r = fn(drm, request_out ? &request : nullptr, size_out ? &size : nullptr, url_out ? &url : nullptr);
if (r != AMEDIA_OK) return answer(r);
put_u32(request_out, request ? keep(*d, "provision request", request, size) : 0);
put_u32(size_out, static_cast<std::uint32_t>(size));
put_text(*d, "provision URL", url, url_out);
return AMEDIA_OK;
}
std::uint64_t m_AMediaDrm_provideProvisionResponse(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const std::uint8_t*, std::size_t), AMediaDrm_provideProvisionResponse);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const auto* response = ptr<const std::uint8_t>(w.u32());
const std::size_t size = w.u32();
return drm ? answer(fn(drm, response, size)) : kMediaInvalid;
}
std::uint64_t m_AMediaDrm_getSecureStops(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, AMediaDrmSecureStop*, std::size_t*), AMediaDrm_getSecureStops);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const gaddr stops_out = w.u32(), count_at = w.u32();
auto d = drm_state(drm);
if (!drm || !d) return kMediaInvalid;
if (!count_at) return answer(fn(drm, nullptr, nullptr));
const std::size_t room = std::min<std::uint32_t>(*gmem().ptr<std::uint32_t>(count_at), 1u << 12);
std::vector<AMediaDrmSecureStop> stops(room);
std::size_t count = room;
const media_status_t r = fn(drm, stops_out ? stops.data() : nullptr, &count);
put_u32(count_at, static_cast<std::uint32_t>(count));
if (r != AMEDIA_OK || !stops_out) return answer(r);
std::vector<std::uint8_t> bytes;
std::vector<std::size_t> places;
for (std::size_t i = 0; i < std::min(count, room); ++i) {
places.push_back(bytes.size());
if (stops[i].ptr) bytes.insert(bytes.end(), stops[i].ptr, stops[i].ptr + std::min<std::size_t>(stops[i].length, 1u << 20));
}
const gaddr block = keep(*d, "secure stops", bytes.data(), bytes.size());
if (!block) return static_cast<std::uint32_t>(AMEDIA_ERROR_UNKNOWN);
for (std::size_t i = 0; i < places.size(); ++i) {
put_u32(stops_out + static_cast<gaddr>(i * 8), block + static_cast<gaddr>(places[i]));
put_u32(stops_out + static_cast<gaddr>(i * 8 + 4), static_cast<std::uint32_t>(std::min<std::size_t>(stops[i].length, 1u << 20)));
}
return AMEDIA_OK;
}
std::uint64_t m_AMediaDrm_releaseSecureStops(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmSecureStop*), AMediaDrm_releaseSecureStops);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmSecureStop stop = host_array(w.u32());
return drm ? answer(fn(drm, &stop)) : kMediaInvalid;
}
std::uint64_t m_AMediaDrm_getPropertyString(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const char*, const char**), AMediaDrm_getPropertyString);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const char* name = ptr<const char>(w.u32());
const gaddr out = w.u32();
auto d = drm_state(drm);
if (!drm || !d || !name) return kMediaInvalid;
const char* value = nullptr;
const media_status_t r = fn(drm, name, out ? &value : nullptr);
if (r == AMEDIA_OK) put_text(*d, std::string("property ") + name, value, out);
return answer(r);
}
std::uint64_t m_AMediaDrm_getPropertyByteArray(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const char*, AMediaDrmByteArray*), AMediaDrm_getPropertyByteArray);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const char* name = ptr<const char>(w.u32());
const gaddr out = w.u32();
auto d = drm_state(drm);
if (!drm || !d || !name) return kMediaInvalid;
AMediaDrmByteArray value{};
const media_status_t r = fn(drm, name, out ? &value : nullptr);
if (r == AMEDIA_OK && out) {
put_u32(out, keep(*d, std::string("bytes ") + name, value.ptr, value.length));
put_u32(out + 4, static_cast<std::uint32_t>(value.length));
}
return answer(r);
}
std::uint64_t m_AMediaDrm_setPropertyString(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const char*, const char*), AMediaDrm_setPropertyString);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const char* name = ptr<const char>(w.u32());
const char* value = ptr<const char>(w.u32());
return drm ? answer(fn(drm, name, value)) : kMediaInvalid;
}
std::uint64_t m_AMediaDrm_setPropertyByteArray(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const char*, const std::uint8_t*, std::size_t), AMediaDrm_setPropertyByteArray);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const char* name = ptr<const char>(w.u32());
const auto* value = ptr<const std::uint8_t>(w.u32());
const std::size_t size = w.u32();
return drm ? answer(fn(drm, name, value, size)) : kMediaInvalid;
}
#define CIPHER(name)                                                                                                      \
std::uint64_t m_AMediaDrm_##name(Thread& t) {                                                                         \
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmSessionId*, const char*, std::uint8_t*, std::uint8_t*,    \
const std::uint8_t*, std::uint8_t*, std::size_t), AMediaDrm_##name);                 \
Words w{t};                                                                                                       \
AMediaDrm* drm = drm_of(w.u32());                                                                                 \
const AMediaDrmSessionId session = host_array(w.u32());                                                           \
const char* algorithm = ptr<const char>(w.u32());                                                                 \
auto* key = ptr<std::uint8_t>(w.u32());                                                                           \
auto* iv = ptr<std::uint8_t>(w.u32());                                                                            \
const auto* in = ptr<const std::uint8_t>(w.u32());                                                                \
auto* out = ptr<std::uint8_t>(w.u32());                                                                           \
const std::size_t size = w.u32();                                                                                 \
return drm ? answer(fn(drm, &session, algorithm, key, iv, in, out, size)) : kMediaInvalid;                        \
}
CIPHER(encrypt)
CIPHER(decrypt)
#undef CIPHER
std::uint64_t m_AMediaDrm_sign(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmSessionId*, const char*, std::uint8_t*, std::uint8_t*, std::size_t, std::uint8_t*, std::size_t*),
AMediaDrm_sign);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmSessionId session = host_array(w.u32());
const char* algorithm = ptr<const char>(w.u32());
auto* key = ptr<std::uint8_t>(w.u32());
auto* message = ptr<std::uint8_t>(w.u32());
const std::size_t message_size = w.u32();
auto* signature = ptr<std::uint8_t>(w.u32());
const gaddr size_at = w.u32();
if (!drm) return kMediaInvalid;
std::size_t size = size_at ? *gmem().ptr<std::uint32_t>(size_at) : 0;
const media_status_t r = fn(drm, &session, algorithm, key, message, message_size, signature, size_at ? &size : nullptr);
put_u32(size_at, static_cast<std::uint32_t>(size));
return answer(r);
}
std::uint64_t m_AMediaDrm_verify(Thread& t) {
MEDIA_FN(media_status_t (*)(AMediaDrm*, const AMediaDrmSessionId*, const char*, std::uint8_t*, const std::uint8_t*, std::size_t, const std::uint8_t*,
std::size_t),
AMediaDrm_verify);
Words w{t};
AMediaDrm* drm = drm_of(w.u32());
const AMediaDrmSessionId session = host_array(w.u32());
const char* algorithm = ptr<const char>(w.u32());
auto* key = ptr<std::uint8_t>(w.u32());
const auto* message = ptr<const std::uint8_t>(w.u32());
const std::size_t message_size = w.u32();
const auto* signature = ptr<const std::uint8_t>(w.u32());
const std::size_t signature_size = w.u32();
return drm ? answer(fn(drm, &session, algorithm, key, message, message_size, signature, signature_size)) : kMediaInvalid;
}
gaddr lasting_array(const void* data, std::size_t count, std::size_t size) {
static std::mutex lock;
static std::map<std::pair<const void*, std::size_t>, gaddr> copies;
if (!data || !count) return 0;
std::lock_guard<std::mutex> l(lock);
gaddr& g = copies[{data, count * size}];
if (!g && count * size <= kMediaMost) {
g = arena_alloc(count * size);
if (g) std::memcpy(gmem().host(g), data, count * size);
}
return g;
}
std::uint64_t m_AMediaCodecStore_getSupportedMediaTypes(Thread& t) {
struct Supported {
const char* type;
std::uint32_t mode;
};
MEDIA_FN(media_status_t (*)(const Supported**, std::size_t*), AMediaCodecStore_getSupportedMediaTypes);
Words w{t};
const gaddr out = w.u32(), count_out = w.u32();
if (!fn) return kMediaUnsupported;
if (!out || !count_out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
const Supported* types = nullptr;
std::size_t count = 0;
const media_status_t r = fn(&types, &count);
if (r != AMEDIA_OK) return answer(r);
static std::mutex lock;
static gaddr copy = 0;
static std::size_t copied = 0;
std::lock_guard<std::mutex> l(lock);
if (!copy && types && count) {
copy = arena_alloc(count * 8);
for (std::size_t i = 0; copy && i < count; ++i) {
put_u32(copy + static_cast<gaddr>(i * 8), arena_string(types[i].type));
put_u32(copy + static_cast<gaddr>(i * 8 + 4), types[i].mode);
}
copied = copy ? count : 0;
}
put_u32(out, copy);
put_u32(count_out, static_cast<std::uint32_t>(copied));
return AMEDIA_OK;
}
#define FIND_NEXT(name)                                                                                   \
std::uint64_t m_AMediaCodecStore_##name(Thread& t) {                                                  \
MEDIA_FN(media_status_t (*)(const AMediaFormat*, const AMediaCodecInfo**), AMediaCodecStore_##name); \
Words w{t};                                                                                       \
AMediaFormat* format = media_format(w.u32());                                                     \
const gaddr at = w.u32();                                                                         \
if (!fn) return kMediaUnsupported;                                                                \
if (!format || !at) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);           \
const AMediaCodecInfo* info = static_cast<const AMediaCodecInfo*>(H(kCodecInfo, *gmem().ptr<std::uint32_t>(at))); \
const media_status_t r = fn(format, &info);                                                       \
put_u32(at, PUT(kCodecInfo, info));                                                               \
return answer(r);                                                                                 \
}
FIND_NEXT(findNextDecoderForFormat)
FIND_NEXT(findNextEncoderForFormat)
#undef FIND_NEXT
std::uint64_t m_AMediaCodecStore_getCodecInfo(Thread& t) {
MEDIA_FN(media_status_t (*)(const char*, const AMediaCodecInfo**), AMediaCodecStore_getCodecInfo);
Words w{t};
const char* name = ptr<const char>(w.u32());
const gaddr out = w.u32();
if (!fn) return kMediaUnsupported;
if (!name || !out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
const AMediaCodecInfo* info = nullptr;
const media_status_t r = fn(name, &info);
if (r == AMEDIA_OK) put_u32(out, PUT(kCodecInfo, info));
return answer(r);
}
const AMediaCodecInfo* info_of(std::uint32_t h) { return static_cast<const AMediaCodecInfo*>(H(kCodecInfo, h)); }
#define INFO_TEXT(name)                                                                \
std::uint64_t m_AMediaCodecInfo_##name(Thread& t) {                                \
MEDIA_FN(const char* (*)(const AMediaCodecInfo*), AMediaCodecInfo_##name);     \
Words w{t};                                                                    \
const AMediaCodecInfo* info = info_of(w.u32());                                \
return fn && info ? arena_string(fn(info)) : 0;                                \
}
INFO_TEXT(getCanonicalName)
INFO_TEXT(getMediaType)
#undef INFO_TEXT
#define INFO_NUMBER(name)                                                         \
std::uint64_t m_AMediaCodecInfo_##name(Thread& t) {                           \
MEDIA_FN(std::int32_t (*)(const AMediaCodecInfo*), AMediaCodecInfo_##name); \
Words w{t};                                                               \
const AMediaCodecInfo* info = info_of(w.u32());                           \
return fn && info ? answer(fn(info)) : 0;                                 \
}
INFO_NUMBER(getKind)
INFO_NUMBER(isVendor)
INFO_NUMBER(getMediaCodecInfoType)
INFO_NUMBER(getMaxSupportedInstances)
#undef INFO_NUMBER
#define INFO_FEATURE(name)                                                                     \
std::uint64_t m_AMediaCodecInfo_##name(Thread& t) {                                        \
MEDIA_FN(std::int32_t (*)(const AMediaCodecInfo*, const char*), AMediaCodecInfo_##name); \
Words w{t};                                                                            \
const AMediaCodecInfo* info = info_of(w.u32());                                        \
const char* feature = ptr<const char>(w.u32());                                        \
if (!fn) return 0;                                                                     \
return info && feature ? answer(fn(info, feature)) : static_cast<std::uint32_t>(-1);  \
}
INFO_FEATURE(isFeatureSupported)
INFO_FEATURE(isFeatureRequired)
#undef INFO_FEATURE
std::uint64_t m_AMediaCodecInfo_isFormatSupported(Thread& t) {
MEDIA_FN(std::int32_t (*)(const AMediaCodecInfo*, const AMediaFormat*), AMediaCodecInfo_isFormatSupported);
Words w{t};
const AMediaCodecInfo* info = info_of(w.u32());
AMediaFormat* format = media_format(w.u32());
if (!fn) return 0;
return info && format ? answer(fn(info, format)) : static_cast<std::uint32_t>(-1);
}
#define INFO_CAPS(name, type, kind)                                                              \
std::uint64_t m_AMediaCodecInfo_##name(Thread& t) {                                          \
MEDIA_FN(media_status_t (*)(const AMediaCodecInfo*, const type**), AMediaCodecInfo_##name); \
Words w{t};                                                                              \
const AMediaCodecInfo* info = info_of(w.u32());                                          \
const gaddr out = w.u32();                                                               \
if (!fn) return kMediaUnsupported;                                                       \
if (!info || !out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);    \
const type* caps = nullptr;                                                              \
const media_status_t r = fn(info, &caps);                                                \
if (r == AMEDIA_OK) put_u32(out, PUT(kind, caps));                                       \
return answer(r);                                                                        \
}
INFO_CAPS(getAudioCapabilities, ACodecAudioCapabilities, kAudioCaps)
INFO_CAPS(getVideoCapabilities, ACodecVideoCapabilities, kVideoCaps)
INFO_CAPS(getEncoderCapabilities, ACodecEncoderCapabilities, kEncoderCaps)
#undef INFO_CAPS
#define CAPS_RANGE(prefix, name, type, kind)                                                  \
std::uint64_t m_##prefix##_##name(Thread& t) {                                            \
MEDIA_FN(media_status_t (*)(const type*, void*), prefix##_##name);                     \
Words w{t};                                                                           \
auto* caps = static_cast<const type*>(H(kind, w.u32()));                              \
void* out = ptr<void>(w.u32());                                                       \
if (!fn) return kMediaUnsupported;                                                    \
return answer(caps && out ? fn(caps, out) : AMEDIA_ERROR_INVALID_PARAMETER);          \
}
CAPS_RANGE(ACodecAudioCapabilities, getBitrateRange, ACodecAudioCapabilities, kAudioCaps)
CAPS_RANGE(ACodecVideoCapabilities, getBitrateRange, ACodecVideoCapabilities, kVideoCaps)
CAPS_RANGE(ACodecVideoCapabilities, getSupportedWidths, ACodecVideoCapabilities, kVideoCaps)
CAPS_RANGE(ACodecVideoCapabilities, getSupportedHeights, ACodecVideoCapabilities, kVideoCaps)
CAPS_RANGE(ACodecVideoCapabilities, getSupportedFrameRates, ACodecVideoCapabilities, kVideoCaps)
CAPS_RANGE(ACodecEncoderCapabilities, getQualityRange, ACodecEncoderCapabilities, kEncoderCaps)
CAPS_RANGE(ACodecEncoderCapabilities, getComplexityRange, ACodecEncoderCapabilities, kEncoderCaps)
#undef CAPS_RANGE
#define CAPS_NUMBER(prefix, name, type, kind)                          \
std::uint64_t m_##prefix##_##name(Thread& t) {                     \
MEDIA_FN(std::int32_t (*)(const type*), prefix##_##name);      \
Words w{t};                                                    \
auto* caps = static_cast<const type*>(H(kind, w.u32()));       \
return fn && caps ? answer(fn(caps)) : 0;                      \
}
CAPS_NUMBER(ACodecAudioCapabilities, getMaxInputChannelCount, ACodecAudioCapabilities, kAudioCaps)
CAPS_NUMBER(ACodecAudioCapabilities, getMinInputChannelCount, ACodecAudioCapabilities, kAudioCaps)
CAPS_NUMBER(ACodecVideoCapabilities, getWidthAlignment, ACodecVideoCapabilities, kVideoCaps)
CAPS_NUMBER(ACodecVideoCapabilities, getHeightAlignment, ACodecVideoCapabilities, kVideoCaps)
#undef CAPS_NUMBER
#define CAPS_ARRAY(name, item)                                                                          \
std::uint64_t m_ACodecAudioCapabilities_##name(Thread& t) {                                         \
MEDIA_FN(media_status_t (*)(const ACodecAudioCapabilities*, const void**, std::size_t*), ACodecAudioCapabilities_##name); \
Words w{t};                                                                                     \
auto* caps = static_cast<const ACodecAudioCapabilities*>(H(kAudioCaps, w.u32()));               \
const gaddr array_out = w.u32(), count_out = w.u32();                                           \
if (!fn) return kMediaUnsupported;                                                              \
if (!caps || !array_out || !count_out) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER); \
const void* array = nullptr;                                                                    \
std::size_t count = 0;                                                                          \
const media_status_t r = fn(caps, &array, &count);                                              \
if (r != AMEDIA_OK) return answer(r);                                                           \
const gaddr copy = lasting_array(array, count, item);                                           \
put_u32(array_out, copy);                                                                       \
put_u32(count_out, copy ? static_cast<std::uint32_t>(count) : 0);                               \
return AMEDIA_OK;                                                                               \
}
CAPS_ARRAY(getSupportedSampleRates, 4)
CAPS_ARRAY(getSupportedSampleRateRanges, 8)
CAPS_ARRAY(getInputChannelCountRanges, 8)
#undef CAPS_ARRAY
std::uint64_t m_ACodecAudioCapabilities_isSampleRateSupported(Thread& t) {
MEDIA_FN(std::int32_t (*)(const ACodecAudioCapabilities*, std::int32_t), ACodecAudioCapabilities_isSampleRateSupported);
Words w{t};
auto* caps = static_cast<const ACodecAudioCapabilities*>(H(kAudioCaps, w.u32()));
const auto rate = static_cast<std::int32_t>(w.u32());
return fn && caps ? answer(fn(caps, rate)) : 0;
}
#define VIDEO_RANGE_FOR(name)                                                                                 \
std::uint64_t m_ACodecVideoCapabilities_##name(Thread& t) {                                               \
MEDIA_FN(media_status_t (*)(const ACodecVideoCapabilities*, std::int32_t, void*), ACodecVideoCapabilities_##name); \
Words w{t};                                                                                           \
auto* caps = static_cast<const ACodecVideoCapabilities*>(H(kVideoCaps, w.u32()));                     \
const auto size = static_cast<std::int32_t>(w.u32());                                                 \
void* out = ptr<void>(w.u32());                                                                       \
if (!fn) return kMediaUnsupported;                                                                    \
return answer(caps && out ? fn(caps, size, out) : AMEDIA_ERROR_INVALID_PARAMETER);                    \
}
VIDEO_RANGE_FOR(getSupportedWidthsFor)
VIDEO_RANGE_FOR(getSupportedHeightsFor)
#undef VIDEO_RANGE_FOR
#define VIDEO_RATES_FOR(name)                                                                                 \
std::uint64_t m_ACodecVideoCapabilities_##name(Thread& t) {                                               \
MEDIA_FN(media_status_t (*)(const ACodecVideoCapabilities*, std::int32_t, std::int32_t, void*), ACodecVideoCapabilities_##name); \
Words w{t};                                                                                           \
auto* caps = static_cast<const ACodecVideoCapabilities*>(H(kVideoCaps, w.u32()));                     \
const auto width = static_cast<std::int32_t>(w.u32());                                                \
const auto height = static_cast<std::int32_t>(w.u32());                                               \
void* out = ptr<void>(w.u32());                                                                       \
if (!fn) return kMediaUnsupported;                                                                    \
return answer(caps && out ? fn(caps, width, height, out) : AMEDIA_ERROR_INVALID_PARAMETER);           \
}
VIDEO_RATES_FOR(getSupportedFrameRatesFor)
VIDEO_RATES_FOR(getAchievableFrameRatesFor)
#undef VIDEO_RATES_FOR
std::uint64_t m_ACodecVideoCapabilities_getNextSupportedPerformancePoint(Thread& t) {
MEDIA_FN(media_status_t (*)(const ACodecVideoCapabilities*, const ACodecPerformancePoint**), ACodecVideoCapabilities_getNextSupportedPerformancePoint);
Words w{t};
auto* caps = static_cast<const ACodecVideoCapabilities*>(H(kVideoCaps, w.u32()));
const gaddr at = w.u32();
if (!fn) return kMediaUnsupported;
if (!caps || !at) return static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_PARAMETER);
const auto* point = static_cast<const ACodecPerformancePoint*>(H(kPerformancePoint, *gmem().ptr<std::uint32_t>(at)));
const media_status_t r = fn(caps, &point);
put_u32(at, PUT(kPerformancePoint, point));
return answer(r);
}
std::uint64_t m_ACodecVideoCapabilities_areSizeAndRateSupported(Thread& t) {
MEDIA_FN(std::int32_t (*)(const ACodecVideoCapabilities*, std::int32_t, std::int32_t, double), ACodecVideoCapabilities_areSizeAndRateSupported);
Words w{t};
auto* caps = static_cast<const ACodecVideoCapabilities*>(H(kVideoCaps, w.u32()));
const auto width = static_cast<std::int32_t>(w.u32());
const auto height = static_cast<std::int32_t>(w.u32());
const std::uint64_t bits = w.u64();
double rate = 0;
std::memcpy(&rate, &bits, sizeof rate);
return fn && caps ? answer(fn(caps, width, height, rate)) : 0;
}
std::uint64_t m_ACodecVideoCapabilities_isSizeSupported(Thread& t) {
MEDIA_FN(std::int32_t (*)(const ACodecVideoCapabilities*, std::int32_t, std::int32_t), ACodecVideoCapabilities_isSizeSupported);
Words w{t};
auto* caps = static_cast<const ACodecVideoCapabilities*>(H(kVideoCaps, w.u32()));
const auto width = static_cast<std::int32_t>(w.u32());
const auto height = static_cast<std::int32_t>(w.u32());
return fn && caps ? answer(fn(caps, width, height)) : 0;
}
std::uint64_t m_ACodecEncoderCapabilities_isBitrateModeSupported(Thread& t) {
MEDIA_FN(std::int32_t (*)(const ACodecEncoderCapabilities*, std::int32_t), ACodecEncoderCapabilities_isBitrateModeSupported);
Words w{t};
auto* caps = static_cast<const ACodecEncoderCapabilities*>(H(kEncoderCaps, w.u32()));
const auto mode = static_cast<std::int32_t>(w.u32());
return fn && caps ? answer(fn(caps, mode)) : 0;
}
std::uint64_t m_ACodecPerformancePoint_create(Thread& t) {
MEDIA_FN(ACodecPerformancePoint* (*)(std::int32_t, std::int32_t, std::int32_t), ACodecPerformancePoint_create);
Words w{t};
const auto width = static_cast<std::int32_t>(w.u32());
const auto height = static_cast<std::int32_t>(w.u32());
const auto rate = static_cast<std::int32_t>(w.u32());
return fn ? PUT(kPerformancePoint, fn(width, height, rate)) : media_nothing();
}
std::uint64_t m_ACodecPerformancePoint_destroy(Thread& t) {
MEDIA_FN(void (*)(ACodecPerformancePoint*), ACodecPerformancePoint_destroy);
Words w{t};
const std::uint32_t h = w.u32();
auto* point = static_cast<ACodecPerformancePoint*>(handles().part(HandleKind::kPerformancePoint, h));
if (!fn || !point) return 0;
fn(point);
handles().drop(HandleKind::kPerformancePoint, h);
return 0;
}
std::uint64_t m_ACodecPerformancePoint_coversFormat(Thread& t) {
MEDIA_FN(std::int32_t (*)(const ACodecPerformancePoint*, const AMediaFormat*), ACodecPerformancePoint_coversFormat);
Words w{t};
auto* point = static_cast<const ACodecPerformancePoint*>(H(kPerformancePoint, w.u32()));
AMediaFormat* format = media_format(w.u32());
return fn && point && format ? answer(fn(point, format)) : 0;
}
#define POINTS(name)                                                                                         \
std::uint64_t m_ACodecPerformancePoint_##name(Thread& t) {                                               \
MEDIA_FN(std::int32_t (*)(const ACodecPerformancePoint*, const ACodecPerformancePoint*), ACodecPerformancePoint_##name); \
Words w{t};                                                                                          \
auto* one = static_cast<const ACodecPerformancePoint*>(H(kPerformancePoint, w.u32()));               \
auto* another = static_cast<const ACodecPerformancePoint*>(H(kPerformancePoint, w.u32()));           \
return fn && one && another ? answer(fn(one, another)) : 0;                                          \
}
POINTS(covers)
POINTS(equals)
#undef POINTS
}
void media_more_register(const std::function<void(const char*, std::uint32_t, HostFn)>& add) {
#define R(name) add(#name, kMedia_##name, &m_##name)
R(AImageReader_new);
R(AImageReader_newWithUsage);
R(AImageReader_newWithDataSpace);
R(AImageReader_delete);
R(AImageReader_getWindow);
R(AImageReader_getWidth);
R(AImageReader_getHeight);
R(AImageReader_getFormat);
R(AImageReader_getMaxImages);
R(AImageReader_acquireNextImage);
R(AImageReader_acquireLatestImage);
R(AImageReader_acquireNextImageAsync);
R(AImageReader_acquireLatestImageAsync);
R(AImageReader_setImageListener);
R(AImageReader_setBufferRemovedListener);
R(AImage_delete);
R(AImage_deleteAsync);
R(AImage_getWidth);
R(AImage_getHeight);
R(AImage_getFormat);
R(AImage_getCropRect);
R(AImage_getTimestamp);
R(AImage_getNumberOfPlanes);
R(AImage_getPlanePixelStride);
R(AImage_getPlaneRowStride);
R(AImage_getPlaneData);
R(AImage_getHardwareBuffer);
R(AImage_getDataSpace);
R(AMediaDrm_isCryptoSchemeSupported);
R(AMediaDrm_createByUUID);
R(AMediaDrm_release);
R(AMediaDrm_setOnEventListener);
R(AMediaDrm_setOnExpirationUpdateListener);
R(AMediaDrm_setOnKeysChangeListener);
R(AMediaDrm_openSession);
R(AMediaDrm_closeSession);
R(AMediaDrm_getKeyRequest);
R(AMediaDrm_getKeyRequestWithDefaultUrlAndType);
R(AMediaDrm_provideKeyResponse);
R(AMediaDrm_restoreKeys);
R(AMediaDrm_removeKeys);
R(AMediaDrm_queryKeyStatus);
R(AMediaDrm_getProvisionRequest);
R(AMediaDrm_provideProvisionResponse);
R(AMediaDrm_getSecureStops);
R(AMediaDrm_releaseSecureStops);
R(AMediaDrm_getPropertyString);
R(AMediaDrm_getPropertyByteArray);
R(AMediaDrm_setPropertyString);
R(AMediaDrm_setPropertyByteArray);
R(AMediaDrm_encrypt);
R(AMediaDrm_decrypt);
R(AMediaDrm_sign);
R(AMediaDrm_verify);
R(AMediaCodecStore_getSupportedMediaTypes);
R(AMediaCodecStore_findNextDecoderForFormat);
R(AMediaCodecStore_findNextEncoderForFormat);
R(AMediaCodecStore_getCodecInfo);
R(AMediaCodecInfo_getCanonicalName);
R(AMediaCodecInfo_getKind);
R(AMediaCodecInfo_isVendor);
R(AMediaCodecInfo_getMediaCodecInfoType);
R(AMediaCodecInfo_getMediaType);
R(AMediaCodecInfo_getMaxSupportedInstances);
R(AMediaCodecInfo_isFeatureSupported);
R(AMediaCodecInfo_isFeatureRequired);
R(AMediaCodecInfo_isFormatSupported);
R(AMediaCodecInfo_getAudioCapabilities);
R(AMediaCodecInfo_getVideoCapabilities);
R(AMediaCodecInfo_getEncoderCapabilities);
R(ACodecAudioCapabilities_getBitrateRange);
R(ACodecAudioCapabilities_getSupportedSampleRates);
R(ACodecAudioCapabilities_getSupportedSampleRateRanges);
R(ACodecAudioCapabilities_getMaxInputChannelCount);
R(ACodecAudioCapabilities_getMinInputChannelCount);
R(ACodecAudioCapabilities_getInputChannelCountRanges);
R(ACodecAudioCapabilities_isSampleRateSupported);
R(ACodecPerformancePoint_create);
R(ACodecPerformancePoint_destroy);
R(ACodecPerformancePoint_coversFormat);
R(ACodecPerformancePoint_covers);
R(ACodecPerformancePoint_equals);
R(ACodecVideoCapabilities_getBitrateRange);
R(ACodecVideoCapabilities_getSupportedWidths);
R(ACodecVideoCapabilities_getSupportedHeights);
R(ACodecVideoCapabilities_getWidthAlignment);
R(ACodecVideoCapabilities_getHeightAlignment);
R(ACodecVideoCapabilities_getSupportedFrameRates);
R(ACodecVideoCapabilities_getSupportedWidthsFor);
R(ACodecVideoCapabilities_getSupportedHeightsFor);
R(ACodecVideoCapabilities_getSupportedFrameRatesFor);
R(ACodecVideoCapabilities_getAchievableFrameRatesFor);
R(ACodecVideoCapabilities_getNextSupportedPerformancePoint);
R(ACodecVideoCapabilities_areSizeAndRateSupported);
R(ACodecVideoCapabilities_isSizeSupported);
R(ACodecEncoderCapabilities_getQualityRange);
R(ACodecEncoderCapabilities_getComplexityRange);
R(ACodecEncoderCapabilities_isBitrateModeSupported);
#undef R
}
}
