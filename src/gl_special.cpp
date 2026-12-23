#include "gl_bridge.h"
#include "gl_extensions.h"
#include <algorithm>
#include <dlfcn.h>
#include <set>
namespace arm32 {
void* gl_ptr(std::uint32_t v) {
if (!v) return nullptr;
if (v >= kLowestGuestPointer) return gmem().host(v);
return reinterpret_cast<void*>(static_cast<std::uintptr_t>(v));
}
gaddr guest_addr(const void* host) { return gmem().guest(host); }
namespace {
std::mutex g_arena_lock;
gaddr g_arena_next = 0, g_arena_end = 0;
constexpr std::uint32_t kArenaChunk = 1 << 20;
}
gaddr arena_alloc(std::size_t size) {
std::lock_guard<std::mutex> l(g_arena_lock);
size = (size + 7) & ~std::size_t{7};
if (g_arena_next + size > g_arena_end) {
std::uint32_t chunk = static_cast<std::uint32_t>(std::max<std::size_t>(kArenaChunk, size));
std::int64_t at = gmem().map(0, chunk, kProtRead | kProtWrite, false, "[arm32 bridge]");
if (at < 0) return 0;
g_arena_next = static_cast<gaddr>(at);
g_arena_end = g_arena_next + chunk;
}
gaddr p = g_arena_next;
g_arena_next += static_cast<gaddr>(size);
return p;
}
gaddr arena_string(const char* s) {
static std::mutex lock;
static std::unordered_map<std::string, gaddr> copies;
if (!s) return 0;
std::lock_guard<std::mutex> l(lock);
gaddr& g = copies[s];
if (!g) {
const std::size_t n = std::strlen(s) + 1;
g = arena_alloc(n);
if (g) std::memcpy(gmem().host(g), s, n);
}
return g;
}
void* gl_proc(const char* name) {
static void* gles = dlopen(kHostGles, RTLD_NOW | RTLD_LOCAL);
static void* egl = dlopen(kHostEgl, RTLD_NOW | RTLD_LOCAL);
static auto get_proc = egl ? reinterpret_cast<void* (*)(const char*)>(dlsym(egl, "eglGetProcAddress")) : nullptr;
void* f = gles ? dlsym(gles, name) : nullptr;
if (!f) {
static void* gles1 = dlopen(kHostGles1, RTLD_NOW | RTLD_LOCAL);
f = gles1 ? dlsym(gles1, name) : nullptr;
}
if (!f && get_proc) f = get_proc(name);
return f;
}
std::uint64_t gl_missing(const char* name) {
static std::mutex lock;
static std::set<std::string> logged;
std::lock_guard<std::mutex> l(lock);
if (logged.insert(name).second) log("arm32: gl: %s is not available on this device", name);
return 0;
}
namespace {
gaddr gl_string(const GLubyte* s) { return arena_string(reinterpret_cast<const char*>(s)); }
#define ARM32_FN(type, name) static auto fn = reinterpret_cast<type>(gl_proc(#name))
const char* driver_extension(unsigned i) {
static auto at = reinterpret_cast<const GLubyte* (*)(GLenum, GLuint)>(gl_proc("glGetStringi"));
return at ? reinterpret_cast<const char*>(at(GL_EXTENSIONS, i)) : nullptr;
}
unsigned driver_extension_count() {
static auto get = reinterpret_cast<void (*)(GLenum, GLint*)>(gl_proc("glGetIntegerv"));
GLint count = 0;
if (get) get(GL_NUM_EXTENSIONS, &count);
return count > 0 ? static_cast<unsigned>(count) : 0;
}
unsigned offered_extension_count(unsigned count) {
return gl_offered_count(count, [](unsigned i) { return driver_extension(i); });
}
}
std::uint64_t gl_special_glGetString(Thread& t) {
ARM32_FN(const GLubyte* (*)(GLenum), glGetString);
Words w{t};
auto name = static_cast<GLenum>(w.u32());
const GLubyte* text = fn ? fn(name) : nullptr;
if (!text || name != GL_EXTENSIONS) return gl_string(text);
return arena_string(gl_offered_extensions(reinterpret_cast<const char*>(text)).c_str());
}
std::uint64_t gl_special_glGetStringi(Thread& t) {
ARM32_FN(const GLubyte* (*)(GLenum, GLuint), glGetStringi);
Words w{t};
auto name = static_cast<GLenum>(w.u32());
auto index = static_cast<GLuint>(w.u32());
if (!fn) return 0;
if (name == GL_EXTENSIONS) {
const unsigned count = driver_extension_count();
if (count) index = gl_driver_index(index, count, [](unsigned i) { return driver_extension(i); });
}
return gl_string(fn(name, index));
}
std::uint64_t gl_special_glGetIntegerv(Thread& t) {
ARM32_FN(void (*)(GLenum, GLint*), glGetIntegerv);
if (!fn) return gl_missing("glGetIntegerv");
Words w{t};
auto name = static_cast<GLenum>(w.u32());
auto* value = static_cast<GLint*>(gl_ptr(w.u32()));
fn(name, value);
if (name == GL_NUM_EXTENSIONS && value) {
if (const unsigned count = driver_extension_count()) *value = static_cast<GLint>(offered_extension_count(count));
}
return 0;
}
std::uint64_t gl_special_glGetInteger64v(Thread& t) {
ARM32_FN(void (*)(GLenum, GLint64*), glGetInteger64v);
if (!fn) return gl_missing("glGetInteger64v");
Words w{t};
auto name = static_cast<GLenum>(w.u32());
auto* value = static_cast<GLint64*>(gl_ptr(w.u32()));
fn(name, value);
if (name == GL_NUM_EXTENSIONS && value) {
if (const unsigned count = driver_extension_count()) *value = offered_extension_count(count);
}
return 0;
}
namespace {
struct Block {
gaddr at;
std::uint32_t size;
};
struct Mapping {
GLenum target;
GLuint name;
void* host;
Block block;
std::uint32_t length;
GLbitfield access;
};
struct Maps {
std::vector<Mapping> active;
std::vector<Block> spare;
std::size_t spare_bytes = 0;
~Maps() {
for (const Mapping& m : active) gmem().unmap(m.block.at, m.block.size);
for (const Block& b : spare) gmem().unmap(b.at, b.size);
}
};
thread_local Maps t_maps;
constexpr std::uint32_t kBlockStep = 64 << 10;
constexpr std::size_t kSpareBytes = 8 << 20;
Block take_block(std::uint32_t length) {
auto& spare = t_maps.spare;
auto best = spare.rend();
for (auto it = spare.rbegin(); it != spare.rend(); ++it) {
if (it->size >= length && (best == spare.rend() || it->size < best->size)) best = it;
}
if (best != spare.rend()) {
Block b = *best;
t_maps.spare_bytes -= b.size;
spare.erase(std::next(best).base());
return b;
}
std::uint64_t size = (std::uint64_t{length} + kBlockStep - 1) / kBlockStep * kBlockStep;
std::int64_t at = gmem().map(0, static_cast<std::uint32_t>(size), kProtRead | kProtWrite, false, "[gl mapped buffer]");
if (at < 0) return Block{0, 0};
return Block{static_cast<gaddr>(at), static_cast<std::uint32_t>(size)};
}
void give_block(Block b) {
auto& spare = t_maps.spare;
spare.push_back(b);
t_maps.spare_bytes += b.size;
while (t_maps.spare_bytes > kSpareBytes && !spare.empty()) {
auto largest = std::max_element(spare.begin(), spare.end(), [](const Block& x, const Block& y) { return x.size < y.size; });
t_maps.spare_bytes -= largest->size;
gmem().unmap(largest->at, largest->size);
spare.erase(largest);
}
}
GLuint bound_buffer(GLenum target) {
GLenum binding = 0;
switch (target) {
case GL_ARRAY_BUFFER: binding = GL_ARRAY_BUFFER_BINDING; break;
case GL_ELEMENT_ARRAY_BUFFER: binding = GL_ELEMENT_ARRAY_BUFFER_BINDING; break;
case GL_PIXEL_PACK_BUFFER: binding = GL_PIXEL_PACK_BUFFER_BINDING; break;
case GL_PIXEL_UNPACK_BUFFER: binding = GL_PIXEL_UNPACK_BUFFER_BINDING; break;
case GL_COPY_READ_BUFFER: binding = GL_COPY_READ_BUFFER_BINDING; break;
case GL_COPY_WRITE_BUFFER: binding = GL_COPY_WRITE_BUFFER_BINDING; break;
case GL_TRANSFORM_FEEDBACK_BUFFER: binding = GL_TRANSFORM_FEEDBACK_BUFFER_BINDING; break;
case GL_UNIFORM_BUFFER: binding = GL_UNIFORM_BUFFER_BINDING; break;
case GL_ATOMIC_COUNTER_BUFFER: binding = GL_ATOMIC_COUNTER_BUFFER_BINDING; break;
case GL_DISPATCH_INDIRECT_BUFFER: binding = GL_DISPATCH_INDIRECT_BUFFER_BINDING; break;
case GL_DRAW_INDIRECT_BUFFER: binding = GL_DRAW_INDIRECT_BUFFER_BINDING; break;
case GL_SHADER_STORAGE_BUFFER: binding = GL_SHADER_STORAGE_BUFFER_BINDING; break;
default: return 0;
}
static auto get = reinterpret_cast<void (*)(GLenum, GLint*)>(gl_proc("glGetIntegerv"));
GLint v = 0;
if (get) get(binding, &v);
return static_cast<GLuint>(v);
}
std::vector<Mapping>::iterator find_mapping(GLenum target) {
auto& active = t_maps.active;
if (active.size() == 1 && active.front().target == target) return active.begin();
if (active.empty()) return active.end();
GLuint name = bound_buffer(target);
return std::find_if(active.begin(), active.end(), [name](const Mapping& m) { return m.name == name; });
}
void forget(std::vector<Mapping>::iterator it) {
give_block(it->block);
t_maps.active.erase(it);
}
bool needs_contents(GLbitfield access) {
return !(access & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT));
}
GLbitfield host_access(GLbitfield access) {
if (needs_contents(access) && !(access & (GL_MAP_READ_BIT | GL_MAP_UNSYNCHRONIZED_BIT))) access |= GL_MAP_READ_BIT;
return access;
}
std::uint64_t map_range(GLenum target, GLsizeiptr length, GLbitfield access, void* host, GLboolean (*undo)(GLenum)) {
if (!host || length <= 0) return 0;
GLuint name = bound_buffer(target);
auto& active = t_maps.active;
for (auto it = active.begin(); it != active.end();) {
if (name && it->name == name) {
give_block(it->block);
it = active.erase(it);
} else {
++it;
}
}
Block b = take_block(static_cast<std::uint32_t>(length));
if (!b.at) {
static std::atomic<bool> told{false};
if (!told.exchange(true)) log("arm32: gl: no addresses left for a mapped buffer of %lld bytes", static_cast<long long>(length));
if (undo) undo(target);
return 0;
}
if (needs_contents(access)) std::memcpy(gmem().host(b.at), host, static_cast<std::size_t>(length));
active.push_back(Mapping{target, name, host, b, static_cast<std::uint32_t>(length), access});
return b.at;
}
std::uint64_t unmap(GLenum target, GLboolean (*fn)(GLenum)) {
auto it = find_mapping(target);
if (it != t_maps.active.end()) {
if ((it->access & GL_MAP_WRITE_BIT) && !(it->access & GL_MAP_FLUSH_EXPLICIT_BIT)) {
std::memcpy(it->host, gmem().host(it->block.at), it->length);
}
forget(it);
}
return fn ? fn(target) : 0;
}
std::uint64_t flush_range(GLenum target, GLintptr offset, GLsizeiptr length, void (*fn)(GLenum, GLintptr, GLsizeiptr)) {
auto it = find_mapping(target);
if (it != t_maps.active.end() && offset >= 0 && length >= 0 && static_cast<std::uint64_t>(offset + length) <= it->length) {
std::memcpy(static_cast<std::uint8_t*>(it->host) + offset, gmem().host(it->block.at + static_cast<gaddr>(offset)),
static_cast<std::size_t>(length));
}
if (fn) fn(target, offset, length);
return 0;
}
}
std::uint64_t gl_special_glMapBufferRange(Thread& t) {
ARM32_FN(void* (*)(GLenum, GLintptr, GLsizeiptr, GLbitfield), glMapBufferRange);
static auto undo = reinterpret_cast<GLboolean (*)(GLenum)>(gl_proc("glUnmapBuffer"));
Words w{t};
auto target = static_cast<GLenum>(w.u32());
auto offset = static_cast<GLintptr>(static_cast<std::int32_t>(w.u32()));
auto length = static_cast<GLsizeiptr>(static_cast<std::int32_t>(w.u32()));
auto access = static_cast<GLbitfield>(w.u32());
if (!fn) return gl_missing("glMapBufferRange");
return map_range(target, length, access, fn(target, offset, length, host_access(access)), undo);
}
std::uint64_t gl_special_glMapBufferRangeEXT(Thread& t) {
ARM32_FN(void* (*)(GLenum, GLintptr, GLsizeiptr, GLbitfield), glMapBufferRangeEXT);
static auto undo = reinterpret_cast<GLboolean (*)(GLenum)>(gl_proc("glUnmapBufferOES"));
Words w{t};
auto target = static_cast<GLenum>(w.u32());
auto offset = static_cast<GLintptr>(static_cast<std::int32_t>(w.u32()));
auto length = static_cast<GLsizeiptr>(static_cast<std::int32_t>(w.u32()));
auto access = static_cast<GLbitfield>(w.u32());
if (!fn) return gl_missing("glMapBufferRangeEXT");
return map_range(target, length, access, fn(target, offset, length, host_access(access)), undo);
}
std::uint64_t gl_special_glMapBufferOES(Thread& t) {
ARM32_FN(void* (*)(GLenum, GLenum), glMapBufferOES);
static auto get_param = reinterpret_cast<void (*)(GLenum, GLenum, GLint*)>(gl_proc("glGetBufferParameteriv"));
static auto undo = reinterpret_cast<GLboolean (*)(GLenum)>(gl_proc("glUnmapBufferOES"));
Words w{t};
auto target = static_cast<GLenum>(w.u32());
auto access = static_cast<GLenum>(w.u32());
if (!fn || !get_param) return gl_missing("glMapBufferOES");
GLint size = 0;
get_param(target, GL_BUFFER_SIZE, &size);
return map_range(target, size, GL_MAP_WRITE_BIT, fn(target, access), undo);
}
std::uint64_t gl_special_glDeleteBuffers(Thread& t) {
ARM32_FN(void (*)(GLsizei, const GLuint*), glDeleteBuffers);
Words w{t};
auto n = static_cast<GLsizei>(w.u32());
auto* names = static_cast<const GLuint*>(gl_ptr(w.u32()));
for (GLsizei i = 0; names && i < n; ++i) {
if (!names[i]) continue;
auto& active = t_maps.active;
auto it = std::find_if(active.begin(), active.end(), [&](const Mapping& m) { return m.name == names[i]; });
if (it != active.end()) forget(it);
}
if (fn) fn(n, names);
return 0;
}
std::uint64_t gl_special_glUnmapBuffer(Thread& t) {
ARM32_FN(GLboolean (*)(GLenum), glUnmapBuffer);
Words w{t};
return unmap(static_cast<GLenum>(w.u32()), fn);
}
std::uint64_t gl_special_glUnmapBufferOES(Thread& t) {
ARM32_FN(GLboolean (*)(GLenum), glUnmapBufferOES);
Words w{t};
return unmap(static_cast<GLenum>(w.u32()), fn);
}
std::uint64_t gl_special_glFlushMappedBufferRange(Thread& t) {
ARM32_FN(void (*)(GLenum, GLintptr, GLsizeiptr), glFlushMappedBufferRange);
Words w{t};
auto target = static_cast<GLenum>(w.u32());
auto offset = static_cast<GLintptr>(static_cast<std::int32_t>(w.u32()));
auto length = static_cast<GLsizeiptr>(static_cast<std::int32_t>(w.u32()));
return flush_range(target, offset, length, fn);
}
std::uint64_t gl_special_glFlushMappedBufferRangeEXT(Thread& t) {
ARM32_FN(void (*)(GLenum, GLintptr, GLsizeiptr), glFlushMappedBufferRangeEXT);
Words w{t};
auto target = static_cast<GLenum>(w.u32());
auto offset = static_cast<GLintptr>(static_cast<std::int32_t>(w.u32()));
auto length = static_cast<GLsizeiptr>(static_cast<std::int32_t>(w.u32()));
return flush_range(target, offset, length, fn);
}
namespace {
void put_pointer(gaddr out, void* host) {
if (!out) return;
gaddr g = guest_addr(host);
*gmem().ptr<std::uint32_t>(out) = g ? g : static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(host));
}
}
std::uint64_t gl_special_glGetBufferPointerv(Thread& t) {
Words w{t};
auto target = static_cast<GLenum>(w.u32());
w.u32();
gaddr out = w.u32();
auto it = find_mapping(target);
if (out) *gmem().ptr<std::uint32_t>(out) = it == t_maps.active.end() ? 0 : it->block.at;
return 0;
}
std::uint64_t gl_special_glGetBufferPointervOES(Thread& t) { return gl_special_glGetBufferPointerv(t); }
std::uint64_t gl_special_glExtGetBufferPointervQCOM(Thread& t) {
Words w{t};
auto it = find_mapping(static_cast<GLenum>(w.u32()));
gaddr out = w.u32();
if (out) *gmem().ptr<std::uint32_t>(out) = it == t_maps.active.end() ? 0 : it->block.at;
return 0;
}
std::uint64_t gl_special_glGetPointerv(Thread& t) {
ARM32_FN(void (*)(GLenum, void**), glGetPointerv);
Words w{t};
auto pname = static_cast<GLenum>(w.u32());
gaddr out = w.u32();
void* p = nullptr;
if (fn && pname != GL_DEBUG_CALLBACK_FUNCTION && pname != GL_DEBUG_CALLBACK_USER_PARAM) fn(pname, &p);
put_pointer(out, p);
return 0;
}
std::uint64_t gl_special_glGetPointervKHR(Thread& t) { return gl_special_glGetPointerv(t); }
std::uint64_t gl_special_glGetVertexAttribPointerv(Thread& t) {
ARM32_FN(void (*)(GLuint, GLenum, void**), glGetVertexAttribPointerv);
Words w{t};
auto index = static_cast<GLuint>(w.u32());
auto pname = static_cast<GLenum>(w.u32());
gaddr out = w.u32();
void* p = nullptr;
if (fn) fn(index, pname, &p);
put_pointer(out, p);
return 0;
}
namespace {
template <class T>
std::vector<const T*> pointer_array(gaddr array, GLsizei count) {
std::vector<const T*> v(static_cast<std::size_t>(count > 0 ? count : 0));
for (std::size_t i = 0; i < v.size(); ++i) {
v[i] = static_cast<const T*>(gl_ptr(*gmem().ptr<std::uint32_t>(array + static_cast<gaddr>(i * 4))));
}
return v;
}
std::vector<const GLchar*> string_array(gaddr array, GLsizei count) { return pointer_array<GLchar>(array, count); }
}
std::uint64_t gl_special_glMultiDrawElementsEXT(Thread& t) {
ARM32_FN(void (*)(GLenum, const GLsizei*, GLenum, const void* const*, GLsizei), glMultiDrawElementsEXT);
if (!fn) return gl_missing("glMultiDrawElementsEXT");
Words w{t};
auto mode = static_cast<GLenum>(w.u32());
auto counts = static_cast<const GLsizei*>(gl_ptr(w.u32()));
auto type = static_cast<GLenum>(w.u32());
gaddr indices = w.u32();
auto draws = static_cast<GLsizei>(w.u32());
fn(mode, counts, type, pointer_array<void>(indices, draws).data(), draws);
return 0;
}
std::uint64_t gl_special_glMultiDrawElementsBaseVertexEXT(Thread& t) {
ARM32_FN(void (*)(GLenum, const GLsizei*, GLenum, const void* const*, GLsizei, const GLint*), glMultiDrawElementsBaseVertexEXT);
if (!fn) return gl_missing("glMultiDrawElementsBaseVertexEXT");
Words w{t};
auto mode = static_cast<GLenum>(w.u32());
auto counts = static_cast<const GLsizei*>(gl_ptr(w.u32()));
auto type = static_cast<GLenum>(w.u32());
gaddr indices = w.u32();
auto draws = static_cast<GLsizei>(w.u32());
auto bases = static_cast<const GLint*>(gl_ptr(w.u32()));
fn(mode, counts, type, pointer_array<void>(indices, draws).data(), draws, bases);
return 0;
}
std::uint64_t gl_special_glShaderSource(Thread& t) {
ARM32_FN(void (*)(GLuint, GLsizei, const GLchar* const*, const GLint*), glShaderSource);
Words w{t};
auto shader = static_cast<GLuint>(w.u32());
auto count = static_cast<GLsizei>(w.u32());
auto strings = string_array(w.u32(), count);
auto lengths = static_cast<const GLint*>(gl_ptr(w.u32()));
if (!fn) return 0;
fn(shader, count, strings.data(), lengths);
return 0;
}
std::uint64_t gl_special_glTransformFeedbackVaryings(Thread& t) {
ARM32_FN(void (*)(GLuint, GLsizei, const GLchar* const*, GLenum), glTransformFeedbackVaryings);
Words w{t};
auto program = static_cast<GLuint>(w.u32());
auto count = static_cast<GLsizei>(w.u32());
auto names = string_array(w.u32(), count);
auto mode = static_cast<GLenum>(w.u32());
if (fn) fn(program, count, names.data(), mode);
return 0;
}
std::uint64_t gl_special_glGetUniformIndices(Thread& t) {
ARM32_FN(void (*)(GLuint, GLsizei, const GLchar* const*, GLuint*), glGetUniformIndices);
Words w{t};
auto program = static_cast<GLuint>(w.u32());
auto count = static_cast<GLsizei>(w.u32());
auto names = string_array(w.u32(), count);
auto indices = static_cast<GLuint*>(gl_ptr(w.u32()));
if (fn) fn(program, count, names.data(), indices);
return 0;
}
std::uint64_t gl_special_glCreateShaderProgramv(Thread& t) {
ARM32_FN(GLuint (*)(GLenum, GLsizei, const GLchar* const*), glCreateShaderProgramv);
Words w{t};
auto type = static_cast<GLenum>(w.u32());
auto count = static_cast<GLsizei>(w.u32());
auto strings = string_array(w.u32(), count);
return fn ? fn(type, count, strings.data()) : gl_missing("glCreateShaderProgramv");
}
std::uint64_t gl_special_glCreateShaderProgramvEXT(Thread& t) {
ARM32_FN(GLuint (*)(GLenum, GLsizei, const GLchar**), glCreateShaderProgramvEXT);
Words w{t};
auto type = static_cast<GLenum>(w.u32());
auto count = static_cast<GLsizei>(w.u32());
auto strings = string_array(w.u32(), count);
return fn ? fn(type, count, const_cast<const GLchar**>(strings.data())) : gl_missing("glCreateShaderProgramvEXT");
}
std::uint64_t gl_special_glFenceSync(Thread& t) {
ARM32_FN(GLsync (*)(GLenum, GLbitfield), glFenceSync);
Words w{t};
auto condition = static_cast<GLenum>(w.u32());
auto flags = static_cast<GLbitfield>(w.u32());
return fn ? handles().put(HandleKind::kGlSync, fn(condition, flags)) : gl_missing("glFenceSync");
}
std::uint64_t gl_special_glFenceSyncAPPLE(Thread& t) { return gl_special_glFenceSync(t); }
std::uint64_t gl_special_glDeleteSync(Thread& t) {
ARM32_FN(void (*)(GLsync), glDeleteSync);
Words w{t};
std::uint32_t h = w.u32();
void* sync = handles().part(HandleKind::kGlSync, h);
if (fn && sync) fn(static_cast<GLsync>(sync));
handles().drop(HandleKind::kGlSync, h);
return 0;
}
std::uint64_t gl_special_glDeleteSyncAPPLE(Thread& t) { return gl_special_glDeleteSync(t); }
std::uint64_t gl_special_glIsSync(Thread& t) {
ARM32_FN(GLboolean (*)(GLsync), glIsSync);
Words w{t};
std::uint32_t h = w.u32();
void* sync = handles().get(HandleKind::kGlSync, h);
return fn && sync ? fn(static_cast<GLsync>(sync)) : 0;
}
std::uint64_t gl_special_glIsSyncAPPLE(Thread& t) { return gl_special_glIsSync(t); }
std::uint64_t gl_special_glClientWaitSync(Thread& t) {
ARM32_FN(GLenum (*)(GLsync, GLbitfield, GLuint64), glClientWaitSync);
Words w{t};
auto sync = static_cast<GLsync>(handles().get(HandleKind::kGlSync, w.u32()));
auto flags = static_cast<GLbitfield>(w.u32());
auto timeout = static_cast<GLuint64>(w.u64());
return fn ? fn(sync, flags, timeout) : gl_missing("glClientWaitSync");
}
std::uint64_t gl_special_glClientWaitSyncAPPLE(Thread& t) { return gl_special_glClientWaitSync(t); }
std::uint64_t gl_special_glWaitSync(Thread& t) {
ARM32_FN(void (*)(GLsync, GLbitfield, GLuint64), glWaitSync);
Words w{t};
auto sync = static_cast<GLsync>(handles().get(HandleKind::kGlSync, w.u32()));
auto flags = static_cast<GLbitfield>(w.u32());
auto timeout = static_cast<GLuint64>(w.u64());
if (fn) fn(sync, flags, timeout);
return 0;
}
std::uint64_t gl_special_glWaitSyncAPPLE(Thread& t) { return gl_special_glWaitSync(t); }
std::uint64_t gl_special_glGetSynciv(Thread& t) {
ARM32_FN(void (*)(GLsync, GLenum, GLsizei, GLsizei*, GLint*), glGetSynciv);
Words w{t};
auto sync = static_cast<GLsync>(handles().get(HandleKind::kGlSync, w.u32()));
auto pname = static_cast<GLenum>(w.u32());
auto size = static_cast<GLsizei>(w.u32());
auto length = static_cast<GLsizei*>(gl_ptr(w.u32()));
auto values = static_cast<GLint*>(gl_ptr(w.u32()));
if (fn) fn(sync, pname, size, length, values);
return 0;
}
std::uint64_t gl_special_glGetSyncivAPPLE(Thread& t) { return gl_special_glGetSynciv(t); }
std::uint64_t gl_special_glDebugMessageCallback(Thread& t) {
ARM32_FN(void (*)(GLDEBUGPROC, const void*), glDebugMessageCallback);
(void)t;
if (fn) fn(nullptr, nullptr);
return 0;
}
std::uint64_t gl_special_glDebugMessageCallbackKHR(Thread& t) {
ARM32_FN(void (*)(GLDEBUGPROCKHR, const void*), glDebugMessageCallbackKHR);
(void)t;
if (fn) fn(nullptr, nullptr);
return 0;
}
std::uint64_t gl_special_glEGLImageTargetTexture2DOES(Thread& t) {
ARM32_FN(void (*)(GLenum, GLeglImageOES), glEGLImageTargetTexture2DOES);
Words w{t};
auto target = static_cast<GLenum>(w.u32());
void* image = handles().get(HandleKind::kEglImage, w.u32());
if (fn) fn(target, image);
return 0;
}
std::uint64_t gl_special_glEGLImageTargetRenderbufferStorageOES(Thread& t) {
ARM32_FN(void (*)(GLenum, GLeglImageOES), glEGLImageTargetRenderbufferStorageOES);
Words w{t};
auto target = static_cast<GLenum>(w.u32());
void* image = handles().get(HandleKind::kEglImage, w.u32());
if (fn) fn(target, image);
return 0;
}
}
