#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>
namespace arm32 {
template <class T>
class GrowingTable {
public:
GrowingTable() = default;
GrowingTable(const GrowingTable&) = delete;
GrowingTable& operator=(const GrowingTable&) = delete;
~GrowingTable() {
for (auto& block : blocks_) delete[] block.load(std::memory_order_relaxed);
}
const T* at(std::uint32_t number) const {
if (number == 0 || number > count_.load(std::memory_order_acquire)) return nullptr;
const auto [block, place] = where(number - 1);
return blocks_[block].load(std::memory_order_relaxed) + place;
}
std::uint32_t add(T value) {
const std::uint32_t before = count_.load(std::memory_order_relaxed);
const auto [block, place] = where(before);
T* entries = blocks_[block].load(std::memory_order_relaxed);
if (!entries) {
entries = new T[kFirst << block];
blocks_[block].store(entries, std::memory_order_relaxed);
}
entries[place] = std::move(value);
count_.store(before + 1, std::memory_order_release);
return before + 1;
}
private:
static constexpr std::size_t kFirst = 64;
static constexpr std::size_t kBlocks = 23;
struct Place {
std::size_t block, place;
};
static Place where(std::uint32_t index) {
const std::uint64_t shifted = std::uint64_t{index} + kFirst;
const auto block = static_cast<std::size_t>(63 - __builtin_clzll(shifted / kFirst));
return {block, shifted - (kFirst << block)};
}
std::array<std::atomic<T*>, kBlocks> blocks_{};
std::atomic<std::uint32_t> count_{0};
};
}
