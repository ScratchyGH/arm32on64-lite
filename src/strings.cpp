#include <algorithm>
#include <cstring>
#include "thread.h"
namespace arm32 {
namespace {
using Bytes = std::uint8_t*;
using Registers = std::array<std::uint32_t, 16>;
constexpr std::uint32_t kMost = 8u << 20;
enum class Files { kNone, kLeft, kTried };
template <Files kFiles>
Bytes entry_of(Memory& mem, std::uint32_t page) {
const Bytes entry = (*mem.page_table())[page];
if (kFiles != Files::kNone && entry && mem.can_vanish(page << kPageShift)) {
if (kFiles == Files::kLeft) return nullptr;
(void)*static_cast<const volatile std::uint8_t*>(entry + (page << kPageShift));
}
return entry;
}
template <Files kFiles>
Bytes in_page(Memory& mem, gaddr at, std::uint32_t& length) {
const Bytes base = entry_of<kFiles>(mem, at >> kPageShift);
if (!base) return nullptr;
length = std::min<std::uint32_t>(length, kPageSize - at % kPageSize);
return base + at;
}
template <Files kFiles>
Bytes whole(Memory& mem, gaddr at, std::uint32_t length) {
if (!length) return nullptr;
const std::uint64_t last = std::uint64_t{at} + length - 1;
if (last >> 32) return nullptr;
const std::uint32_t first = at >> kPageShift, end = static_cast<std::uint32_t>(last >> kPageShift);
const Bytes base = entry_of<kFiles>(mem, first);
if (!base) return nullptr;
for (std::uint32_t page = first + 1; page <= end; ++page) {
if (entry_of<kFiles>(mem, page) != base) return nullptr;
}
return base + at;
}
template <Files kFiles>
bool there(Memory& mem, gaddr at, std::uint32_t length) {
if (!length) return true;
const std::uint64_t last = std::uint64_t{at} + length - 1;
if (last >> 32) return false;
for (std::uint32_t page = at >> kPageShift; page <= last >> kPageShift; ++page) {
if (!entry_of<kFiles>(mem, page)) return false;
}
return true;
}
[[gnu::always_inline]] inline std::uint32_t first_difference(const std::uint8_t* a, const std::uint8_t* b, std::uint32_t n, bool ends) {
std::uint32_t i = 0;
const auto words = [&](std::uint32_t end) {
for (; i + 8 <= end; i += 8) {
std::uint64_t x, y;
std::memcpy(&x, a + i, sizeof x);
std::memcpy(&y, b + i, sizeof y);
std::uint64_t found = x ^ y;
if (ends) found |= (x - 0x0101010101010101u) & ~x & 0x8080808080808080u;
if (found) {
i += static_cast<std::uint32_t>(__builtin_ctzll(found)) / 8;
return true;
}
}
return false;
};
if (words(std::min<std::uint32_t>(n, 64))) return i;
constexpr std::uint32_t kStep = 256;
while (n - i >= kStep && !std::memcmp(a + i, b + i, kStep) && !(ends && std::memchr(a + i, 0, kStep))) i += kStep;
if (words(n)) return i;
while (i < n && a[i] == b[i] && !(ends && !a[i])) ++i;
return i;
}
template <Files kFiles>
bool compare(Memory& mem, Registers& r, std::uint32_t n, bool ends) {
gaddr a = r[0], b = r[1];
while (n) {
std::uint32_t here = n;
const Bytes at_a = in_page<kFiles>(mem, a, here);
const Bytes at_b = in_page<kFiles>(mem, b, here);
if (!at_a || !at_b) return false;
const std::uint32_t i = first_difference(at_a, at_b, here, ends);
if (i < here) {
r[0] = static_cast<std::uint32_t>(at_a[i] - at_b[i]);
return true;
}
a += here, b += here, n -= here;
}
r[0] = 0;
return true;
}
template <Files kFiles>
bool length_of(Memory& mem, gaddr at, std::uint32_t& length) {
for (gaddr from = at;;) {
std::uint32_t here = kPageSize;
const Bytes bytes = in_page<kFiles>(mem, from, here);
if (!bytes) return false;
if (const void* end = std::memchr(bytes, 0, here)) {
length = from - at + static_cast<std::uint32_t>(static_cast<const std::uint8_t*>(end) - bytes);
return true;
}
from += here;
}
}
template <Files kFiles>
bool copy(Memory& mem, gaddr to, gaddr from, std::uint32_t n) {
if (n > kMost) return false;
const Bytes out = whole<kFiles>(mem, to, n), in = whole<kFiles>(mem, from, n);
if (!out || !in || (out < in + n && in < out + n)) return false;
std::memcpy(out, in, n);
return true;
}
template <Files kFiles>
bool do_memcpy(Memory& mem, Registers& r) { return copy<kFiles>(mem, r[0], r[1], r[2]); }
template <Files kFiles>
bool do_memmove(Memory& mem, Registers& r) {
if (r[2] > kMost) return false;
const Bytes out = whole<kFiles>(mem, r[0], r[2]), in = whole<kFiles>(mem, r[1], r[2]);
if (!out || !in) return false;
std::memmove(out, in, r[2]);
return true;
}
template <Files kFiles>
bool do_memset(Memory& mem, Registers& r) {
if (r[2] > kMost) return false;
const Bytes out = whole<kFiles>(mem, r[0], r[2]);
if (!out) return false;
std::memset(out, static_cast<int>(r[1] & 0xff), r[2]);
return true;
}
template <Files kFiles>
bool do_memchr(Memory& mem, Registers& r) {
gaddr at = r[0];
for (std::uint32_t n = r[2]; n;) {
std::uint32_t here = n;
const Bytes bytes = in_page<kFiles>(mem, at, here);
if (!bytes) return false;
if (const void* found = std::memchr(bytes, static_cast<int>(r[1] & 0xff), here)) {
r[0] = at + static_cast<std::uint32_t>(static_cast<const std::uint8_t*>(found) - bytes);
return true;
}
at += here, n -= here;
}
r[0] = 0;
return true;
}
template <Files kFiles>
bool do_memcmp(Memory& mem, Registers& r) {
return there<kFiles>(mem, r[0], r[2]) && there<kFiles>(mem, r[1], r[2]) && compare<kFiles>(mem, r, r[2], false);
}
template <Files kFiles>
bool do_strlen(Memory& mem, Registers& r) { return length_of<kFiles>(mem, r[0], r[0]); }
template <Files kFiles>
bool do_strcmp(Memory& mem, Registers& r) { return compare<kFiles>(mem, r, ~0u, true); }
template <Files kFiles>
bool do_strncmp(Memory& mem, Registers& r) { return compare<kFiles>(mem, r, r[2], true); }
template <Files kFiles>
bool do_strcpy(Memory& mem, Registers& r) {
std::uint32_t length;
return length_of<kFiles>(mem, r[1], length) && copy<kFiles>(mem, r[0], r[1], length + 1);
}
template <Files kFiles>
bool do_strchr(Memory& mem, Registers& r) {
for (gaddr at = r[0];;) {
std::uint32_t here = 256;
const Bytes bytes = in_page<kFiles>(mem, at, here);
if (!bytes) return false;
const auto* end = static_cast<const std::uint8_t*>(std::memchr(bytes, 0, here));
const std::uint32_t n = end ? static_cast<std::uint32_t>(end - bytes) + 1 : here;
if (const void* found = std::memchr(bytes, static_cast<int>(r[1] & 0xff), n)) {
r[0] = at + static_cast<std::uint32_t>(static_cast<const std::uint8_t*>(found) - bytes);
return true;
}
if (end) {
r[0] = 0;
return true;
}
at += here;
}
}
using Function = bool(Memory&, Registers&);
template <Function* kLeft, Function* kTried>
bool left_or_tried(Memory& mem, Registers& r) {
if (kLeft(mem, r)) return true;
bool done = false;
return !bus_error([&] { done = kTried(mem, r); }) && done;
}
#define BOTH(name) {name<Files::kNone>, left_or_tried<name<Files::kLeft>, name<Files::kTried>>}
constexpr Function* kFunctions[][2] = {BOTH(do_memcpy), BOTH(do_memmove), BOTH(do_memset), BOTH(do_memchr),  BOTH(do_memcmp),
BOTH(do_strlen), BOTH(do_strcmp),  BOTH(do_strncmp), BOTH(do_strcpy), BOTH(do_strchr)};
#undef BOTH
}
bool string_function(Thread& t, std::uint32_t number) {
constexpr std::uint32_t kFirst = 0xa0;
if (number < kFirst || number - kFirst >= std::size(kFunctions)) return false;
auto& r = t.jit().Regs();
std::uint32_t next;
std::memcpy(&next, t.proc.mem.host(r[15]), sizeof next);
if (next != 0xe35c0000u && next != 0x0f00f1bcu) return false;
r[12] = kFunctions[number - kFirst][t.proc.mem.some_can_vanish()](t.proc.mem, r);
return true;
}
}
