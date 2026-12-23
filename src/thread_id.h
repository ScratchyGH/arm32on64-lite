#pragma once
#include <atomic>
namespace arm32 {
constexpr int kMostThreadId = 0xffff;
inline bool first_too_large(int tid, std::atomic<bool>& told) { return tid > kMostThreadId && !told.exchange(true); }
}
