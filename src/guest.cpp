#include "guest.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <sched.h>
#include <unistd.h>
#include <unordered_map>
namespace arm32 {
namespace {
thread_local Thread* t_guest_thread = nullptr;
thread_local std::chrono::steady_clock::time_point t_adopt_retry{};
struct Retirement {
Thread* thread = nullptr;
~Retirement() {
if (thread && gettid() != getpid()) Guest::get().retire(thread);
}
};
thread_local Retirement t_retirement;
void retire_with_host_thread(Thread* t) { t_retirement.thread = t; }
constexpr std::uint32_t kRequestAdopt = 1;
std::uint32_t stack_pages() {
constexpr std::size_t kLeast = 1 << 20, kMost = 8 << 20;
std::size_t size = kLeast;
pthread_attr_t attr;
if (pthread_getattr_np(pthread_self(), &attr) == 0) {
pthread_attr_getstacksize(&attr, &size);
pthread_attr_destroy(&attr);
}
return static_cast<std::uint32_t>(page_up(std::clamp(size, kLeast, kMost)) >> kPageShift);
}
std::uint64_t trap_ready(Thread& t) {
Guest& g = Guest::get();
gaddr table = t.arg(0);
if (!g.proc.mem.readable(table, 7 * 4)) t.fatal("bad agent table", table);
auto* f = g.proc.mem.ptr<std::uint32_t>(table);
g.api = Guest::Api{f[0], f[1], f[2], f[3], f[4], f[5], f[6]};
{
std::lock_guard<std::mutex> l(g.requests_lock);
g.ready = true;
}
g.requests_cv.notify_all();
return 0;
}
std::uint64_t trap_next_request(Thread&) {
Guest& g = Guest::get();
std::unique_lock<std::mutex> l(g.requests_lock);
g.requests_cv.wait(l, [&] { return !g.requests.empty() || g.proc.exiting.load(); });
if (g.requests.empty()) return 0;
Guest::Request r = g.requests.front();
g.requests.pop_front();
if (r.kind == kRequestAdopt) g.adopting.store(r.adoption);
return r.kind | (r.adoption ? r.adoption->stack_pages << 8 : 0);
}
std::uint64_t trap_created(Thread& t) {
Guest& g = Guest::get();
int error = static_cast<int>(t.arg(0));
Guest::Adoption* a = g.adopting.exchange(nullptr);
if (!a) return 0;
{
std::lock_guard<std::mutex> l(g.adopt_lock);
a->error = error ? error : EAGAIN;
a->ready = true;
}
g.adopt_cv.notify_all();
return 0;
}
std::uint64_t trap_park(Thread& t) {
t.parked = true;
t.halt();
return 0;
}
int adopt_clone(Process&, const CloneState& cs) {
Guest& g = Guest::get();
Thread* caller = current_thread();
if (!caller || caller->tid != g.agent_tid.load()) return 0;
Guest::Adoption* a = g.adopting.exchange(nullptr);
if (!a) return 0;
a->regs = cs.regs;
a->ext = cs.ext;
a->cpsr = cs.cpsr;
a->fpscr = cs.fpscr;
a->tls = cs.tls;
a->sigmask = cs.sigmask;
a->flags = cs.flags;
a->ctid = cs.ctid;
{
std::lock_guard<std::mutex> l(g.adopt_lock);
a->ready = true;
}
g.adopt_cv.notify_all();
return a->tid;
}
}
Guest& Guest::get() {
static Guest g;
return g;
}
bool Guest::start(const std::string& sysroot, const std::string& agent, std::vector<std::string> env, std::string& error) {
install_interrupt_handler();
register_host_fn(kTrapReady, trap_ready);
register_host_fn(kTrapNextRequest, trap_next_request);
register_host_fn(kTrapPark, trap_park);
register_host_fn(kTrapCreated, trap_created);
proc.sysroot = sysroot;
proc.exe_path = agent;
proc.argv = {agent};
proc.envp = std::move(env);
proc.clone_hook = &adopt_clone;
if (!proc.mem.init()) {
error = "cannot reserve the guest address space";
return false;
}
proc.mem.on_code_change = &invalidate_code;
EntryState entry;
if (!load_program(proc, entry, error)) return false;
try {
main_ = std::thread([this, entry] {
Thread& t = *Thread::start(proc, static_cast<int>(gettid()));
t.regs()[13] = entry.sp;
t.regs()[15] = entry.pc;
t.jit().SetCpsr(0x10 | (entry.thumb ? 0x20 : 0));
agent_tid.store(t.tid);
proc.guest_pid.store(t.tid);
t.publish();
t.run();
});
} catch (const std::system_error& e) {
error = std::string("no thread for it: ") + e.what();
return false;
}
main_.detach();
std::unique_lock<std::mutex> l(requests_lock);
requests_cv.wait(l, [&] { return ready || proc.exiting.load(); });
if (!ready) error = "the agent did not start";
return ready;
}
Thread* Guest::try_current() {
if (Thread* t = current_thread()) return t;
if (t_guest_thread) return t_guest_thread;
if (std::chrono::steady_clock::now() < t_adopt_retry) return nullptr;
Thread* t = Thread::start(proc, static_cast<int>(gettid()));
if (!t) {
t_adopt_retry = std::chrono::steady_clock::now() + std::chrono::seconds(1);
return nullptr;
}
Adoption a;
a.tid = static_cast<int>(gettid());
a.stack_pages = stack_pages();
{
std::lock_guard<std::mutex> l(requests_lock);
requests.push_back(Request{kRequestAdopt, &a});
}
requests_cv.notify_all();
{
std::unique_lock<std::mutex> l(adopt_lock);
adopt_cv.wait(l, [&] { return a.ready; });
}
if (a.error) {
log("arm32: no guest thread for host thread %d: the agent's pthread_create failed (%s)", a.tid, strerror(a.error));
t_adopt_retry = std::chrono::steady_clock::now() + std::chrono::seconds(1);
Thread::end(t);
return nullptr;
}
t->regs() = a.regs;
t->regs()[0] = 0;
t->jit().ExtRegs() = a.ext;
t->jit().SetCpsr(a.cpsr);
t->jit().SetFpscr(a.fpscr);
t->tls = a.tls;
t->sigmask = a.sigmask;
if (a.flags & CLONE_CHILD_CLEARTID) t->clear_child_tid = a.ctid;
t->publish();
t->run();
if (!t->parked) t->fatal("new guest thread ended before parking", 0);
t_guest_thread = t;
if (thread_init) thread_init();
retire_with_host_thread(t);
return t;
}
Thread& Guest::current() {
if (Thread* t = try_current()) return *t;
log("arm32: cannot go on without a guest thread on host thread %d", static_cast<int>(gettid()));
std::abort();
}
void Guest::retire(Thread* t) {
if (!api.pthread_exit || proc.exiting.load()) return;
if (g_trace) log("trace: guest thread %d ends with its host thread", t->tid);
t->call(api.pthread_exit, {0});
if (!t->exited) {
log("arm32: guest thread %d did not end; it stays", t->tid);
return;
}
t_guest_thread = nullptr;
Thread::end(t);
}
namespace {
struct OwnBlocks {
std::mutex lock;
std::unordered_map<gaddr, std::uint32_t> sizes;
std::uint64_t bytes = 0;
};
OwnBlocks& own_blocks() {
static OwnBlocks* const blocks = new OwnBlocks;
return *blocks;
}
}
gaddr Guest::malloc(std::uint32_t size) {
const gaddr p = static_cast<gaddr>(current().call(api.malloc, {size}));
if (p && g_stats) {
OwnBlocks& own = own_blocks();
std::lock_guard<std::mutex> l(own.lock);
own.bytes += size;
own.sizes[p] = size;
}
return p;
}
void Guest::free(gaddr p) {
if (!p) return;
if (g_stats) {
OwnBlocks& own = own_blocks();
std::lock_guard<std::mutex> l(own.lock);
if (const auto it = own.sizes.find(p); it != own.sizes.end()) {
own.bytes -= it->second;
own.sizes.erase(it);
}
}
current().call(api.free, {p});
}
std::uint64_t Guest::own_bytes() {
OwnBlocks& own = own_blocks();
std::lock_guard<std::mutex> l(own.lock);
return own.bytes;
}
gaddr Guest::strdup(const std::string& s) {
gaddr p = malloc(static_cast<std::uint32_t>(s.size() + 1));
if (p) std::memcpy(proc.mem.host(p), s.c_str(), s.size() + 1);
return p;
}
gaddr Guest::dlopen(const std::string& path, int flags) {
std::uint32_t guest_flags = 0;
if (flags & RTLD_LAZY) guest_flags |= 1;
if (flags & RTLD_GLOBAL) guest_flags |= 2;
if (flags & RTLD_NOLOAD) guest_flags |= 4;
if (flags & RTLD_NODELETE) guest_flags |= 0x1000;
gaddr s = strdup(path);
auto h = static_cast<gaddr>(current().call(api.dlopen, {s, guest_flags}));
free(s);
return h;
}
gaddr Guest::dlsym(gaddr handle, const std::string& name) {
gaddr s = strdup(name);
auto f = static_cast<gaddr>(current().call(api.dlsym, {handle, s}));
free(s);
return f;
}
std::string Guest::dlerror() {
auto p = static_cast<gaddr>(current().call(api.dlerror, {}));
if (!p || !proc.mem.readable(p, 1)) return {};
return reinterpret_cast<const char*>(proc.mem.host(p));
}
}
