#include "gl_bridge.h"
#include "opensl_numbers.h"
#include "trap_code.h"
#include <SLES/OpenSLES.h>
#include <SLES/OpenSLES_Android.h>
#include <dlfcn.h>
#include <tuple>
namespace arm32 {
namespace {
enum Kind {
kObject, kEngine, kPlay, kBufferQueue, kVolume, kConfig, kSeek, kPrefetchStatus, kPlaybackRate, kMuteSolo, kEffectSend, kMetadata, kKinds
};
constexpr std::pair<const char*, Kind> kBridged[] = {
{"SL_IID_OBJECT", kObject}, {"SL_IID_ENGINE", kEngine}, {"SL_IID_PLAY", kPlay}, {"SL_IID_BUFFERQUEUE", kBufferQueue},
{"SL_IID_ANDROIDSIMPLEBUFFERQUEUE", kBufferQueue}, {"SL_IID_VOLUME", kVolume}, {"SL_IID_ANDROIDCONFIGURATION", kConfig},
{"SL_IID_SEEK", kSeek}, {"SL_IID_PREFETCHSTATUS", kPrefetchStatus}, {"SL_IID_PLAYBACKRATE", kPlaybackRate},
{"SL_IID_MUTESOLO", kMuteSolo}, {"SL_IID_EFFECTSEND", kEffectSend}, {"SL_IID_METADATAEXTRACTION", kMetadata},
};
constexpr std::uint32_t kMethodsPerKind = 32;
constexpr std::uint32_t kMethodOffset = 0x3100;
constexpr SLresult kUnsupported = SL_RESULT_FEATURE_UNSUPPORTED;
struct Method {
Method(HostFn f, bool w = false) : fn(f), waits(w) {}
HostFn fn;
bool waits;
};
Method waits(HostFn fn) { return Method(fn, true); }
void* sl_lib() {
static void* lib = dlopen("libOpenSLES.so", RTLD_NOW | RTLD_LOCAL);
return lib;
}
std::uint64_t iid_index(gaddr g) {
if (!g || !gmem().readable(g, 16)) return kSl_data_count;
const std::uint8_t* b = gmem().host(g);
if (std::memcmp(b, "ARM32IID", 8) != 0) return kSl_data_count;
std::uint64_t index = 0;
for (int i = 8; i < 16; ++i) index = index << 8 | b[i];
return std::min<std::uint64_t>(index, kSl_data_count);
}
SLInterfaceID host_iid(gaddr g) {
const std::uint64_t index = iid_index(g);
void* sym = index < kSl_data_count ? dlsym(sl_lib(), kSl_data_names[index]) : nullptr;
return sym ? *static_cast<const SLInterfaceID*>(sym) : nullptr;
}
std::vector<SLInterfaceID> host_iids(gaddr array, SLuint32 n) {
std::vector<SLInterfaceID> v(n);
for (SLuint32 i = 0; i < n; ++i) v[i] = host_iid(*gmem().ptr<std::uint32_t>(array + i * 4));
return v;
}
struct Callback {
gaddr fn;
gaddr context;
gaddr proxy;
};
struct Proxy {
const void* host;
Kind kind;
const void* parent;
std::vector<Callback*> callbacks;
};
std::mutex g_proxies_lock;
std::unordered_map<gaddr, Proxy> g_proxies;
std::unordered_map<const void*, gaddr> g_proxy_of;
std::array<gaddr, kKinds> g_tables{};
gaddr proxy_for(const void* host, Kind kind, const void* parent = nullptr) {
if (!host) return 0;
std::lock_guard<std::mutex> l(g_proxies_lock);
auto it = g_proxy_of.find(host);
if (it != g_proxy_of.end()) {
Proxy& old = g_proxies[it->second];
if (old.kind == kind) {
old.parent = parent;
return it->second;
}
for (Callback* cb : old.callbacks) delete cb;
g_proxies.erase(it->second);
g_proxy_of.erase(it);
}
gaddr p = arena_alloc(4);
*gmem().ptr<std::uint32_t>(p) = g_tables[kind];
g_proxies[p] = Proxy{host, kind, parent, {}};
g_proxy_of[host] = p;
return p;
}
void keep_callback(gaddr proxy, Callback* cb) {
std::lock_guard<std::mutex> l(g_proxies_lock);
auto it = g_proxies.find(proxy);
if (it != g_proxies.end()) it->second.callbacks.push_back(cb);
}
template <class T>
T host_of(gaddr proxy) {
std::lock_guard<std::mutex> l(g_proxies_lock);
auto it = g_proxies.find(proxy);
return it == g_proxies.end() ? nullptr : static_cast<T>(it->second.host);
}
void put_u32(gaddr out, std::uint32_t v) {
if (out) *gmem().ptr<std::uint32_t>(out) = v;
}
struct DataStorage {
union {
SLDataLocator_AndroidSimpleBufferQueue bq;
SLDataLocator_OutputMix mix;
SLDataLocator_URI uri;
SLDataLocator_AndroidFD fd;
SLDataLocator_IODevice io;
SLuint32 type;
} locator;
union {
SLDataFormat_PCM pcm;
SLAndroidDataFormat_PCM_EX pcm_ex;
SLDataFormat_MIME mime;
SLuint32 type;
} format;
SLDataSource source;
SLDataSink sink;
};
bool convert_locator(gaddr g, DataStorage& d) {
if (!g) return false;
auto* w = gmem().ptr<std::uint32_t>(g);
d.locator.type = w[0];
switch (w[0]) {
case SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE:
case SL_DATALOCATOR_BUFFERQUEUE:
d.locator.bq.numBuffers = w[1];
return true;
case SL_DATALOCATOR_OUTPUTMIX:
d.locator.mix.outputMix = host_of<SLObjectItf>(w[1]);
return true;
case SL_DATALOCATOR_URI:
d.locator.uri.URI = static_cast<SLchar*>(guest_ptr(w[1]));
return true;
case SL_DATALOCATOR_ANDROIDFD:
d.locator.fd.fd = static_cast<SLint32>(w[1]);
std::memcpy(&d.locator.fd.offset, gmem().host(g + 8), 8);
std::memcpy(&d.locator.fd.length, gmem().host(g + 16), 8);
return true;
case SL_DATALOCATOR_IODEVICE:
d.locator.io.deviceType = w[1];
d.locator.io.deviceID = w[2];
d.locator.io.device = host_of<SLObjectItf>(w[3]);
return true;
default:
log("arm32: opensl: data locator %#x not supported", w[0]);
return false;
}
}
bool convert_format(gaddr g, DataStorage& d) {
if (!g) return true;
auto* w = gmem().ptr<std::uint32_t>(g);
switch (w[0]) {
case SL_DATAFORMAT_PCM:
std::memcpy(&d.format.pcm, w, sizeof(SLDataFormat_PCM));
return true;
case SL_ANDROID_DATAFORMAT_PCM_EX:
std::memcpy(&d.format.pcm_ex, w, sizeof(SLAndroidDataFormat_PCM_EX));
return true;
case SL_DATAFORMAT_MIME:
d.format.mime.formatType = w[0];
d.format.mime.mimeType = static_cast<SLchar*>(guest_ptr(w[1]));
d.format.mime.containerType = w[2];
return true;
default:
log("arm32: opensl: data format %#x not supported", w[0]);
return false;
}
}
bool convert_data(gaddr g, DataStorage& d, bool sink) {
if (!g) return false;
gaddr locator = *gmem().ptr<std::uint32_t>(g);
gaddr format = *gmem().ptr<std::uint32_t>(g + 4);
if (!convert_locator(locator, d) || !convert_format(format, d)) return false;
void* f = format ? static_cast<void*>(&d.format) : nullptr;
if (sink) d.sink = SLDataSink{&d.locator, f};
else d.source = SLDataSource{&d.locator, f};
return true;
}
void bq_callback(SLAndroidSimpleBufferQueueItf, void* context) {
auto* cb = static_cast<Callback*>(context);
Thread* t = Guest::get().try_current();
if (!t) return;
const auto start = g_stats ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
t->call(cb->fn, {cb->proxy, cb->context});
if (g_stats) note_audio(start);
}
template <class Itf>
void event_callback(Itf, void* context, SLuint32 event) {
auto* cb = static_cast<Callback*>(context);
if (Thread* t = Guest::get().try_current()) t->call(cb->fn, {cb->proxy, cb->context, event});
}
#define SELF(type) auto self = host_of<type>(w.u32()); if (!self) return SL_RESULT_PARAMETER_INVALID
template <class A>
A argument(Words& w) {
if constexpr (std::is_pointer_v<A>) return static_cast<A>(guest_ptr(w.u32()));
else return static_cast<A>(w.u32());
}
template <bool kOfEffect, class Table, class... Args>
std::uint64_t call_method(Thread& t, SLresult (*Table::*which)(const Table* const*, Args...)) {
Words w{t};
SELF(const Table* const*);
std::tuple<Args...> args{argument<Args>(w)...};
if constexpr (kOfEffect) std::get<0>(args) = host_of<const void*>(t.arg(1));
return std::apply([&](Args... a) { return ((*self)->*which)(self, a...); }, args);
}
template <auto kWhich>
std::uint64_t method(Thread& t) { return call_method<false>(t, kWhich); }
template <auto kWhich>
std::uint64_t effect_method(Thread& t) { return call_method<true>(t, kWhich); }
template <class Table, class Function>
std::uint64_t set_callback(Thread& t, SLresult (*Table::*which)(const Table* const*, Function, void*), Function ours) {
Words w{t};
gaddr p = w.u32();
auto self = host_of<const Table* const*>(p);
if (!self) return SL_RESULT_PARAMETER_INVALID;
gaddr fn = w.u32();
gaddr context = w.u32();
if (!fn) return ((*self)->*which)(self, nullptr, nullptr);
auto* cb = new Callback{fn, context, p};
keep_callback(p, cb);
return ((*self)->*which)(self, ours, cb);
}
template <auto kWhich, auto kOurs>
std::uint64_t register_callback(Thread& t) { return set_callback(t, kWhich, kOurs); }
std::uint64_t obj_Realize(Thread& t) { Words w{t}; SELF(SLObjectItf); return (*self)->Realize(self, SL_BOOLEAN_FALSE); }
std::uint64_t obj_Resume(Thread& t) { Words w{t}; SELF(SLObjectItf); return (*self)->Resume(self, SL_BOOLEAN_FALSE); }
std::uint64_t obj_GetInterface(Thread& t) {
Words w{t};
SELF(SLObjectItf);
gaddr iid = w.u32();
gaddr out = w.u32();
const std::uint64_t index = iid_index(iid);
Kind kind = kKinds;
for (const auto& [name, k] : kBridged) {
if (index < kSl_data_count && std::strcmp(name, kSl_data_names[index]) == 0) kind = k;
}
if (index < kSl_data_count && kind == kKinds) {
static std::array<std::atomic<bool>, kSl_data_count> told{};
if (!told[index].exchange(true)) log("arm32: opensl: interface %s is not supported", kSl_data_names[index]);
put_u32(out, 0);
return kUnsupported;
}
const void* itf = nullptr;
SLresult r = (*self)->GetInterface(self, host_iid(iid), &itf);
put_u32(out, r == SL_RESULT_SUCCESS ? proxy_for(itf, kind, self) : 0);
return r;
}
std::uint64_t obj_RegisterCallback(Thread&) {
return SL_RESULT_SUCCESS;
}
std::uint64_t obj_AbortAsyncOperation(Thread& t) { Words w{t}; SELF(SLObjectItf); (*self)->AbortAsyncOperation(self); return 0; }
std::uint64_t obj_Destroy(Thread& t) {
Words w{t};
gaddr p = w.u32();
auto self = host_of<SLObjectItf>(p);
if (!self) return 0;
std::vector<gaddr> gone;
{
std::lock_guard<std::mutex> l(g_proxies_lock);
for (const auto& [proxy, about] : g_proxies) {
if (proxy != p && about.parent != self) continue;
gone.push_back(proxy);
g_proxy_of.erase(about.host);
}
}
(*self)->Destroy(self);
std::lock_guard<std::mutex> l(g_proxies_lock);
for (const gaddr proxy : gone) {
for (Callback* cb : g_proxies[proxy].callbacks) delete cb;
g_proxies.erase(proxy);
}
return 0;
}
std::uint64_t obj_SetLossOfControlInterfaces(Thread& t) {
Words w{t};
SELF(SLObjectItf);
auto n = static_cast<SLint16>(w.u32());
auto ids = host_iids(w.u32(), static_cast<SLuint32>(n > 0 ? n : 0));
return (*self)->SetLossOfControlInterfaces(self, n, ids.data(), static_cast<SLboolean>(w.u32()));
}
std::uint64_t engine_CreateAudioPlayer(Thread& t) {
Words w{t};
SELF(SLEngineItf);
gaddr out = w.u32();
gaddr src = w.u32();
gaddr snk = w.u32();
SLuint32 n = w.u32();
auto ids = host_iids(w.u32(), n);
auto* required = static_cast<const SLboolean*>(guest_ptr(w.u32()));
DataStorage source{}, sink{};
if (!convert_data(src, source, false) || !convert_data(snk, sink, true)) return SL_RESULT_PARAMETER_INVALID;
SLObjectItf player = nullptr;
SLresult r = (*self)->CreateAudioPlayer(self, &player, &source.source, &sink.sink, n, ids.data(), required);
put_u32(out, r == SL_RESULT_SUCCESS ? proxy_for(player, kObject) : 0);
return r;
}
std::uint64_t engine_CreateAudioRecorder(Thread& t) {
Words w{t};
SELF(SLEngineItf);
gaddr out = w.u32();
gaddr src = w.u32();
gaddr snk = w.u32();
SLuint32 n = w.u32();
auto ids = host_iids(w.u32(), n);
auto* required = static_cast<const SLboolean*>(guest_ptr(w.u32()));
DataStorage source{}, sink{};
if (!convert_data(src, source, false) || !convert_data(snk, sink, true)) return SL_RESULT_PARAMETER_INVALID;
SLObjectItf recorder = nullptr;
SLresult r = (*self)->CreateAudioRecorder(self, &recorder, &source.source, &sink.sink, n, ids.data(), required);
put_u32(out, r == SL_RESULT_SUCCESS ? proxy_for(recorder, kObject) : 0);
return r;
}
std::uint64_t engine_CreateOutputMix(Thread& t) {
Words w{t};
SELF(SLEngineItf);
gaddr out = w.u32();
SLuint32 n = w.u32();
auto ids = host_iids(w.u32(), n);
auto* required = static_cast<const SLboolean*>(guest_ptr(w.u32()));
SLObjectItf mix = nullptr;
SLresult r = (*self)->CreateOutputMix(self, &mix, n, ids.data(), required);
put_u32(out, r == SL_RESULT_SUCCESS ? proxy_for(mix, kObject) : 0);
return r;
}
std::uint64_t unsupported(Thread&) { return kUnsupported; }
std::uint64_t sl_CreateEngine(Thread& t) {
static auto fn = reinterpret_cast<SLresult (*)(SLObjectItf*, SLuint32, const SLEngineOption*, SLuint32, const SLInterfaceID*,
const SLboolean*)>(dlsym(sl_lib(), "slCreateEngine"));
Words w{t};
gaddr out = w.u32();
SLuint32 options = w.u32();
auto* option_array = static_cast<const SLEngineOption*>(guest_ptr(w.u32()));
SLuint32 n = w.u32();
auto ids = host_iids(w.u32(), n);
auto* required = static_cast<const SLboolean*>(guest_ptr(w.u32()));
if (!fn) return SL_RESULT_INTERNAL_ERROR;
SLObjectItf engine = nullptr;
SLresult r = fn(&engine, options, option_array, n, ids.data(), required);
put_u32(out, r == SL_RESULT_SUCCESS ? proxy_for(engine, kObject) : 0);
return r;
}
std::uint64_t sl_QueryNumSupportedEngineInterfaces(Thread& t) {
static auto fn = reinterpret_cast<SLresult (*)(SLuint32*)>(dlsym(sl_lib(), "slQueryNumSupportedEngineInterfaces"));
Words w{t};
return fn ? fn(static_cast<SLuint32*>(guest_ptr(w.u32()))) : SL_RESULT_INTERNAL_ERROR;
}
}
void opensl_register() {
register_host_fn(kSl_slCreateEngine, &sl_CreateEngine);
register_host_fn(kSl_slQueryNumSupportedEngineInterfaces, &sl_QueryNumSupportedEngineInterfaces);
register_host_fn(kSl_slQuerySupportedEngineInterfaces, &unsupported);
const std::vector<Method> methods[kKinds] = {
{waits(obj_Realize), waits(obj_Resume), method<&SLObjectItf_::GetState>, obj_GetInterface, obj_RegisterCallback,
obj_AbortAsyncOperation, waits(obj_Destroy), method<&SLObjectItf_::SetPriority>, method<&SLObjectItf_::GetPriority>,
obj_SetLossOfControlInterfaces},
{unsupported, unsupported, engine_CreateAudioPlayer, engine_CreateAudioRecorder, unsupported, unsupported, unsupported,
engine_CreateOutputMix, unsupported, unsupported, method<&SLEngineItf_::QueryNumSupportedInterfaces>, unsupported,
method<&SLEngineItf_::QueryNumSupportedExtensions>, method<&SLEngineItf_::QuerySupportedExtension>,
method<&SLEngineItf_::IsExtensionSupported>},
{waits(method<&SLPlayItf_::SetPlayState>), method<&SLPlayItf_::GetPlayState>, method<&SLPlayItf_::GetDuration>,
waits(method<&SLPlayItf_::GetPosition>), register_callback<&SLPlayItf_::RegisterCallback, &event_callback<SLPlayItf>>,
method<&SLPlayItf_::SetCallbackEventsMask>, method<&SLPlayItf_::GetCallbackEventsMask>, method<&SLPlayItf_::SetMarkerPosition>,
method<&SLPlayItf_::ClearMarkerPosition>, method<&SLPlayItf_::GetMarkerPosition>, method<&SLPlayItf_::SetPositionUpdatePeriod>,
method<&SLPlayItf_::GetPositionUpdatePeriod>},
{method<&SLAndroidSimpleBufferQueueItf_::Enqueue>, method<&SLAndroidSimpleBufferQueueItf_::Clear>,
method<&SLAndroidSimpleBufferQueueItf_::GetState>,
register_callback<&SLAndroidSimpleBufferQueueItf_::RegisterCallback, &bq_callback>},
{method<&SLVolumeItf_::SetVolumeLevel>, method<&SLVolumeItf_::GetVolumeLevel>, method<&SLVolumeItf_::GetMaxVolumeLevel>,
method<&SLVolumeItf_::SetMute>, method<&SLVolumeItf_::GetMute>, method<&SLVolumeItf_::EnableStereoPosition>,
method<&SLVolumeItf_::IsEnabledStereoPosition>, method<&SLVolumeItf_::SetStereoPosition>, method<&SLVolumeItf_::GetStereoPosition>},
{method<&SLAndroidConfigurationItf_::SetConfiguration>, method<&SLAndroidConfigurationItf_::GetConfiguration>},
{method<&SLSeekItf_::SetPosition>, method<&SLSeekItf_::SetLoop>, method<&SLSeekItf_::GetLoop>},
{method<&SLPrefetchStatusItf_::GetPrefetchStatus>, method<&SLPrefetchStatusItf_::GetFillLevel>,
register_callback<&SLPrefetchStatusItf_::RegisterCallback, &event_callback<SLPrefetchStatusItf>>,
method<&SLPrefetchStatusItf_::SetCallbackEventsMask>, method<&SLPrefetchStatusItf_::GetCallbackEventsMask>,
method<&SLPrefetchStatusItf_::SetFillUpdatePeriod>, method<&SLPrefetchStatusItf_::GetFillUpdatePeriod>},
{method<&SLPlaybackRateItf_::SetRate>, method<&SLPlaybackRateItf_::GetRate>, method<&SLPlaybackRateItf_::SetPropertyConstraints>,
method<&SLPlaybackRateItf_::GetProperties>, method<&SLPlaybackRateItf_::GetCapabilitiesOfRate>, method<&SLPlaybackRateItf_::GetRateRange>},
{method<&SLMuteSoloItf_::SetChannelMute>, method<&SLMuteSoloItf_::GetChannelMute>, method<&SLMuteSoloItf_::SetChannelSolo>,
method<&SLMuteSoloItf_::GetChannelSolo>, method<&SLMuteSoloItf_::GetNumChannels>},
{effect_method<&SLEffectSendItf_::EnableEffectSend>, effect_method<&SLEffectSendItf_::IsEnabled>,
method<&SLEffectSendItf_::SetDirectLevel>, method<&SLEffectSendItf_::GetDirectLevel>,
effect_method<&SLEffectSendItf_::SetSendLevel>, effect_method<&SLEffectSendItf_::GetSendLevel>},
{method<&SLMetadataExtractionItf_::GetItemCount>, method<&SLMetadataExtractionItf_::GetKeySize>,
method<&SLMetadataExtractionItf_::GetKey>, method<&SLMetadataExtractionItf_::GetValueSize>, method<&SLMetadataExtractionItf_::GetValue>,
method<&SLMetadataExtractionItf_::AddKeyFilter>, method<&SLMetadataExtractionItf_::ClearKeyFilter>},
};
std::uint32_t code_bytes = kKinds * kMethodsPerKind * kTrapSize;
auto code = static_cast<gaddr>(gmem().map(0, code_bytes, kProtRead | kProtExec, false, "[opensl stubs]"));
for (std::uint32_t k = 0; k < kKinds; ++k) {
gaddr table = arena_alloc(kMethodsPerKind * 4);
g_tables[k] = table;
for (std::uint32_t m = 0; m < kMethodsPerKind; ++m) {
const Method method = m < methods[k].size() ? methods[k][m] : Method(&unsupported);
std::uint32_t number = (method.waits ? kReentrantBase : kHostBase) + kMethodOffset + k * kMethodsPerKind + m;
gaddr stub = code + (k * kMethodsPerKind + m) * kTrapSize;
write_trap(gmem().host(stub), number);
*gmem().ptr<std::uint32_t>(table + m * 4) = stub;
register_host_fn(number, method.fn);
}
}
}
}
