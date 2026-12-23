#pragma once
#include "gl_bridge.h"
#include <cstdint>
#include <functional>
#include <media/NdkMediaError.h>
struct AMediaFormat;
namespace arm32 {
void* media_proc(const char* name);
#define MEDIA_FN(type, name) static auto fn = reinterpret_cast<type>(media_proc(#name))
constexpr std::uint32_t kMediaUnsupported = static_cast<std::uint32_t>(AMEDIA_ERROR_UNSUPPORTED);
constexpr std::uint32_t kMediaInvalid = static_cast<std::uint32_t>(AMEDIA_ERROR_INVALID_OBJECT);
gaddr media_nothing();
AMediaFormat* media_format(std::uint32_t handle);
std::uint32_t media_format_handle(AMediaFormat* format);
inline void put_u32(std::uint32_t at, std::uint32_t value) {
if (at) *gmem().ptr<std::uint32_t>(at) = value;
}
constexpr std::size_t kMediaMost = 256u << 20;
gaddr media_heap_copy(const void* data, std::size_t size);
void media_heap_free(gaddr g);
struct MediaBuffer {
gaddr at = 0;
std::uint32_t size = 0;
bool reserve(std::size_t want);
void release();
};
void media_more_register(const std::function<void(const char*, std::uint32_t, HostFn)>& add);
}
