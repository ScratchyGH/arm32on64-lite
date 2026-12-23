#pragma once
#include <array>
#include <cstdint>
#include <cstring>
namespace arm32 {
constexpr std::array<std::uint32_t, 5> trap_code(std::uint32_t number) {
const auto half = [](std::uint32_t v) { return (v & 0xf000) << 4 | (v & 0xfff); };
return {
0xe92d4080,
0xe3007000 | half(number & 0xffff),
0xe3407000 | half(number >> 16),
0xef000000,
0xe8bd8080,
};
}
constexpr std::uint32_t kTrapSize = sizeof(trap_code(0));
inline void write_trap(std::uint8_t* at, std::uint32_t number) {
const auto code = trap_code(number);
std::memcpy(at, code.data(), sizeof code);
}
}
