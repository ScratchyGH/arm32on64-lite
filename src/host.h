#pragma once
#include <atomic>
#include <cstdint>
#include <string>
namespace arm32 {
[[noreturn]] void exit_now(int code);
inline constexpr const char* kHostEgl = "libEGL.so";
inline constexpr const char* kHostGles = "libGLESv3.so";
inline constexpr const char* kHostGles1 = "libGLESv1_CM.so";
extern std::atomic<std::uint64_t> g_frames;
void note_frame();
extern thread_local std::int64_t t_guest_sleep_ns;
void* gl_proc(const char* name);
void log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
}
