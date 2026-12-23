#pragma once
#include <atomic>
#include <cstdint>
namespace arm32 {
inline std::atomic<std::uint64_t> g_own_fds[16];
inline void own_fd(int fd, bool own) {
if (fd < 0 || fd >= 1024) return;
const std::uint64_t bit = std::uint64_t{1} << (fd % 64);
if (own) g_own_fds[fd / 64].fetch_or(bit);
else g_own_fds[fd / 64].fetch_and(~bit);
}
inline bool is_own_fd(int fd) { return fd >= 0 && fd < 1024 && ((g_own_fds[fd / 64].load() >> (fd % 64)) & 1) != 0; }
}
