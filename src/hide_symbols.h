#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
namespace arm32 {
using ImageReadable = std::function<bool(std::uint64_t offset, std::uint64_t length)>;
int hide_symbols(std::uint8_t* image, const ImageReadable& readable, const std::set<std::string>& names);
std::int64_t symbol_place(const std::uint8_t* image, const ImageReadable& readable, const std::string& name);
std::int64_t linker_symbol_entry(const std::uint8_t* image, std::size_t size, std::uint32_t value);
}
