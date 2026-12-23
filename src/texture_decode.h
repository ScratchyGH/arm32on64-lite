#pragma once
#include <cstdint>
namespace arm32 {
enum class TexFormat : std::uint8_t {
kNone,
kDxt1Rgb,
kDxt1Rgba,
kDxt3,
kDxt5,
kAtcRgb,
kAtcExplicit,
kAtcInterpolated,
kPvrtc4Rgb,
kPvrtc2Rgb,
kPvrtc4Rgba,
kPvrtc2Rgba,
};
inline constexpr int kTexFormatCount = 12;
TexFormat tex_format(std::uint32_t gl);
std::uint32_t tex_gl(TexFormat f);
const char* tex_name(TexFormat f);
bool tex_pvrtc(TexFormat f);
bool tex_atc(TexFormat f);
bool tex_s3tc(TexFormat f);
std::int64_t tex_image_size(TexFormat f, std::int64_t w, std::int64_t h);
bool tex_size_allowed(TexFormat f, std::int64_t w, std::int64_t h);
bool tex_decode(TexFormat f, const std::uint8_t* src, std::uint32_t w, std::uint32_t h, std::uint32_t y0, std::uint32_t y1,
std::uint8_t* dst);
bool tex_decode_image(TexFormat f, const std::uint8_t* src, std::uint32_t w, std::uint32_t h, std::uint8_t* dst, unsigned threads);
}
