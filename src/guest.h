#pragma once
#include "thread.h"
#include <deque>
#include <thread>
namespace arm32 {
constexpr std::uint32_t kTrapReady = 0x00f0f001;
constexpr std::uint32_t kTrapNextRequest = 0x00f0f002;
constexpr std::uint32_t kTrapPark = 0x00f0f003;
constexpr std::uint32_t kTrapCreated = 0x00f0f004;
class Guest {
public:
static Guest& get();
bool start(const std::string& sysroot, const std::string& agent, std::vector<std::string> env, std::string& error);
Thread* try_current();
Thread& current();
void retire(Thread* t);
void (*thread_init)() = nullptr;
gaddr dlopen(const std::string& path, int flags);
gaddr dlsym(gaddr handle, const std::string& name);
std::string dlerror();
gaddr malloc(std::uint32_t size);
void free(gaddr p);
static std::uint64_t own_bytes();
gaddr strdup(const std::string& s);
Process proc;
struct Adoption {
int tid = 0;
std::uint32_t stack_pages = 0;
bool ready = false;
int error = 0;
std::array<std::uint32_t, 16> regs{};
std::array<std::uint32_t, 64> ext{};
std::uint32_t cpsr = 0, fpscr = 0, tls = 0, flags = 0;
std::uint64_t sigmask = 0;
gaddr ctid = 0;
};
std::atomic<Adoption*> adopting{nullptr};
std::atomic<int> agent_tid{0};
std::mutex adopt_lock;
std::condition_variable adopt_cv;
struct Request {
std::uint32_t kind;
Adoption* adoption;
};
std::mutex requests_lock;
std::condition_variable requests_cv;
std::deque<Request> requests;
struct Api {
gaddr dlopen = 0, dlsym = 0, dlerror = 0, dlclose = 0, malloc = 0, free = 0, pthread_exit = 0;
} api;
bool ready = false;
private:
std::thread main_;
};
}
