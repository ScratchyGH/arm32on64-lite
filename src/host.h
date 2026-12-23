#pragma once
#include <atomic>
#include <cstdint>
#include <string>
namespace arm32 {
extern bool g_stats;
[[noreturn]] void exit_now(int code);
#ifdef __ANDROID__
inline constexpr const char* kHostEgl = "libEGL.so";
inline constexpr const char* kHostGles = "libGLESv3.so";
inline constexpr const char* kHostGles1 = "libGLESv1_CM.so";
#else
inline constexpr const char* kHostEgl = "libEGL.so.1";
inline constexpr const char* kHostGles = "libGLESv2.so.2";
inline constexpr const char* kHostGles1 = "libGLESv1_CM.so.1";
#endif
extern std::atomic<std::uint64_t> g_frames;
void note_frame();
extern thread_local std::int64_t t_guest_sleep_ns;
void* gl_proc(const char* name);
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
}
