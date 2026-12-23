#pragma once
#include "host.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
namespace arm32 {
using gaddr = std::uint32_t;
constexpr std::uint32_t kPageSize = 4096;
constexpr std::uint32_t kPageShift = 12;
constexpr std::size_t kPageCount = std::size_t{1} << (32 - kPageShift);
constexpr std::uint64_t page_down(std::uint64_t v) { return v & ~std::uint64_t{kPageSize - 1}; }
constexpr std::uint64_t page_up(std::uint64_t v) { return (v + kPageSize - 1) & ~std::uint64_t{kPageSize - 1}; }
enum : int { kProtRead = 1, kProtWrite = 2, kProtExec = 4 };
constexpr gaddr kLowestGuestPointer = 0x08000000;
const void* bus_error(void (*access)(void*), void* data);
template <class F>
const void* bus_error(F access) {
return bus_error([](void* f) { (*static_cast<F*>(f))(); }, &access);
}
void take_bus_errors();
struct Vma {
gaddr end = 0;
int prot = 0;
std::string name;
std::uint64_t offset = 0;
bool file = false;
std::uint32_t padding = 0;
bool lent = false;
};
class Memory {
public:
bool init(std::size_t host_page = 0);
std::uint8_t* host(gaddr g) const {
std::uint8_t* at = (*page_table_)[g >> kPageShift];
return (at ? at : base_) + g;
}
template <class T>
T* ptr(gaddr g) const { return reinterpret_cast<T*>(host(g)); }
std::uint8_t* base() const { return base_; }
std::size_t host_page() const { return host_page_; }
std::int64_t map(gaddr hint, std::uint32_t length, int prot, bool fixed, const std::string& name,
std::uint64_t offset = 0);
std::int64_t map_at(gaddr hint, std::uint64_t lead, std::uint32_t length, int prot, const std::string& name);
std::int64_t map_private(gaddr hint, std::uint32_t length, int prot, bool fixed, const std::string& name, std::uint64_t offset, int fd);
std::int64_t map_shared(gaddr hint, std::uint32_t length, int prot, bool fixed, const std::string& name, std::uint64_t offset, int fd);
std::int64_t lend(void* at, std::uint64_t size, const std::string& name);
gaddr guest(const void* host) const;
int sync(gaddr addr, std::uint32_t length, int flags) const;
int unmap(gaddr addr, std::uint32_t length);
int protect(gaddr addr, std::uint32_t length, int prot);
std::int64_t remap(gaddr old_addr, std::uint32_t old_len, std::uint32_t new_len, bool may_move);
bool readable(gaddr addr, std::uint32_t length) const;
bool from_file(gaddr addr, std::uint32_t length) const {
return from_file_[addr / host_page_] != kNoFile || from_file_[(addr + length - 1) / host_page_] != kNoFile;
}
bool can_vanish(gaddr addr) const { return from_file_[addr >> host_shift_] & kCanVanish; }
bool some_can_vanish() const { return some_can_vanish_; }
bool mapped(gaddr addr, std::uint32_t length) const;
bool any_mapped(gaddr addr, std::uint32_t length) const;
int discard(gaddr addr, std::uint32_t length);
bool host_guards = false;
std::string maps_text() const;
std::uint64_t mapped_bytes() const;
std::uint64_t held_bytes() const;
std::string code_location(gaddr addr) const;
bool constant_code(gaddr addr, std::uint32_t length) const;
using PageTable = std::array<std::uint8_t*, kPageCount>;
PageTable* page_table() { return page_table_; }
gaddr brk_start = 0;
gaddr brk_end = 0;
void (*on_code_change)(gaddr, std::uint32_t) = nullptr;
private:
std::int64_t find_free(gaddr hint, std::uint32_t length) const;
std::int64_t find_free_at(gaddr hint, std::uint64_t length, std::uint64_t lead) const;
void commit(gaddr start, gaddr end);
void release(gaddr start, gaddr end);
void set_access(gaddr start, gaddr end, bool accessible);
void sync_host_access(gaddr start, gaddr end);
void set_host(std::size_t first, std::size_t last, int prot, std::uint8_t state);
bool host_page_in_use(std::size_t hp) const;
bool put_file(std::size_t first, std::size_t last, std::uint64_t offset, int fd);
void renew(std::size_t first, std::size_t last, int prot);
std::int64_t place_file(void* pages, int fd, int access, gaddr hint, std::uint64_t asked, std::uint64_t whole, int prot, bool fixed,
const std::string& name, std::uint64_t offset, std::uint64_t lead);
bool detach(std::size_t hp);
void drop_lost(std::size_t hp);
std::uint64_t with_padding(std::uint64_t end) const;
gaddr with_head(gaddr start) const;
void insert(gaddr start, Vma vma);
void erase(gaddr start, gaddr end);
std::uint8_t* base_ = nullptr;
std::size_t host_page_ = 4096;
int host_shift_ = kPageShift;
std::map<gaddr, Vma> vmas_;
PageTable* page_table_ = nullptr;
enum : std::uint8_t { kHostReleased = 0, kHostOpen = 1, kHostClosed = 2 };
std::uint8_t* committed_ = nullptr;
enum : std::uint8_t { kNoFile = 0, kSharedFile = 1, kPrivateFile = 2, kCanVanish = 4 };
std::uint8_t* from_file_ = nullptr;
bool some_can_vanish_ = false;
void mark_file(std::size_t first, std::size_t last, std::uint8_t kind, int fd);
mutable std::recursive_mutex lock_;
};
class Thread;
struct CloneState {
std::array<std::uint32_t, 16> regs{};
std::array<std::uint32_t, 64> ext{};
std::uint32_t cpsr = 0, fpscr = 0, tls = 0;
std::uint64_t sigmask = 0;
std::uint32_t flags = 0;
gaddr ptid = 0, ctid = 0;
};
struct SigInfo {
int code = 0;
std::array<std::uint32_t, 3> words{};
std::uint32_t fault_status = 0;
};
struct Process {
Memory mem;
std::string sysroot;
std::string exe_path;
std::vector<std::uint32_t> auxv;
std::vector<std::string> argv;
std::vector<std::string> envp;
std::atomic<bool> exiting{false};
bool fast_fp = false;
bool fp_flags = false;
bool fast_neon = false;
bool fast_atomics = false;
bool fastmem = false;
int max_cpus = 0;
std::size_t max_threads = 1024;
std::size_t code_cache = 64 * 1024 * 1024;
std::atomic<int> exit_code{0};
struct SigAction {
std::uint32_t handler = 0;
std::uint32_t flags = 0;
std::uint32_t restorer = 0;
std::uint64_t mask = 0;
};
std::array<SigAction, 65> sigactions{};
std::array<SigInfo, 65> timer_signals{};
std::mutex sig_lock;
int (*clone_hook)(Process&, const CloneState&) = nullptr;
bool (*make_room)() = nullptr;
std::map<int, Thread*> threads;
std::mutex threads_lock;
std::atomic<int> guest_pid{0};
std::string host_path(const std::string& guest_path) const;
std::function<std::string(const std::string&)> path_hook;
std::function<std::string(const std::string&)> name_hook;
std::string host_contents(const std::string& guest_path, bool follow = true) const;
std::function<std::string(const std::string&, bool follow)> content_hook;
std::string guest_name(const std::string& host) const { return name_hook ? name_hook(host) : host; }
int send_signal(int tid, int sig, const SigInfo* timer = nullptr);
void drop_timer_signal(int tid, int sig);
};
struct GuestSigevent {
std::uint32_t value;
std::int32_t signal;
std::int32_t notify;
std::int32_t tid;
};
int guest_timer_create(Process& p, int clock, const GuestSigevent* event, int& id);
int guest_timer_set(int id, int flags, const itimerspec& now, itimerspec& before);
int guest_timer_get(int id, itimerspec& now);
int guest_timer_overrun(int id);
int guest_timer_delete(Process& p, int id);
int guest_interval_timer(Process& p, const itimerspec* now, itimerspec& before);
struct EntryState {
gaddr pc = 0;
gaddr sp = 0;
bool thumb = false;
};
bool load_program(Process& proc, EntryState& entry, std::string& error);
constexpr std::uint32_t kMediaLoaded = 0x00204000;
std::uint32_t do_syscall(Thread& t, std::uint32_t number);
constexpr int kInterruptSignal = 23;
void install_interrupt_handler();
extern bool g_trace;
void note_audio(std::chrono::steady_clock::time_point start);
void note_syscall(std::uint32_t number);
void note_signal(int sig);
void dump_threads(Process& proc);
void start_diagnostics(Process& proc);
}
