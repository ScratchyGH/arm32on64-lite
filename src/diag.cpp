#include "guest.h"
#include "thread.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <thread>
#include <unistd.h>
#include <vector>
namespace arm32 {
std::atomic<std::uint64_t> g_frames{0};
void note_frame(){++g_frames;}
namespace {
std::string proc_read(const std::string& path) {
int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
if (fd < 0) return {};
char buf[1024];
ssize_t n = read(fd, buf, sizeof buf - 1);
close(fd);
return n > 0 ? std::string(buf, static_cast<std::size_t>(n)) : std::string();
}
std::string thread_name(int tid) {
std::string name = proc_read("/proc/self/task/" + std::to_string(tid) + "/comm");
return name.substr(0, name.find('\n'));
}
std::size_t copy_for_report(const Process& p, gaddr at, void* to, std::size_t size) {
std::size_t done = 0;
while (done < size) {
const gaddr from = at + static_cast<gaddr>(done);
const std::size_t n = std::min<std::size_t>(size - done, 4096 - (from & 4095));
if (!p.mem.readable(from, static_cast<std::uint32_t>(n))) break;
iovec here{static_cast<char*>(to) + done, n}, there{p.mem.host(from), n};
if (syscall(__NR_process_vm_readv, getpid(), &here, 1UL, &there, 1UL, 0UL) != static_cast<long>(n)) break;
done += n;
}
return done;
}
void dump_thread(Process& p, Thread& t) {
std::uint32_t what = t.busy.load(std::memory_order_relaxed);
const auto& a = t.busy_args;
const auto& r = t.regs();
char doing[96];
if (what & Thread::kBusySyscall)
std::snprintf(doing, sizeof doing, "syscall %u(%#x, %#x, %#x, %#x, %#x, %#x)", what & ~Thread::kBusySyscall, a[0], a[1], a[2], a[3], a[4], a[5]);
else if (what & Thread::kBusyHost)
std::snprintf(doing, sizeof doing, "host function %#x(%#x, %#x, %#x, %#x)", what & ~Thread::kBusyHost, a[0], a[1], a[2], a[3]);
else
std::snprintf(doing, sizeof doing, "guest code");
log("hang: %d %s: %s", t.tid, thread_name(t.tid).c_str(), doing);
log("hang:   pc %#x %s, lr %#x %s, sp %#x", r[15], p.mem.code_location(r[15]).c_str(), r[14],
p.mem.code_location(r[14]).c_str(), r[13]);
std::string found;
int count = 0;
std::array<std::uint32_t, 2048> above;
const std::size_t words = copy_for_report(p, r[13] & ~3u, above.data(), sizeof above) / 4;
for (std::size_t i = 0; count < 24 && i < words; ++i) {
std::string where = p.mem.code_location(above[i]);
if (where.empty()) continue;
found += " " + where;
++count;
}
log("hang:   stack:%s", found.c_str());
}
}
void dump_threads(Process& p) {
std::lock_guard<std::mutex> g(p.threads_lock);
log("hang: %zu guest threads, %llu frames presented", p.threads.size(),
static_cast<unsigned long long>(g_frames.load()));
for (auto& [tid, t] : p.threads) dump_thread(p, *t);
}
namespace {
void hang_watch(Process& p) {
std::uint64_t last = g_frames.load();
int still = 0;
bool dumped = false;
for (;;) {
std::this_thread::sleep_for(std::chrono::seconds(2));
std::uint64_t now = g_frames.load();
if (now != last) {
last = now;
still = 0;
dumped = false;
continue;
}
if (dumped || ++still < (now == 0 ? 15 : 4)) continue;
dump_threads(p);
dumped = true;
}
}
}
void start_diagnostics(Process& p) {
const auto start = [&p](const char* what, void (*watch)(Process&)) {
try {
std::thread(watch, std::ref(p)).detach();
} catch (const std::system_error& e) {
log("arm32: no thread for the %s: %s", what, e.what());
}
};
if (g_trace) start("hang watch", hang_watch);
}
}
