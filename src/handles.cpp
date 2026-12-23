#include "handles.h"
#include "host.h"
namespace arm32 {
namespace {
constexpr std::uint32_t kMark = 0x70000000, kMarkBits = 0xf0000000;
constexpr const char* kKindNames[] = {
"anything", "an EGL display", "an EGL config", "an EGL context", "an EGL surface", "an EGL image", "an EGL sync",
"a GL sync", "a window", "an asset manager", "an asset", "an asset folder", "a configuration", "an input event",
"an input queue", "a looper", "a sensor manager", "a sensor", "a sensor queue", "a choreographer", "an audio builder",
"an audio stream", "a media format", "a codec", "a sample's crypto info", "an extractor", "a media data source",
"a muxer", "a media crypto", "a media DRM", "an image reader", "an image", "a hardware buffer", "a codec's info",
"a codec's audio capabilities", "a codec's video capabilities", "a codec's encoder capabilities", "a performance point"};
static_assert(sizeof kKindNames / sizeof kKindNames[0] == static_cast<std::size_t>(HandleKind::kCount));
const char* kind_name(HandleKind k) { return kKindNames[static_cast<std::size_t>(k)]; }
}
std::uint32_t HandleTable::put(HandleKind kind, const void* p) {
if (!p) return 0;
std::lock_guard<std::mutex> l(lock_);
auto& ids = ids_[static_cast<std::size_t>(kind)];
auto it = ids.find(p);
if (it != ids.end()) return kMark | it->second;
std::uint32_t i;
if (!free_.empty()) {
i = free_.back();
free_.pop_back();
entries_[i] = Entry{p, kind};
} else {
i = static_cast<std::uint32_t>(entries_.size());
entries_.push_back(Entry{p, kind});
}
ids[p] = i;
return kMark | i;
}
std::uint32_t HandleTable::find(HandleKind kind, std::uint32_t h) const {
const std::uint32_t i = h & ~kMarkBits;
if ((h & kMarkBits) != kMark || i >= entries_.size() || !entries_[i].p) return 0;
return kind == HandleKind::kAny || entries_[i].kind == kind ? i : 0;
}
void* HandleTable::get(HandleKind kind, std::uint32_t h) {
if (!h) return nullptr;
std::lock_guard<std::mutex> l(lock_);
const std::uint32_t i = find(kind, h);
if (!i) {
const std::uint32_t at = h & ~kMarkBits;
const bool there = (h & kMarkBits) == kMark && at < entries_.size() && entries_[at].p;
log("arm32: bad handle %#x given for %s: %s", h, kind_name(kind), there ? kind_name(entries_[at].kind) : "no handle");
}
return const_cast<void*>(entries_[i].p);
}
void* HandleTable::part(HandleKind kind, std::uint32_t h) {
void* p = get(kind, h);
std::lock_guard<std::mutex> l(lock_);
auto& ids = ids_[static_cast<std::size_t>(kind)];
if (auto it = ids.find(p); p && it != ids.end() && it->second == (h & ~kMarkBits)) ids.erase(it);
return p;
}
void HandleTable::join(HandleKind kind, std::uint32_t h) {
std::lock_guard<std::mutex> l(lock_);
if (const std::uint32_t i = find(kind, h)) ids_[static_cast<std::size_t>(kind)].emplace(entries_[i].p, i);
}
void HandleTable::drop(HandleKind kind, std::uint32_t h) {
std::lock_guard<std::mutex> l(lock_);
const std::uint32_t i = find(kind, h);
if (!i) return;
auto& ids = ids_[static_cast<std::size_t>(kind)];
if (auto it = ids.find(entries_[i].p); it != ids.end() && it->second == i) ids.erase(it);
entries_[i] = Entry{nullptr, HandleKind::kAny};
free_.push_back(i);
}
HandleTable& handles() {
static HandleTable table;
return table;
}
}
