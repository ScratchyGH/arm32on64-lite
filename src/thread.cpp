#include "thread.h"
#include "code_cache.h"
#include "thread_id.h"
#include <dynarmic/interface/A32/block_file.h>
#include <dynarmic/interface/optimization_flags.h>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <ctime>
#include <link.h>
#include <linux/futex.h>
#include <sys/auxv.h>
#include <thread>
#include <unistd.h>
namespace arm32 {
namespace {
constexpr std::size_t kMaxProcessors = 1024;
thread_local Thread* g_current = nullptr;
thread_local const std::uint32_t* t_call_regs = nullptr;
std::mutex g_ids_lock;
std::vector<bool> g_ids_used(kMaxProcessors, false);
std::mutex g_jits_lock;
std::vector<Thread*> g_jits;
constexpr std::size_t kEndedKept = 4;
std::mutex g_ended_lock;
std::vector<Thread*> g_ended;
using PageMap = std::array<std::atomic<std::uint64_t>, kPageCount / 64>;
PageMap g_translated{};
PageMap g_folded{};
void mark_page(PageMap& map, gaddr vaddr) {
std::uint32_t page = vaddr >> kPageShift;
auto& word = map[page / 64];
std::uint64_t bit = std::uint64_t{1} << (page % 64);
if (word.load(std::memory_order_acquire) & bit) return;
word.fetch_or(bit, std::memory_order_relaxed);
std::atomic_thread_fence(std::memory_order_seq_cst);
}
void mark_translated(gaddr vaddr) { mark_page(g_translated, vaddr); }
bool any_page(const PageMap& map, gaddr start, std::uint32_t length) {
std::uint64_t first = start >> kPageShift;
std::uint64_t last = (std::uint64_t{start} + length - 1) >> kPageShift;
for (std::uint64_t page = first; page <= last; ++page) {
std::uint64_t word = map[page / 64].load(std::memory_order_relaxed);
if (page % 64 == 0 && page + 63 <= last) {
if (word) return true;
page += 63;
continue;
}
if (word & (std::uint64_t{1} << (page % 64))) return true;
}
return false;
}
bool translated(gaddr start, std::uint32_t length) { return any_page(g_translated, start, length); }
constexpr std::size_t kMaxQueuedRanges = 64;
constexpr std::uint32_t kTimerHz = 19'200'000;
std::uint64_t read_counter(void*, std::uint32_t, std::uint32_t) {
timespec ts{};
clock_gettime(CLOCK_MONOTONIC, &ts);
return static_cast<std::uint64_t>(ts.tv_sec) * kTimerHz + static_cast<std::uint64_t>(ts.tv_nsec) * (kTimerHz / 1'000'000) / 1000;
}
std::uint64_t full_barrier(void*, std::uint32_t, std::uint32_t) {
std::atomic_thread_fence(std::memory_order_seq_cst);
return 0;
}
class Cp15 final : public Dynarmic::A32::Coprocessor {
public:
explicit Cp15(Thread* t) : t_(t) {}
using CoprocReg = Dynarmic::A32::CoprocReg;
std::optional<Callback> CompileInternalOperation(bool, unsigned, CoprocReg, CoprocReg, CoprocReg, unsigned) override {
return std::nullopt;
}
CallbackOrAccessOneWord CompileSendOneWord(bool two, unsigned opc1, CoprocReg crn, CoprocReg crm, unsigned opc2) override {
if (two || opc1 != 0) return std::monostate{};
if (crn == CoprocReg::C13 && crm == CoprocReg::C0 && opc2 == 2) return &t_->tls_rw;
if (crn == CoprocReg::C7 && ((crm == CoprocReg::C10 && (opc2 == 4 || opc2 == 5)) || (crm == CoprocReg::C5 && opc2 == 4))) {
return Callback{&full_barrier, std::nullopt};
}
return std::monostate{};
}
CallbackOrAccessTwoWords CompileSendTwoWords(bool, unsigned, CoprocReg) override { return std::monostate{}; }
CallbackOrAccessOneWord CompileGetOneWord(bool two, unsigned opc1, CoprocReg crn, CoprocReg crm, unsigned opc2) override {
if (two || opc1 != 0) return std::monostate{};
if (crn == CoprocReg::C13 && crm == CoprocReg::C0 && opc2 == 3) return &t_->tls;
if (crn == CoprocReg::C13 && crm == CoprocReg::C0 && opc2 == 2) return &t_->tls_rw;
if (crn == CoprocReg::C14 && crm == CoprocReg::C0 && opc2 == 0) return &frequency_;
return std::monostate{};
}
CallbackOrAccessTwoWords CompileGetTwoWords(bool two, unsigned opc, CoprocReg crm) override {
if (!two && opc == 1 && crm == CoprocReg::C14) return Callback{&read_counter, std::nullopt};
return std::monostate{};
}
std::optional<Callback> CompileLoadWords(bool, bool, CoprocReg, std::optional<std::uint8_t>) override { return std::nullopt; }
std::optional<Callback> CompileStoreWords(bool, bool, CoprocReg, std::optional<std::uint8_t>) override { return std::nullopt; }
private:
Thread* t_;
std::uint32_t frequency_ = kTimerHz;
};
}
Dynarmic::ExclusiveMonitor& exclusive_monitor() {
static Dynarmic::ExclusiveMonitor monitor{kMaxProcessors};
return monitor;
}
std::optional<std::size_t> acquire_processor_id(std::size_t most) {
std::lock_guard<std::mutex> g(g_ids_lock);
for (std::size_t i = 0; i < std::min(most, kMaxProcessors); ++i) {
if (!g_ids_used[i]) {
g_ids_used[i] = true;
return i;
}
}
return std::nullopt;
}
void release_processor_id(std::size_t id) {
std::lock_guard<std::mutex> g(g_ids_lock);
g_ids_used[id] = false;
}
Dynarmic::A32::SharedBlocks& shared_blocks() {
static Dynarmic::A32::SharedBlocks blocks{8 << 20};
return blocks;
}
namespace {
class KeptBlocks final : public Dynarmic::A32::BlockFile {
public:
KeptBlocks(BlockStore::Options options, bool check) : store(std::move(options)), check_(check) {}
std::span<const std::uint8_t> Find(std::uint64_t location) override { return store.find(location); }
void Keep(std::uint64_t location, std::vector<std::uint8_t>&& bytes) override { store.keep(location, std::move(bytes)); }
void Taken(std::uint64_t location) override { store.taken(location); }
bool Check() const override { return check_; }
void Mismatch(std::uint64_t) override { mismatches.fetch_add(1, std::memory_order_relaxed); }
BlockStore store;
std::atomic<std::uint64_t> mismatches{0};
private:
const bool check_;
};
KeptBlocks* g_kept = nullptr;
std::string build_id() {
struct Search {
std::uintptr_t self;
std::string id;
} search{reinterpret_cast<std::uintptr_t>(&build_id), {}};
dl_iterate_phdr(
[](dl_phdr_info* info, std::size_t, void* data) {
auto& search = *static_cast<Search*>(data);
bool mine = false;
for (int i = 0; i < info->dlpi_phnum && !mine; ++i) {
const ElfW(Phdr)& ph = info->dlpi_phdr[i];
const std::uintptr_t start = info->dlpi_addr + ph.p_vaddr;
mine = ph.p_type == PT_LOAD && search.self >= start && search.self < start + ph.p_memsz;
}
if (!mine) return 0;
for (int i = 0; i < info->dlpi_phnum; ++i) {
const ElfW(Phdr)& ph = info->dlpi_phdr[i];
if (ph.p_type != PT_NOTE) continue;
const auto* p = reinterpret_cast<const std::uint8_t*>(info->dlpi_addr + ph.p_vaddr);
const std::uint8_t* end = p + ph.p_memsz;
while (end - p >= 12) {
std::uint32_t namesz, descsz, type;
std::memcpy(&namesz, p, 4);
std::memcpy(&descsz, p + 4, 4);
std::memcpy(&type, p + 8, 4);
const std::size_t name_at = 12, desc_at = name_at + ((namesz + 3) & ~3u), next = desc_at + ((descsz + 3) & ~3u);
if (next > static_cast<std::size_t>(end - p)) break;
if (type == 3 && namesz == 4 && !std::memcmp(p + name_at, "GNU", 4)) {
static const char hex[] = "0123456789abcdef";
for (std::uint32_t k = 0; k < descsz; ++k) {
search.id += hex[p[desc_at + k] >> 4];
search.id += hex[p[desc_at + k] & 15];
}
return 1;
}
p += next;
}
}
return 1;
},
&search);
return search.id;
}
std::string size_text(std::uint64_t bytes) {
char text[32];
if (bytes >= 1 << 20) std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / (1 << 20));
else std::snprintf(text, sizeof text, "%llu KB", static_cast<unsigned long long>((bytes + 1023) >> 10));
return text;
}
std::string kept_summary(const BlockStore& s, bool check, std::uint64_t mismatches) {
std::string line = check ? "checked " + std::to_string(s.taken_count() + mismatches) + " blocks of earlier starts: " +
std::to_string(s.taken_count()) + " the same, " + std::to_string(mismatches) + " different"
: "used " + std::to_string(s.taken_count()) + " blocks of earlier starts";
line += ", kept " + std::to_string(s.kept_count()) + " new (" + size_text(s.kept_bytes()) + ")";
if (s.damaged_count()) line += ", left out " + std::to_string(s.damaged_count()) + " damaged";
if (s.dropped_count()) line += ", " + std::to_string(s.dropped_count()) + " more not written";
return line;
}
}
std::string kept_blocks_key(const Process& proc, const std::string& build) {
std::string key = "arm32on64 " ARM32ON64_VERSION " build " + build;
key += std::string(" fastmem ") + (proc.fastmem ? "1" : "0") + " fpflags " + (proc.fp_flags ? "1" : "0") + " atomics " +
(proc.fast_atomics ? "1" : "0") + " neon " + (proc.fast_neon ? "1" : "0") + " fastfp " + (proc.fast_fp ? "1" : "0");
char cpu[96];
std::snprintf(cpu, sizeof cpu, " hwcap %lx %lx page %ld", getauxval(AT_HWCAP), getauxval(AT_HWCAP2), sysconf(_SC_PAGESIZE));
return key + cpu;
}
static bool g_merge_at_end = false;
void open_kept_blocks(const Process& proc, const std::string& dir, const std::string& name, bool check, bool merge_at_end) {
g_merge_at_end = merge_at_end;
#if defined(__aarch64__)
const std::string build = build_id();
if (build.empty()) {
log("arm32: code cache: off, the runtime has no build id");
return;
}
BlockStore::Options options;
options.dir = dir;
options.name = name;
options.key = kept_blocks_key(proc, build);
options.quiet_report = [check](const BlockStore& s) { log("arm32: code cache: %s", kept_summary(s, check, g_kept->mismatches.load()).c_str()); };
KeptBlocks* kept = nullptr;
try {
kept = new KeptBlocks(std::move(options), check);
} catch (const std::exception& e) {
log("arm32: code cache: off, %s", e.what());
return;
}
const BlockStore& store = kept->store;
if (store.found() == BlockStore::Found::NoFolder) {
log("arm32: code cache: off, no folder %s: %s", dir.c_str(), std::strerror(errno));
delete kept;
return;
}
std::string line = store.found() == BlockStore::Found::OtherKey ? "left out the blocks of another build or other settings"
: store.found() == BlockStore::Found::Damaged ? "left out a damaged file"
: "";
if (store.blocks_found()) {
line += (line.empty() ? "" : "; ") + std::to_string(store.blocks_found()) + " blocks (" + size_text(store.bytes_found()) + ") from earlier starts";
} else if (line.empty()) {
line = "empty, this start's translations are kept";
}
log("arm32: code cache: %s", line.c_str());
g_kept = kept;
#else
(void)proc, (void)dir, (void)name, (void)check, (void)merge_at_end;
log("arm32: code cache: not on this host, which translates anew at every start");
#endif
}
void flush_kept_blocks() {
if (!g_kept) return;
if (g_merge_at_end) g_kept->store.merge_if_due();
else g_kept->store.flush();
log("arm32: code cache: %s", kept_summary(g_kept->store, g_kept->Check(), g_kept->mismatches.load()).c_str());
}
Thread* current_thread() { return g_current; }
Thread::Thread(Process& p, int id, std::size_t processor_id) : proc(p), tid(id), processor_id_(processor_id) {
Dynarmic::A32::UserConfig config;
config.callbacks = this;
config.page_table = proc.mem.page_table();
config.absolute_offset_page_table = true;
config.detect_misaligned_access_via_page_table = 16 | 32 | 64;
config.only_detect_misalignment_via_page_table_on_page_boundary = true;
if (proc.fastmem) config.fastmem_pointer = reinterpret_cast<std::uintptr_t>(proc.mem.base());
config.global_monitor = &exclusive_monitor();
config.processor_id = processor_id_;
config.coprocessors[15] = std::make_shared<Cp15>(this);
config.enable_cycle_counting = false;
config.define_unpredictable_behaviour = true;
if (!proc.fp_flags) {
config.unsafe_optimizations = true;
config.optimizations |= Dynarmic::OptimizationFlag::Unsafe_IgnoreFPSR;
}
if (proc.fast_atomics) {
config.unsafe_optimizations = true;
config.optimizations |= Dynarmic::OptimizationFlag::Unsafe_IgnoreGlobalMonitor;
if (proc.fastmem) config.fastmem_exclusive_access = true;
}
if (proc.fast_neon) {
config.unsafe_optimizations = true;
config.optimizations |= Dynarmic::OptimizationFlag::Unsafe_IgnoreStandardFPCRValue;
}
if (proc.fast_fp) {
config.unsafe_optimizations = true;
config.optimizations |= Dynarmic::OptimizationFlag::Unsafe_UnfuseFMA | Dynarmic::OptimizationFlag::Unsafe_ReducedErrorFP |
Dynarmic::OptimizationFlag::Unsafe_InaccurateNaN | Dynarmic::OptimizationFlag::Unsafe_IgnoreStandardFPCRValue;
}
config.check_halt_on_memory_access = true;
config.code_cache_size = proc.code_cache;
config.shared_blocks = &shared_blocks();
config.block_file = g_kept;
jit_ = std::make_unique<Dynarmic::A32::Jit>(config);
take_bus_errors();
}
void Thread::publish() {
{
std::lock_guard<std::mutex> g(proc.threads_lock);
proc.threads[tid] = this;
}
std::lock_guard<std::mutex> g(g_jits_lock);
if (std::find(g_jits.begin(), g_jits.end(), this) == g_jits.end()) g_jits.push_back(this);
}
void Thread::withdraw() {
{
std::lock_guard<std::mutex> g(proc.threads_lock);
auto it = proc.threads.find(tid);
if (it != proc.threads.end() && it->second == this) proc.threads.erase(it);
}
while (helpers_.load()) std::this_thread::yield();
}
Thread::~Thread() {
withdraw();
{
std::lock_guard<std::mutex> g(g_jits_lock);
g_jits.erase(std::remove(g_jits.begin(), g_jits.end(), this), g_jits.end());
}
release_processor_id(processor_id_);
}
Thread* Thread::start(Process& proc, int tid) {
static std::atomic<bool> told{false};
if (first_too_large(tid, told)) log("arm32: thread %d has an id above %d: the guest's C library can hang in a mutex it holds", tid, kMostThreadId);
Thread* t = nullptr;
{
std::lock_guard<std::mutex> g(g_ended_lock);
for (std::size_t i = g_ended.size(); i-- > 0 && !t;) {
if (&g_ended[i]->proc != &proc) continue;
t = g_ended[i];
g_ended.erase(g_ended.begin() + static_cast<std::ptrdiff_t>(i));
}
}
if (t) {
t->renew(tid);
return t;
}
const auto processor_id = acquire_processor_id(proc.max_threads);
if (!processor_id) {
log("arm32: no more than %zu guest threads at once", proc.max_threads);
return nullptr;
}
try {
return new Thread(proc, tid, *processor_id);
} catch (const std::exception& e) {
release_processor_id(*processor_id);
log("arm32: no guest thread: %s", e.what());
return nullptr;
}
}
void Thread::end(Thread* t) {
t->withdraw();
Thread* oldest = nullptr;
{
std::lock_guard<std::mutex> g(g_ended_lock);
g_ended.push_back(t);
if (g_ended.size() > kEndedKept) {
oldest = g_ended.front();
g_ended.erase(g_ended.begin());
}
}
delete oldest;
}
void Thread::renew(int id) {
tid = id;
tls = tls_rw = 0;
clear_child_tid = 0;
sigmask = 0;
altstack_sp = 0;
altstack_size = 0;
exited = parked = false;
host_thread = pthread_self();
pending.store(0);
from_timer.store(0);
from_thread.store(0);
suspend_saved_mask.reset();
busy.store(0);
n_syscalls = n_host_calls = n_native_calls = 0;
guest_depth_ = 0;
helper_active_.store(false);
in_helper_ = helper_done_ = returned_ = false;
helper_frame_ = last_frame_ = 0;
pending_host_ = 0;
jit_->Reset();
jit_->HaltExecution(Dynarmic::HaltReason::CacheInvalidation);
}
namespace {
std::array<HostFn, kHostRange> g_host_fns{};
std::array<HostFn, kHostRange> g_reentrant_fns{};
std::mutex g_other_fns_lock;
std::map<std::uint32_t, HostFn> g_other_fns;
HostFn find_other_fn(std::uint32_t number) {
std::lock_guard<std::mutex> g(g_other_fns_lock);
auto it = g_other_fns.find(number);
return it == g_other_fns.end() ? nullptr : it->second;
}
}
void register_host_fn(std::uint32_t number, HostFn fn) {
if (number >= kHostBase && number < kHostBase + kHostRange) g_host_fns[number - kHostBase] = fn;
else if (number >= kReentrantBase && number < kReentrantBase + kHostRange) g_reentrant_fns[number - kReentrantBase] = fn;
else {
std::lock_guard<std::mutex> g(g_other_fns_lock);
g_other_fns[number] = fn;
}
}
std::uint32_t Thread::call_reg(unsigned n) {
return t_call_regs ? t_call_regs[n] : jit_->Regs()[n];
}
std::uint32_t Thread::arg(unsigned i) {
if (i < 4) return call_reg(i);
gaddr at = call_reg(13) + 8 + (i - 4) * 4;
if (!proc.mem.readable(at, 4)) fatal("bad stack argument", at);
return *proc.mem.ptr<std::uint32_t>(at);
}
void Thread::after_run() {
if (pending_host_) {
std::uint32_t number = pending_host_;
pending_host_ = 0;
HostFn fn = g_reentrant_fns[number - kReentrantBase];
++n_host_calls;
mark_busy(kBusyHost | number);
std::array<std::uint32_t, 16> regs = jit_->Regs();
const std::uint32_t* outer_regs = t_call_regs;
t_call_regs = regs.data();
bool detach = !in_helper_;
if (detach) leave_guest();
std::uint64_t v = fn(*this);
if (detach) enter_guest();
t_call_regs = outer_regs;
busy.store(0, std::memory_order_relaxed);
jit_->Regs()[0] = static_cast<std::uint32_t>(v);
jit_->Regs()[1] = static_cast<std::uint32_t>(v >> 32);
}
while (!exited && deliver_signal()) {
}
}
void Thread::run() {
enter_guest();
Thread* outer = g_current;
g_current = this;
const std::uint32_t* outer_regs = t_call_regs;
t_call_regs = nullptr;
host_thread = pthread_self();
while (!exited && !proc.exiting.load() && !parked) {
run_jit();
if (parked) break;
after_run();
}
t_call_regs = outer_regs;
g_current = outer;
leave_guest();
}
std::uint64_t Thread::call(gaddr fn, const std::uint32_t* args, std::size_t count) {
enter_guest();
Thread* outer = g_current;
g_current = this;
const std::uint32_t* outer_regs = t_call_regs;
t_call_regs = nullptr;
host_thread = pthread_self();
auto saved_regs = jit_->Regs();
auto saved_ext = jit_->ExtRegs();
std::uint32_t saved_cpsr = jit_->Cpsr();
std::uint32_t saved_fpscr = jit_->Fpscr();
bool saved_returned = returned_;
auto& r = jit_->Regs();
std::size_t on_stack = count > 4 ? count - 4 : 0;
gaddr sp = static_cast<gaddr>((saved_regs[13] - on_stack * 4) & ~gaddr{7});
for (std::size_t i = 0; i < on_stack; ++i) *proc.mem.ptr<std::uint32_t>(sp + static_cast<gaddr>(i * 4)) = args[4 + i];
for (std::size_t i = 0; i < 4; ++i) r[i] = i < count ? args[i] : 0;
r[13] = sp;
r[14] = 0xffff0f20;
r[15] = fn & ~gaddr{1};
jit_->SetCpsr((saved_cpsr & ~(0x20u | 0x0600fc00u)) | ((fn & 1) ? 0x20u : 0u));
returned_ = false;
while (!returned_ && !exited && !proc.exiting.load()) {
run_jit();
if (!returned_) after_run();
}
std::uint64_t result = r[0] | (std::uint64_t{r[1]} << 32);
jit_->Regs() = saved_regs;
jit_->ExtRegs() = saved_ext;
jit_->SetCpsr(saved_cpsr);
jit_->SetFpscr(saved_fpscr);
returned_ = saved_returned;
t_call_regs = outer_regs;
g_current = outer;
leave_guest();
return result;
}
void Thread::enter_guest() {
int me = static_cast<int>(gettid());
if (guest_owner_.load(std::memory_order_relaxed) == me) {
++guest_depth_;
return;
}
guest_lock_.lock();
guest_owner_.store(me);
guest_depth_ = 1;
}
void Thread::leave_guest() {
if (--guest_depth_ > 0) return;
guest_owner_.store(0);
guest_lock_.unlock();
if (signal_ready()) wake_detached();
}
bool Thread::signal_ready() const {
std::uint64_t p = pending.load();
return (p & ~sigmask) || (p & ((1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1))));
}
void Thread::wake_detached() {
helpers_.fetch_add(1);
if (exited || attached() || helper_active_.exchange(true)) {
helpers_.fetch_sub(1);
return;
}
try {
std::thread([this] { run_detached_handlers(); }).detach();
} catch (const std::system_error& e) {
static std::atomic<bool> said{false};
if (!said.exchange(true)) log("arm32: no thread to run a signal handler for thread %d: %s", tid, e.what());
helper_active_.store(false);
helpers_.fetch_sub(1);
}
}
void Thread::run_detached_handlers() {
pthread_setname_np(pthread_self(), "arm32 signal");
for (;;) {
enter_guest();
if (!exited && !proc.exiting.load()) {
Thread* outer = g_current;
g_current = this;
pthread_t owner_thread = host_thread;
host_thread = pthread_self();
in_helper_ = true;
auto saved_regs = jit_->Regs();
auto saved_ext = jit_->ExtRegs();
std::uint32_t saved_cpsr = jit_->Cpsr(), saved_fpscr = jit_->Fpscr();
bool saved_parked = parked, saved_returned = returned_;
std::uint32_t saved_busy = busy.load();
auto saved_busy_args = busy_args;
for (;;) {
last_frame_ = 0;
if (!deliver_signal()) break;
if (!last_frame_) continue;
if (g_trace) log("trace: helper runs the handler for %d", tid);
helper_frame_ = last_frame_;
helper_done_ = false;
parked = false;
while (!helper_done_ && !exited && !proc.exiting.load()) {
run_jit();
if (!helper_done_) after_run();
}
helper_frame_ = 0;
jit_->Regs() = saved_regs;
jit_->ExtRegs() = saved_ext;
jit_->SetCpsr(saved_cpsr);
jit_->SetFpscr(saved_fpscr);
}
parked = saved_parked;
returned_ = saved_returned;
busy_args = saved_busy_args;
busy.store(saved_busy);
in_helper_ = false;
host_thread = owner_thread;
g_current = outer;
}
leave_guest();
helper_active_.store(false);
if (exited || !signal_ready() || attached() || helper_active_.exchange(true)) break;
}
helpers_.fetch_sub(1);
}
namespace {
constexpr std::uint32_t kInfoSize = 128;
constexpr std::uint32_t kUcOffset = kInfoSize;
constexpr std::uint32_t kUcStack = 8;
constexpr std::uint32_t kUcMcontext = 20;
constexpr std::uint32_t kMcTrap = 0, kMcError = 4;
constexpr std::uint32_t kMcRegs = 12;
constexpr std::uint32_t kMcCpsr = kMcRegs + 16 * 4;
constexpr std::uint32_t kMcFaultAddress = kMcCpsr + 4;
constexpr std::uint32_t kUcSigmask = 104;
constexpr std::uint32_t kUcRegspace = 232;
constexpr std::uint32_t kVfpMagic = 0x56465001;
constexpr std::uint32_t kVfpSize = 8 + 32 * 8 + 4 + 12;
constexpr std::uint32_t kFrameSize = kUcOffset + 744 + 16;
constexpr std::uint32_t kSaOnstack = 0x08000000, kSaRestart = 0x10000000,
kSaNodefer = 0x40000000, kSaResethand = 0x80000000, kSaRestorer = 0x04000000;
enum class Restart { kNever, kWithSaRestart, kAlways };
Restart restart_after_handler(std::uint32_t nr, const std::array<std::uint32_t, 16>& r) {
switch (nr) {
case 3: case 4: case 145: case 146: case 180: case 181:
case 5: case 322:
case 54:
case 143:
case 283: case 285: case 366:
case 289: case 290: case 291: case 292: case 296: case 297:
case 365: case 374: case 417:
case 187: case 239: case 340: case 342:
return Restart::kWithSaRestart;
case 55: case 221:
return r[1] == 7 || r[1] == 14 ? Restart::kWithSaRestart : Restart::kNever;
case 240: case 422: {
int cmd = static_cast<int>(r[1]) & FUTEX_CMD_MASK;
if (cmd == FUTEX_LOCK_PI || cmd == FUTEX_LOCK_PI2) return Restart::kAlways;
if ((cmd == FUTEX_WAIT || cmd == FUTEX_WAIT_BITSET) && !r[3]) return Restart::kWithSaRestart;
return Restart::kNever;
}
default:
return Restart::kNever;
}
}
}
std::optional<SigInfo> Thread::take_signal(int sig) {
const std::uint64_t bit = 1ull << (sig - 1);
pending.fetch_and(~bit);
if (from_timer.fetch_and(~bit) & bit) {
if (sig < 32) from_thread.fetch_and(~bit);
else if (from_thread.load() & bit) pending.fetch_or(bit);
std::lock_guard<std::mutex> g(proc.sig_lock);
return proc.timer_signals[static_cast<std::size_t>(sig)];
}
if (!(from_thread.fetch_and(~bit) & bit)) return std::nullopt;
const int own = proc.guest_pid.load();
return SigInfo{-6, {static_cast<std::uint32_t>(own ? own : getpid()), getuid(), 0}};
}
bool Thread::deliver_signal() {
std::uint64_t ready = pending.load() & ~sigmask;
ready |= pending.load() & ((1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1)));
if (!ready) return false;
int sig = __builtin_ctzll(ready) + 1;
auto dropped = [this] {
if (suspend_saved_mask) sigmask = *suspend_saved_mask;
suspend_saved_mask.reset();
return true;
};
const std::optional<SigInfo> info = take_signal(sig);
if (!info) return dropped();
if (g_trace) log("trace: %d delivers %d at pc %#x", tid, sig, jit_->Regs()[15]);
Process::SigAction act;
{
std::lock_guard<std::mutex> g(proc.sig_lock);
act = proc.sigactions[sig];
if (act.handler > 1 && (act.flags & kSaResethand)) proc.sigactions[sig].handler = 0;
}
if (act.handler == 1  ) return dropped();
if (act.handler == 0  ) {
if (sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH || sig == SIGCONT) return dropped();
log("arm32: guest killed by signal %d", sig);
exit_now(128 + sig);
}
enter_handler(sig, act, *info);
return true;
}
bool Thread::raise_exception(int sig, const SigInfo& info, gaddr pc) {
Process::SigAction act;
{
std::lock_guard<std::mutex> g(proc.sig_lock);
act = proc.sigactions[sig];
if (act.handler <= 1 || (sigmask & (1ull << (sig - 1)))) return false;
if (act.flags & kSaResethand) proc.sigactions[sig].handler = 0;
}
jit_->Regs()[15] = pc;
if (g_trace) log("trace: %d raises %d at pc %#x", tid, sig, pc);
enter_handler(sig, act, info);
return true;
}
void Thread::enter_handler(int sig, const Process::SigAction& act, const SigInfo& info) {
auto& r = jit_->Regs();
gaddr sp = r[13];
const std::uint32_t altstack = altstack_state(sp);
if ((act.flags & kSaOnstack) && altstack == 0) sp = altstack_sp + altstack_size;
gaddr frame = (sp - kFrameSize) & ~gaddr{7};
if (!proc.mem.readable(frame, kFrameSize)) fatal("no stack room for a signal frame", frame);
std::memset(proc.mem.host(frame), 0, kFrameSize);
auto put = [&](gaddr at, std::uint32_t v) { std::memcpy(proc.mem.host(at), &v, 4); };
put(frame + 0, static_cast<std::uint32_t>(sig));
put(frame + 8, static_cast<std::uint32_t>(info.code));
for (std::uint32_t i = 0; i < info.words.size(); ++i) put(frame + 12 + i * 4, info.words[i]);
gaddr uc = frame + kUcOffset;
put(uc + kUcStack + 0, altstack_sp);
put(uc + kUcStack + 4, altstack);
put(uc + kUcStack + 8, altstack_size);
for (int i = 0; i < 16; ++i) put(uc + kUcMcontext + kMcRegs + i * 4, r[i]);
put(uc + kUcMcontext + kMcCpsr, jit_->Cpsr());
if (info.fault_status) {
put(uc + kUcMcontext + kMcTrap, 14);
put(uc + kUcMcontext + kMcError, info.fault_status);
put(uc + kUcMcontext + kMcFaultAddress, info.words[0]);
}
std::uint64_t old_mask = suspend_saved_mask ? *suspend_saved_mask : sigmask;
std::memcpy(proc.mem.host(uc + kUcSigmask), &old_mask, 8);
put(uc + kUcRegspace, kVfpMagic);
put(uc + kUcRegspace + 4, kVfpSize);
std::memcpy(proc.mem.host(uc + kUcRegspace + 8), jit_->ExtRegs().data(), 32 * 8);
put(uc + kUcRegspace + 8 + 256, jit_->Fpscr());
sigmask |= act.mask | ((act.flags & kSaNodefer) ? 0 : (1ull << (sig - 1)));
suspend_saved_mask.reset();
r[0] = static_cast<std::uint32_t>(sig);
r[1] = frame;
r[2] = uc;
r[13] = frame;
last_frame_ = frame;
r[14] = (act.flags & kSaRestorer) ? act.restorer : 0xffff0f00;
r[15] = act.handler & ~1u;
std::uint32_t cpsr = jit_->Cpsr() & ~(0x20u | 0x0600fc00u);
jit_->SetCpsr(cpsr | ((act.handler & 1) ? 0x20u : 0u));
jit_->ClearExclusiveState();
}
std::uint32_t Thread::sigreturn() {
auto& r = jit_->Regs();
if (g_trace) log("trace: %d sigreturn", tid);
if (helper_frame_ && r[13] == helper_frame_) {
helper_done_ = true;
halt();
}
gaddr uc = r[13] + kUcOffset;
if (!proc.mem.readable(uc, 744)) fatal("bad signal frame", r[13]);
auto get = [&](gaddr at) {
std::uint32_t v;
std::memcpy(&v, proc.mem.host(at), 4);
return v;
};
for (int i = 0; i < 16; ++i) r[i] = get(uc + kUcMcontext + kMcRegs + i * 4);
jit_->SetCpsr(get(uc + kUcMcontext + kMcCpsr));
std::memcpy(&sigmask, proc.mem.host(uc + kUcSigmask), 8);
if (get(uc + kUcRegspace) == kVfpMagic) {
std::memcpy(jit_->ExtRegs().data(), proc.mem.host(uc + kUcRegspace + 8), 32 * 8);
jit_->SetFpscr(get(uc + kUcRegspace + 8 + 256));
}
jit_->ClearExclusiveState();
return r[0];
}
void invalidate_code(gaddr start, std::uint32_t length) {
if (!length) return;
Thread* self = current_thread();
std::atomic_thread_fence(std::memory_order_seq_cst);
const bool all = any_page(g_folded, start, length);
if (self) {
if (all) self->jit().ClearCache();
else self->jit().InvalidateCacheRange(start, length);
}
if (!all && !translated(start, length)) return;
std::lock_guard<std::mutex> g(g_jits_lock);
for (Thread* t : g_jits) {
if (t != self) t->queue_invalidation(start, length, all);
}
}
void Thread::queue_invalidation(gaddr start, std::uint32_t length, bool all) {
{
std::lock_guard<std::mutex> g(inval_lock_);
if (all || inval_queue_.size() >= kMaxQueuedRanges) {
inval_queue_.clear();
inval_all_ = true;
}
if (!inval_all_) inval_queue_.emplace_back(start, length);
}
inval_pending_.store(true);
halt();
}
void Thread::apply_invalidations() {
if (!inval_pending_.exchange(false)) return;
std::vector<std::pair<gaddr, std::uint32_t>> ranges;
bool all;
{
std::lock_guard<std::mutex> g(inval_lock_);
ranges.swap(inval_queue_);
all = inval_all_;
inval_all_ = false;
}
if (all) jit_->ClearCache();
else for (const auto& [s, n] : ranges) jit_->InvalidateCacheRange(s, n);
}
void Thread::data_abort(const char* kind, std::uint32_t vaddr, std::uint32_t size, bool store) {
std::uint32_t reached = 0;
while (reached + 1 < size && proc.mem.readable(vaddr + reached, 1)) ++reached;
data_abort_ = DataAbort{kind, vaddr + reached, store, false};
jit_->HaltExecution(Dynarmic::HaltReason::MemoryAbort);
}
template <class F>
void Thread::reach(const char* kind, std::uint32_t vaddr, std::uint32_t size, bool store, F access) {
if (!proc.mem.from_file(vaddr, size)) return access();
const void* at = bus_error(access);
if (!at) return;
const auto reached = static_cast<std::uint32_t>(static_cast<const std::uint8_t*>(at) - proc.mem.host(vaddr));
data_abort_ = DataAbort{kind, vaddr + reached, store, true};
jit_->HaltExecution(Dynarmic::HaltReason::MemoryAbort);
}
bool Thread::read_code(gaddr vaddr, std::uint32_t& word) const {
const std::uint8_t* at = proc.mem.host(vaddr);
return !bus_error([&word, at] { std::memcpy(&word, at, sizeof word); });
}
void Thread::raise_data_abort() {
const DataAbort abort = *data_abort_;
data_abort_.reset();
if (abort.gone) {
if (raise_exception(SIGBUS, {2, {abort.address, 0, 0}, 0x7u | (abort.store ? 0x800u : 0u)}, jit_->Regs()[15])) return;
fatal((std::string(abort.kind) + " past the end of its file").c_str(), abort.address, SIGBUS);
}
const bool there = proc.mem.mapped(abort.address, 1);
const SigInfo info{there ? 2 : 1, {abort.address, 0, 0}, (there ? 0xfu : 0x7u) | (abort.store ? 0x800u : 0u)};
if (!raise_exception(SIGSEGV, info, jit_->Regs()[15])) fatal(abort.kind, abort.address);
}
void Thread::fatal(const char* what, std::uint32_t addr, int sig) {
auto& r = jit_->Regs();
const std::string pc_at = proc.mem.code_location(r[15]), lr_at = proc.mem.code_location(r[14]);
log("arm32: thread %d: %s at 0x%08x (pc 0x%08x%s%s lr 0x%08x%s%s sp 0x%08x)", tid, what, addr, r[15], pc_at.empty() ? "" : " ",
pc_at.c_str(), r[14], lr_at.empty() ? "" : " ", lr_at.c_str(), r[13]);
proc.exit_code = 128 + sig;
proc.exiting = true;
exit_now(proc.exit_code);
}
#define ARM32_READ(bits)                                                                 \
std::uint##bits##_t Thread::MemoryRead##bits(std::uint32_t vaddr) {                  \
if (!proc.mem.readable(vaddr, (bits) / 8)) {                                     \
data_abort("read" #bits " fault", vaddr, (bits) / 8, false);                 \
return 0;                                                                    \
}                                                                                \
std::uint##bits##_t v = 0;                                                       \
reach("read" #bits, vaddr, (bits) / 8, false, [&] { std::memcpy(&v, proc.mem.host(vaddr), sizeof v); }); \
return v;                                                                        \
}
#define ARM32_WRITE(bits)                                                                         \
void Thread::MemoryWrite##bits(std::uint32_t vaddr, std::uint##bits##_t value) {              \
if (!proc.mem.readable(vaddr, (bits) / 8)) return data_abort("write" #bits " fault", vaddr, (bits) / 8, true); \
reach("write" #bits, vaddr, (bits) / 8, true, [&] { std::memcpy(proc.mem.host(vaddr), &value, sizeof value); }); \
}                                                                                             \
bool Thread::MemoryWriteExclusive##bits(std::uint32_t vaddr, std::uint##bits##_t value,       \
std::uint##bits##_t expected) {                       \
if (!proc.mem.readable(vaddr, (bits) / 8)) {                                              \
data_abort("exclusive write fault", vaddr, (bits) / 8, true);                         \
return false;                                                                         \
}                                                                                         \
auto* p = reinterpret_cast<std::uint##bits##_t*>(proc.mem.host(vaddr));                   \
bool done = false;                                                                        \
reach("exclusive write", vaddr, (bits) / 8, true, [&] {                                   \
done = __atomic_compare_exchange_n(p, &expected, value, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); \
});                                                                                       \
return done;                                                                              \
}
ARM32_READ(8)
ARM32_READ(16)
ARM32_READ(32)
ARM32_READ(64)
ARM32_WRITE(8)
ARM32_WRITE(16)
ARM32_WRITE(32)
ARM32_WRITE(64)
#undef ARM32_READ
#undef ARM32_WRITE
bool Thread::IsReadOnlyMemory(std::uint32_t vaddr) {
if (!proc.mem.constant_code(vaddr, 8)) return false;
if (std::uint32_t word; !read_code(vaddr, word) || !read_code(vaddr + 4, word)) return false;
mark_page(g_folded, vaddr);
mark_page(g_folded, vaddr + 7);
return true;
}
std::optional<std::uint32_t> Thread::MemoryReadCode(std::uint32_t vaddr) {
if (!proc.mem.readable(vaddr, 4)) return std::nullopt;
mark_translated(vaddr);
std::uint32_t v;
if (!read_code(vaddr, v)) return std::nullopt;
return v;
}
void Thread::InterpreterFallback(std::uint32_t pc, std::size_t) {
fatal("instruction the JIT cannot translate", pc);
}
void Thread::CallSVC(std::uint32_t immediate) {
if (immediate && string_function(*this, immediate)) return;
auto& r = jit_->Regs();
std::uint32_t number = r[7];
if (number == kTrapReturn) {
returned_ = true;
halt();
return;
}
if (number >= kReentrantBase && number < kReentrantBase + kHostRange) {
if (!g_reentrant_fns[number - kReentrantBase]) fatal("unknown host function", number);
pending_host_ = number;
halt();
return;
}
if (number >= kHostBase && number < kHostBase + kHostRange) {
HostFn fn = g_host_fns[number - kHostBase];
if (!fn) fatal("unknown host function", number);
++n_host_calls;
mark_busy(kBusyHost | number);
std::uint64_t v = fn(*this);
busy.store(0, std::memory_order_relaxed);
r[0] = static_cast<std::uint32_t>(v);
r[1] = static_cast<std::uint32_t>(v >> 32);
return;
}
if (number > 0xf0f000 && number < 0xf10000) {
HostFn fn = find_other_fn(number);
if (!fn) fatal("unknown runtime trap", number);
std::uint64_t v = fn(*this);
r[0] = static_cast<std::uint32_t>(v);
r[1] = static_cast<std::uint32_t>(v >> 32);
return;
}
std::uint32_t first_arg = r[0];
++n_syscalls;
if (g_stats) note_syscall(number);
mark_busy(kBusySyscall | number);
call_skipped = false;
std::uint32_t result = do_syscall(*this, number);
busy.store(0, std::memory_order_relaxed);
r[0] = result;
if (number == 173 || number == 119) {
halt();
return;
}
if (!((pending.load() & ~sigmask) || (pending.load() & ((1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1)))))) return;
if (result == static_cast<std::uint32_t>(-EINTR)) {
Restart kind = restart_after_handler(number, r);
bool again = kind == Restart::kAlways || (call_skipped && !suspend_saved_mask);
std::uint64_t ready = pending.load() & ~sigmask;
if (!again && kind == Restart::kWithSaRestart && ready) {
int sig = __builtin_ctzll(ready) + 1;
std::lock_guard<std::mutex> g(proc.sig_lock);
again = proc.sigactions[sig].flags & kSaRestart;
}
if (again) {
r[0] = first_arg;
r[15] -= (jit_->Cpsr() & 0x20) ? 2 : 4;
}
}
if (deliver_signal()) halt();
}
void Thread::ExceptionRaised(std::uint32_t pc, Dynarmic::A32::Exception exception) {
using E = Dynarmic::A32::Exception;
switch (exception) {
case E::NoExecuteFault: {
const auto gone = [this](gaddr at) {
std::uint32_t word;
return proc.mem.readable(at, 4) && !read_code(at, word);
};
if (gone(pc & ~3u) || gone((pc + 2) & ~3u)) {
if (raise_exception(SIGBUS, {2, {pc, 0, 0}}, pc)) break;
fatal("instruction fetch past the end of its file", pc, SIGBUS);
}
if (raise_exception(SIGSEGV, {1, {pc, 0, 0}}, pc)) break;
fatal("instruction fetch fault", pc);
}
case E::Breakpoint:
if (raise_exception(SIGTRAP, {1, {pc, 0, 0}}, pc)) break;
fatal("breakpoint", pc);
default: {
if (raise_exception(SIGILL, {1, {pc, 0, 0}}, pc)) break;
std::uint32_t word = proc.mem.readable(pc, 4) ? *proc.mem.ptr<std::uint32_t>(pc) : 0;
log("arm32: undefined instruction %08x (thumb %d)", word, (jit_->Cpsr() >> 5) & 1);
fatal("undefined instruction", pc);
}
}
halt();
}
}
