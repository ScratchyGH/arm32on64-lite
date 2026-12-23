#include "gl_textures.h"
#include "gl_bridge.h"
#include "host.h"
#include "runtime.h"
#include "settings.h"
#include "texture_decode.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
namespace arm32 {
namespace {
struct Fns {
decltype(::glGetString)* GetString;
decltype(::glGetIntegerv)* GetIntegerv;
decltype(::glPixelStorei)* PixelStorei;
decltype(::glBindBuffer)* BindBuffer;
decltype(::glTexImage2D)* TexImage2D;
decltype(::glTexSubImage2D)* TexSubImage2D;
decltype(::glLineWidth)* LineWidth;
decltype(::glTexImage3D)* TexImage3D;
decltype(::glTexSubImage3D)* TexSubImage3D;
decltype(::glTexImage3DOES)* TexImage3DOES;
decltype(::glTexSubImage3DOES)* TexSubImage3DOES;
decltype(::glGetBufferParameteriv)* GetBufferParameteriv;
decltype(::glMapBufferRange)* MapBufferRange;
decltype(::glUnmapBuffer)* UnmapBuffer;
decltype(::glMapBufferRangeEXT)* MapBufferRangeEXT;
decltype(::glUnmapBufferOES)* UnmapBufferOES;
decltype(::glGetTexLevelParameteriv)* GetTexLevelParameteriv;
EGLContext (*GetCurrentContext)();
};
const Fns& fns() {
static const Fns g = [] {
Fns g{};
#define ARM32_LOAD(name) g.name = reinterpret_cast<decltype(g.name)>(gl_proc("gl" #name));
ARM32_LOAD(GetString) ARM32_LOAD(GetIntegerv) ARM32_LOAD(PixelStorei) ARM32_LOAD(BindBuffer) ARM32_LOAD(TexImage2D)
ARM32_LOAD(TexSubImage2D) ARM32_LOAD(LineWidth) ARM32_LOAD(TexImage3D) ARM32_LOAD(TexSubImage3D) ARM32_LOAD(TexImage3DOES)
ARM32_LOAD(TexSubImage3DOES) ARM32_LOAD(GetBufferParameteriv) ARM32_LOAD(MapBufferRange) ARM32_LOAD(UnmapBuffer)
ARM32_LOAD(MapBufferRangeEXT) ARM32_LOAD(UnmapBufferOES) ARM32_LOAD(GetTexLevelParameteriv)
#undef ARM32_LOAD
void* egl = dlopen(kHostEgl, RTLD_NOW | RTLD_LOCAL);
g.GetCurrentContext = egl ? reinterpret_cast<EGLContext (*)()>(dlsym(egl, "eglGetCurrentContext")) : nullptr;
return g;
}();
return g;
}
void invalid_value(const Fns& g) { g.LineWidth(0.0f); }
void invalid_operation(const Fns& g) { g.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr); }
constexpr std::uint32_t bit(TexFormat f) { return 1u << static_cast<unsigned>(f); }
constexpr std::uint32_t kPvrtcAll = bit(TexFormat::kPvrtc4Rgb) | bit(TexFormat::kPvrtc2Rgb) | bit(TexFormat::kPvrtc4Rgba) | bit(TexFormat::kPvrtc2Rgba);
constexpr std::uint32_t kAtcAll = bit(TexFormat::kAtcRgb) | bit(TexFormat::kAtcExplicit) | bit(TexFormat::kAtcInterpolated);
constexpr std::uint32_t kDxt1 = bit(TexFormat::kDxt1Rgb) | bit(TexFormat::kDxt1Rgba);
constexpr std::uint32_t kS3tcAll = kDxt1 | bit(TexFormat::kDxt3) | bit(TexFormat::kDxt5);
struct Context {
EGLContext self = EGL_NO_CONTEXT;
std::string version;
int major = 0, minor = 0;
std::uint32_t takes = 0, logged = 0;
bool row_length = false, unpack_buffer = false;
GLint max_size = 0, max_depth = 0;
bool read = false;
};
std::mutex g_lock;
std::unordered_map<EGLContext, Context> g_contexts;
bool has(const char* all, const char* name) {
const std::size_t length = std::strlen(name);
for (const char* at = all; at && (at = std::strstr(at, name)); at += length) {
if ((at == all || at[-1] == ' ') && (at[length] == ' ' || !at[length])) return true;
}
return false;
}
void read_context(const Fns& g, Context& c, EGLContext self, const char* text) {
c = Context{};
c.self = self;
c.version = text;
c.read = true;
const char* at = std::strstr(text, "OpenGL ES");
for (at = at ? at + 9 : text; *at && (*at < '0' || *at > '9'); ++at) {}
if (std::sscanf(at, "%d.%d", &c.major, &c.minor) != 2) c.major = 2, c.minor = 0;
GLint count = 0;
g.GetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &count);
std::vector<GLint> listed(static_cast<std::size_t>(std::max(count, 0)));
if (!listed.empty()) g.GetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, listed.data());
for (GLint v : listed) {
if (const TexFormat f = tex_format(static_cast<std::uint32_t>(v)); f != TexFormat::kNone) c.takes |= bit(f);
}
const char* ext = reinterpret_cast<const char*>(g.GetString(GL_EXTENSIONS));
if (has(ext, "GL_IMG_texture_compression_pvrtc")) c.takes |= kPvrtcAll;
if (has(ext, "GL_AMD_compressed_ATC_texture") || has(ext, "GL_ATI_texture_compression_atitc")) c.takes |= kAtcAll;
if (has(ext, "GL_EXT_texture_compression_s3tc") || has(ext, "GL_NV_texture_compression_s3tc")) c.takes |= kS3tcAll;
if (has(ext, "GL_EXT_texture_compression_dxt1")) c.takes |= kDxt1;
if (has(ext, "GL_ANGLE_texture_compression_dxt3")) c.takes |= bit(TexFormat::kDxt3);
if (has(ext, "GL_ANGLE_texture_compression_dxt5")) c.takes |= bit(TexFormat::kDxt5);
c.row_length = c.major >= 3 || has(ext, "GL_EXT_unpack_subimage");
c.unpack_buffer = c.major >= 3 || has(ext, "GL_NV_pixel_buffer_object");
g.GetIntegerv(GL_MAX_TEXTURE_SIZE, &c.max_size);
if (c.major >= 3) {
GLint three_d = 0, layers = 0;
g.GetIntegerv(GL_MAX_3D_TEXTURE_SIZE, &three_d);
g.GetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &layers);
c.max_depth = std::max(three_d, layers);
} else if (has(ext, "GL_OES_texture_3D")) {
g.GetIntegerv(GL_MAX_3D_TEXTURE_SIZE_OES, &c.max_depth);
}
if (c.max_size <= 0) c.max_size = 16384;
if (c.max_depth <= 0) c.max_depth = 2048;
}
Context current(const Fns& g) {
const EGLContext self = g.GetCurrentContext ? g.GetCurrentContext() : EGL_NO_CONTEXT;
const auto* version = reinterpret_cast<const char*>(g.GetString(GL_VERSION));
const char* text = version ? version : "";
std::lock_guard<std::mutex> l(g_lock);
Context& c = g_contexts[self];
if (!c.read || c.version != text) read_context(g, c, self, text);
return c;
}
enum class Mode { kAuto, kAll, kOff };
Mode mode() {
static const Mode m = [] {
const std::string v = setting("texdecode");
return v == "all" ? Mode::kAll : v == "off" ? Mode::kOff : Mode::kAuto;
}();
return m;
}
bool decoded(const Context& c, TexFormat f) { return mode() == Mode::kAll || !(c.takes & bit(f)); }
void tell(const Context& c, TexFormat f, GLsizei w, GLsizei h, double ms) {
{
std::lock_guard<std::mutex> l(g_lock);
const auto at = g_contexts.find(c.self);
if (at == g_contexts.end() || (at->second.logged & bit(f))) return;
at->second.logged |= bit(f);
}
if (c.takes & bit(f)) {
log("arm32: gl: decoded %s textures to 8-bit RGBA, though the GPU takes them (texdecode=all); the first, %d x %d, in %.1f ms",
tex_name(f), w, h, ms);
} else {
log("arm32: gl: decoded %s textures the GPU does not take to 8-bit RGBA; the first, %d x %d, in %.1f ms", tex_name(f), w, h, ms);
}
}
class PlainUnpack {
public:
PlainUnpack(const Fns& g, const Context& c, bool three_d, GLint buffer = -1) : g_(g) {
g.GetIntegerv(GL_UNPACK_ALIGNMENT, &alignment_);
if (alignment_ > 4) g.PixelStorei(GL_UNPACK_ALIGNMENT, 4);
const int count = c.major >= 3 ? (three_d ? 5 : 3) : c.row_length ? 3 : 0;
for (int i = 0; i < count; ++i) {
g.GetIntegerv(kNames[i], &values_[i]);
if (values_[i]) g.PixelStorei(kNames[i], 0);
}
if (c.unpack_buffer) {
if (buffer < 0) g.GetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
buffer_ = buffer;
if (buffer_) g.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
}
}
~PlainUnpack() {
if (alignment_ > 4) g_.PixelStorei(GL_UNPACK_ALIGNMENT, alignment_);
for (int i = 0; i < 5; ++i) {
if (values_[i]) g_.PixelStorei(kNames[i], values_[i]);
}
if (buffer_) g_.BindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(buffer_));
}
PlainUnpack(const PlainUnpack&) = delete;
PlainUnpack& operator=(const PlainUnpack&) = delete;
private:
static constexpr GLenum kNames[5] = {GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT,
GL_UNPACK_SKIP_IMAGES};
const Fns& g_;
GLint alignment_ = 4, values_[5] = {}, buffer_ = 0;
};
class Source {
public:
bool open(const Fns& g, const Context& c, const void* data, std::int64_t size) {
GLint& buffer = buffer_;
if (c.unpack_buffer) g.GetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
if (!buffer) {
if (reinterpret_cast<std::uintptr_t>(data) >= kLowestGuestPointer) bytes_ = static_cast<const std::uint8_t*>(data);
return true;
}
std::uintptr_t offset = reinterpret_cast<std::uintptr_t>(data);
if (offset >= kLowestGuestPointer) offset = guest_addr(data);
GLint length = 0, mapped = 0;
g.GetBufferParameteriv(GL_PIXEL_UNPACK_BUFFER, GL_BUFFER_SIZE, &length);
if (c.major >= 3) g.GetBufferParameteriv(GL_PIXEL_UNPACK_BUFFER, GL_BUFFER_MAPPED, &mapped);
if (mapped || offset + static_cast<std::uint64_t>(size) > static_cast<std::uint64_t>(std::max(length, 0))) {
invalid_operation(g);
return false;
}
if (size == 0) return true;
auto* map = c.major >= 3 ? g.MapBufferRange : g.MapBufferRangeEXT;
unmap_ = c.major >= 3 ? g.UnmapBuffer : g.UnmapBufferOES;
if (!map || !unmap_) {
invalid_operation(g);
return false;
}
void* at = map(GL_PIXEL_UNPACK_BUFFER, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size), GL_MAP_READ_BIT);
if (!at) return false;
bytes_ = static_cast<const std::uint8_t*>(at);
mapped_ = true;
return true;
}
const std::uint8_t* bytes() const { return bytes_; }
GLint buffer() const { return buffer_; }
void close() {
if (mapped_) unmap_(GL_PIXEL_UNPACK_BUFFER);
mapped_ = false;
bytes_ = nullptr;
}
~Source() { close(); }
private:
const std::uint8_t* bytes_ = nullptr;
GLint buffer_ = 0;
GLboolean (*unmap_)(GLenum) = nullptr;
bool mapped_ = false;
};
unsigned decode_threads() {
static const unsigned n = std::clamp(std::thread::hardware_concurrency(), 1u, 4u);
return n;
}
std::unique_ptr<std::uint8_t[]> decode_all(TexFormat f, const std::uint8_t* src, std::uint32_t w, std::uint32_t h, std::uint32_t depth) {
const std::uint64_t pixels = static_cast<std::uint64_t>(w) * h;
if (!src || !pixels || !depth) return nullptr;
std::unique_ptr<std::uint8_t[]> out(new (std::nothrow) std::uint8_t[pixels * depth * 4]);
if (!out) {
static std::atomic<bool> told{false};
if (!told.exchange(true)) log("arm32: gl: no memory to decode a %s texture of %u x %u x %u", tex_name(f), w, h, depth);
return nullptr;
}
const auto slice = static_cast<std::size_t>(tex_image_size(f, w, h));
for (std::uint32_t z = 0; z < depth; ++z) tex_decode_image(f, src + z * slice, w, h, out.get() + z * pixels * 4, decode_threads());
return out;
}
double since(std::chrono::steady_clock::time_point t0) {
return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
bool sub_fits(const Fns& g, const Context& c, TexFormat f, GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h) {
GLint lw = -1, lh = -1;
if ((c.major > 3 || (c.major == 3 && c.minor >= 1)) && g.GetTexLevelParameteriv) {
g.GetTexLevelParameteriv(target, level, GL_TEXTURE_WIDTH, &lw);
g.GetTexLevelParameteriv(target, level, GL_TEXTURE_HEIGHT, &lh);
}
if (tex_pvrtc(f)) {
if (x != 0 || y != 0) return false;
return lw >= 0 ? w == lw && h == lh : tex_size_allowed(f, w, h);
}
if (x % 4 || y % 4) return false;
return lw < 0 || ((w % 4 == 0 || x + w == lw) && (h % 4 == 0 || y + h == lh));
}
GLenum storage_format(GLenum internalformat, GLsizei w, GLsizei h, GLenum target_3d) {
const TexFormat f = tex_format(internalformat);
if (f == TexFormat::kNone || mode() == Mode::kOff || (target_3d && tex_pvrtc(f))) return internalformat;
const Fns& g = fns();
const Context c = current(g);
if (!decoded(c, f)) return internalformat;
if (tex_s3tc(f) && target_3d == GL_TEXTURE_3D) {
invalid_operation(g);
return 0;
}
if (w >= 0 && h >= 0 && !tex_size_allowed(f, w, h)) {
invalid_value(g);
return 0;
}
return GL_RGBA8;
}
template <class Put, class Refuse>
void put_image(const Fns& g, const Context& c, bool three_d, TexFormat f, GLsizei w, GLsizei h, GLsizei depth, GLint level, GLint border,
GLsizei imageSize, const void* data, Put put, Refuse refuse) {
if (border != 0 && tex_s3tc(f)) return invalid_operation(g);
if (w < 0 || h < 0 || depth < 0 || level < 0 || border != 0 || w > c.max_size || h > c.max_size || depth > c.max_depth) {
PlainUnpack plain(g, c, three_d);
return refuse();
}
if (!tex_size_allowed(f, w, h)) return invalid_value(g);
if (imageSize != tex_image_size(f, w, h) * depth) return invalid_value(g);
Source source;
if (!source.open(g, c, data, imageSize)) return;
const auto t0 = std::chrono::steady_clock::now();
const auto pixels = decode_all(f, source.bytes(), static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(depth));
const double ms = since(t0);
source.close();
{
PlainUnpack plain(g, c, three_d, source.buffer());
put(pixels.get());
}
if (pixels) tell(c, f, w, h, ms);
}
template <class Put>
void put_sub_image(const Fns& g, const Context& c, bool three_d, TexFormat f, GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei w,
GLsizei h, GLsizei depth, GLsizei imageSize, const void* data, Put put) {
if (x < 0 || y < 0 || z < 0 || w < 0 || h < 0 || depth < 0 || level < 0 || w > c.max_size || h > c.max_size || depth > c.max_depth) {
return invalid_value(g);
}
if (!sub_fits(g, c, f, target, level, x, y, w, h)) return invalid_operation(g);
if (imageSize != tex_image_size(f, w, h) * depth) return invalid_value(g);
Source source;
if (!source.open(g, c, data, imageSize)) return;
const auto t0 = std::chrono::steady_clock::now();
const auto pixels = decode_all(f, source.bytes(), static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(depth));
const double ms = since(t0);
source.close();
if (!pixels) return;
{
PlainUnpack plain(g, c, three_d, source.buffer());
put(pixels.get());
}
tell(c, f, w, h, ms);
}
}
void textures_context_created(EGLContext c) {
std::lock_guard<std::mutex> l(g_lock);
g_contexts.erase(c);
}
void tex_glCompressedTexImage2D(void (*fn)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void*), GLenum target,
GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize,
const void* data) {
const TexFormat f = tex_format(internalformat);
if (f == TexFormat::kNone || mode() == Mode::kOff) return fn(target, level, internalformat, width, height, border, imageSize, data);
const Fns& g = fns();
const Context c = current(g);
if (!decoded(c, f)) return fn(target, level, internalformat, width, height, border, imageSize, data);
put_image(g, c, false, f, width, height, 1, level, border, imageSize, data,
[&](const std::uint8_t* pixels) { g.TexImage2D(target, level, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels); },
[&] { g.TexImage2D(target, level, GL_RGBA, width, height, border, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); });
}
void tex_glCompressedTexSubImage2D(void (*fn)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void*), GLenum target,
GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format,
GLsizei imageSize, const void* data) {
const TexFormat f = tex_format(format);
if (f == TexFormat::kNone || mode() == Mode::kOff) return fn(target, level, xoffset, yoffset, width, height, format, imageSize, data);
const Fns& g = fns();
const Context c = current(g);
if (!decoded(c, f)) return fn(target, level, xoffset, yoffset, width, height, format, imageSize, data);
put_sub_image(g, c, false, f, target, level, xoffset, yoffset, 0, width, height, 1, imageSize, data, [&](const std::uint8_t* pixels) {
g.TexSubImage2D(target, level, xoffset, yoffset, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
});
}
namespace {
void image_3d(void (*fn)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLsizei, GLint, GLsizei, const void*), bool oes, GLenum target,
GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLsizei imageSize,
const void* data) {
const TexFormat f = tex_format(internalformat);
if (f == TexFormat::kNone || mode() == Mode::kOff || tex_pvrtc(f)) {
return fn(target, level, internalformat, width, height, depth, border, imageSize, data);
}
const Fns& g = fns();
const Context c = current(g);
const auto image = [&](GLint edge, const std::uint8_t* pixels) {
if (oes) g.TexImage3DOES(target, level, GL_RGBA, width, height, depth, edge, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
else g.TexImage3D(target, level, GL_RGBA, width, height, depth, edge, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
};
const bool there = oes ? g.TexImage3DOES != nullptr : g.TexImage3D != nullptr;
if (!decoded(c, f) || !there) return fn(target, level, internalformat, width, height, depth, border, imageSize, data);
if (tex_s3tc(f) && target == GL_TEXTURE_3D) return invalid_operation(g);
put_image(g, c, true, f, width, height, depth, level, border, imageSize, data, [&](const std::uint8_t* pixels) { image(0, pixels); },
[&] { image(border, nullptr); });
}
void sub_image_3d(void (*fn)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLsizei, const void*), bool oes,
GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth,
GLenum format, GLsizei imageSize, const void* data) {
const TexFormat f = tex_format(format);
if (f == TexFormat::kNone || mode() == Mode::kOff || tex_pvrtc(f)) {
return fn(target, level, xoffset, yoffset, zoffset, width, height, depth, format, imageSize, data);
}
const Fns& g = fns();
const Context c = current(g);
auto* sub = oes ? g.TexSubImage3DOES : g.TexSubImage3D;
if (!decoded(c, f) || !sub) return fn(target, level, xoffset, yoffset, zoffset, width, height, depth, format, imageSize, data);
put_sub_image(g, c, true, f, target, level, xoffset, yoffset, zoffset, width, height, depth, imageSize, data, [&](const std::uint8_t* pixels) {
sub(target, level, xoffset, yoffset, zoffset, width, height, depth, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
});
}
}
void tex_glCompressedTexImage3D(void (*fn)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLsizei, GLint, GLsizei, const void*), GLenum target,
GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth, GLint border,
GLsizei imageSize, const void* data) {
image_3d(fn, false, target, level, internalformat, width, height, depth, border, imageSize, data);
}
void tex_glCompressedTexImage3DOES(void (*fn)(GLenum, GLint, GLenum, GLsizei, GLsizei, GLsizei, GLint, GLsizei, const void*), GLenum target,
GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth, GLint border,
GLsizei imageSize, const void* data) {
image_3d(fn, true, target, level, internalformat, width, height, depth, border, imageSize, data);
}
void tex_glCompressedTexSubImage3D(void (*fn)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLsizei, const void*),
GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height,
GLsizei depth, GLenum format, GLsizei imageSize, const void* data) {
sub_image_3d(fn, false, target, level, xoffset, yoffset, zoffset, width, height, depth, format, imageSize, data);
}
void tex_glCompressedTexSubImage3DOES(void (*fn)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLsizei, const void*),
GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width,
GLsizei height, GLsizei depth, GLenum format, GLsizei imageSize, const void* data) {
sub_image_3d(fn, true, target, level, xoffset, yoffset, zoffset, width, height, depth, format, imageSize, data);
}
void tex_glTexStorage2D(void (*fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei), GLenum target, GLsizei levels, GLenum internalformat,
GLsizei width, GLsizei height) {
if (const GLenum used = storage_format(internalformat, width, height, 0)) fn(target, levels, used, width, height);
}
void tex_glTexStorage2DEXT(void (*fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei), GLenum target, GLsizei levels, GLenum internalformat,
GLsizei width, GLsizei height) {
if (const GLenum used = storage_format(internalformat, width, height, 0)) fn(target, levels, used, width, height);
}
void tex_glTextureStorage2DEXT(void (*fn)(GLuint, GLenum, GLsizei, GLenum, GLsizei, GLsizei), GLuint texture, GLenum target, GLsizei levels,
GLenum internalformat, GLsizei width, GLsizei height) {
if (const GLenum used = storage_format(internalformat, width, height, 0)) fn(texture, target, levels, used, width, height);
}
void tex_glTexStorage3D(void (*fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei), GLenum target, GLsizei levels, GLenum internalformat,
GLsizei width, GLsizei height, GLsizei depth) {
if (const GLenum used = storage_format(internalformat, width, height, target)) fn(target, levels, used, width, height, depth);
}
void tex_glTexStorage3DEXT(void (*fn)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei), GLenum target, GLsizei levels,
GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth) {
if (const GLenum used = storage_format(internalformat, width, height, target)) fn(target, levels, used, width, height, depth);
}
void tex_glTextureStorage3DEXT(void (*fn)(GLuint, GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei), GLuint texture, GLenum target,
GLsizei levels, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth) {
if (const GLenum used = storage_format(internalformat, width, height, target)) fn(texture, target, levels, used, width, height, depth);
}
}
