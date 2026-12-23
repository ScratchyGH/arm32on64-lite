#pragma once
#include "runtime.h"
#include <condition_variable>
#include <optional>
#include <pthread.h>
#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/A32/config.h>
#include <dynarmic/interface/A32/coprocessor.h>
#include <dynarmic/interface/A32/shared_blocks.h>
#include <dynarmic/interface/exclusive_monitor.h>
namespace arm32 {
constexpr std::uint32_t kTrapReturn = 0x00f0f000;
constexpr std::uint32_t kHostBase = 0x00100000;
constexpr std::uint32_t kReentrantBase = 0x00200000;
constexpr std::uint32_t kHostRange = 0x00010000;
class Thread;
using HostFn = std::uint64_t (*)(Thread&);
void register_host_fn(std::uint32_t number, HostFn fn);
class Thread final : public Dynarmic::A32::UserCallbacks {
public:
Thread(Process& proc, int tid, std::size_t processor_id);
~Thread() override;
static Thread* start(Process& proc, int tid);
static void end(Thread* t);
void publish();
void run();
std::uint64_t call(gaddr fn, const std::uint32_t* args, std::size_t count);
std::uint64_t call(gaddr fn, std::initializer_list<std::uint32_t> args) { return call(fn, args.begin(), args.size()); }
std::uint32_t arg(unsigned i);
std::uint32_t call_reg(unsigned n);
void enter_guest();
void leave_guest();
void wake_detached();
bool attached() const { return guest_owner_.load() != 0; }
bool signal_ready() const;
bool parked = false;
static constexpr std::uint32_t kBusySyscall = 0x80000000, kBusyHost = 0x40000000;
std::atomic<std::uint32_t> busy{0};
std::array<std::uint32_t, 6> busy_args{};
std::uint64_t n_syscalls = 0, n_host_calls = 0, n_native_calls = 0;
std::array<std::uint32_t, 16>& regs() { return jit_->Regs(); }
Dynarmic::A32::Jit& jit() { return *jit_; }
void halt() { jit_->HaltExecution(); }
void queue_invalidation(gaddr start, std::uint32_t length, bool all = false);
Process& proc;
int tid;
std::uint32_t tls = 0;
std::uint32_t tls_rw = 0;
gaddr clear_child_tid = 0;
std::uint64_t sigmask = 0;
gaddr altstack_sp = 0;
std::uint32_t altstack_size = 0;
std::uint32_t altstack_state(gaddr sp) const {
if (!altstack_size) return 2;
return sp - altstack_sp < altstack_size ? 1   : 0;
}
bool exited = false;
pthread_t host_thread = pthread_self();
std::atomic<std::uint64_t> pending{0};
std::atomic<std::uint64_t> from_timer{0}, from_thread{0};
std::optional<SigInfo> take_signal(int sig);
std::optional<std::uint64_t> suspend_saved_mask;
bool call_skipped = false;
std::mutex wait_lock;
std::condition_variable wait_cv;
bool deliver_signal();
bool raise_exception(int sig, const SigInfo& info, gaddr pc);
void enter_handler(int sig, const Process::SigAction& act, const SigInfo& info);
std::uint32_t sigreturn();
std::optional<std::uint32_t> MemoryReadCode(std::uint32_t vaddr) override;
std::uint8_t MemoryRead8(std::uint32_t vaddr) override;
std::uint16_t MemoryRead16(std::uint32_t vaddr) override;
std::uint32_t MemoryRead32(std::uint32_t vaddr) override;
std::uint64_t MemoryRead64(std::uint32_t vaddr) override;
void MemoryWrite8(std::uint32_t vaddr, std::uint8_t value) override;
void MemoryWrite16(std::uint32_t vaddr, std::uint16_t value) override;
void MemoryWrite32(std::uint32_t vaddr, std::uint32_t value) override;
void MemoryWrite64(std::uint32_t vaddr, std::uint64_t value) override;
bool MemoryWriteExclusive8(std::uint32_t vaddr, std::uint8_t value, std::uint8_t expected) override;
bool MemoryWriteExclusive16(std::uint32_t vaddr, std::uint16_t value, std::uint16_t expected) override;
bool MemoryWriteExclusive32(std::uint32_t vaddr, std::uint32_t value, std::uint32_t expected) override;
bool MemoryWriteExclusive64(std::uint32_t vaddr, std::uint64_t value, std::uint64_t expected) override;
void InterpreterFallback(std::uint32_t pc, std::size_t num_instructions) override;
bool IsReadOnlyMemory(std::uint32_t vaddr) override;
void CallSVC(std::uint32_t swi) override;
void ExceptionRaised(std::uint32_t pc, Dynarmic::A32::Exception exception) override;
void AddTicks(std::uint64_t) override {}
std::uint64_t GetTicksRemaining() override { return UINT64_MAX / 2; }
[[noreturn]] void fatal(const char* what, std::uint32_t addr, int sig = 11  );
private:
void renew(int tid);
void withdraw();
void data_abort(const char* kind, std::uint32_t vaddr, std::uint32_t size, bool store);
template <class F>
void reach(const char* kind, std::uint32_t vaddr, std::uint32_t size, bool store, F access);
bool read_code(gaddr vaddr, std::uint32_t& word) const;
void raise_data_abort();
struct DataAbort {
const char* kind;
gaddr address;
bool store;
bool gone;
};
std::optional<DataAbort> data_abort_;
void run_detached_handlers();
std::mutex guest_lock_;
std::atomic<int> guest_owner_{0};
int guest_depth_ = 0;
std::atomic<bool> helper_active_{false};
std::atomic<int> helpers_{0};
bool in_helper_ = false;
gaddr helper_frame_ = 0;
bool helper_done_ = false;
gaddr last_frame_ = 0;
void mark_busy(std::uint32_t what) {
auto& r = jit_->Regs();
busy_args = {r[0], r[1], r[2], r[3], r[4], r[5]};
busy.store(what, std::memory_order_relaxed);
}
void after_run();
void run_jit() {
apply_invalidations();
jit_->Run();
if (data_abort_) raise_data_abort();
}
void apply_invalidations();
std::mutex inval_lock_;
std::vector<std::pair<gaddr, std::uint32_t>> inval_queue_;
bool inval_all_ = false;
std::atomic<bool> inval_pending_{false};
std::uint32_t pending_host_ = 0;
bool returned_ = false;
std::unique_ptr<Dynarmic::A32::Jit> jit_;
std::size_t processor_id_;
};
Dynarmic::ExclusiveMonitor& exclusive_monitor();
void open_kept_blocks(const Process& proc, const std::string& dir, const std::string& name, bool check, bool merge_at_end = false);
void flush_kept_blocks();
std::string kept_blocks_key(const Process& proc, const std::string& build);
bool string_function(Thread& t, std::uint32_t number);
void invalidate_code(gaddr start, std::uint32_t length);
Thread* current_thread();
}
