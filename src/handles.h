#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>
namespace arm32 {
enum class HandleKind : std::uint8_t {
kAny,
kEglDisplay, kEglConfig, kEglContext, kEglSurface, kEglImage, kEglSync, kGlSync,
kWindow, kAssetManager, kAsset, kAssetDir, kConfiguration, kInputEvent, kInputQueue, kLooper,
kSensorManager, kSensor, kSensorQueue, kChoreographer, kAudioBuilder, kAudioStream,
kMediaFormat, kMediaCodec, kCryptoInfo, kMediaExtractor, kDataSource, kMediaMuxer, kMediaCrypto, kMediaDrm,
kImageReader, kImage, kHardwareBuffer, kCodecInfo, kAudioCaps, kVideoCaps, kEncoderCaps, kPerformancePoint,
kCount
};
class HandleTable {
public:
std::uint32_t put(HandleKind kind, const void* p);
void* get(HandleKind kind, std::uint32_t h);
void* part(HandleKind kind, std::uint32_t h);
void join(HandleKind kind, std::uint32_t h);
void drop(HandleKind kind, std::uint32_t h);
private:
struct Entry {
const void* p;
HandleKind kind;
};
std::uint32_t find(HandleKind kind, std::uint32_t h) const;
std::mutex lock_;
std::array<std::unordered_map<const void*, std::uint32_t>, static_cast<std::size_t>(HandleKind::kCount)> ids_;
std::vector<Entry> entries_{Entry{nullptr, HandleKind::kAny}};
std::vector<std::uint32_t> free_;
};
HandleTable& handles();
}
