#include "runtime.h"
#include <cerrno>
#include <csignal>
#include <map>
#include <memory>
#include <mutex>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <thread>
#include <unistd.h>
namespace arm32 {
namespace {
constexpr int kSigevSignal = 0, kSigevNone = 1, kSigevThreadId = 4;
struct GuestTimer {
int fd = -1;
int notify = kSigevSignal;
int signal = 0;
int tid = 0;
std::uint32_t value = 0;
std::uint32_t overrun = 0;
};
struct Timers {
std::mutex lock;
std::map<int, GuestTimer> by_id;
int next_id = 1;
int epoll = -1;
};
Timers& timers() {
static auto* t = new Timers;
return *t;
}
constexpr int kIntervalTimer = 0;
void wait_for_timers(Process* p, int epoll) {
pthread_setname_np(pthread_self(), "arm32 timers");
for (;;) {
epoll_event ev[8];
const int n = epoll_wait(epoll, ev, 8, -1);
for (int i = 0; i < n; ++i) {
const auto id = static_cast<int>(ev[i].data.u32);
GuestTimer fired;
{
std::lock_guard<std::mutex> l(timers().lock);
auto it = timers().by_id.find(id);
std::uint64_t times = 0;
if (it == timers().by_id.end() || read(it->second.fd, &times, sizeof times) != sizeof times) continue;
it->second.overrun = static_cast<std::uint32_t>(times - 1);
fired = it->second;
}
if (fired.notify == kSigevNone) continue;
const SigInfo info = id == kIntervalTimer ? SigInfo{0x80, {0, 0, 0}}
: SigInfo{-2, {static_cast<std::uint32_t>(id), fired.overrun, fired.value}};
p->send_signal(fired.tid, fired.signal, &info);
}
}
}
int set_or_tell(int fd, int flags, const itimerspec* now, itimerspec& before) {
itimerspec next{};
if (now) next = *now;
if (next.it_value.tv_sec == 0 && next.it_value.tv_nsec == 0) next.it_interval = {};
if ((now ? timerfd_settime(fd, flags, &next, &before) : timerfd_gettime(fd, &before)) < 0) return -errno;
const bool repeats = before.it_interval.tv_sec != 0 || before.it_interval.tv_nsec != 0;
if (repeats && before.it_value.tv_sec == 0 && before.it_value.tv_nsec == 0) before.it_value.tv_nsec = 1000;
return 0;
}
int add_timer(Process& p, int id, int clock, GuestTimer timer) {
Timers& all = timers();
if (all.epoll < 0) {
const int epoll = epoll_create1(EPOLL_CLOEXEC);
if (epoll < 0) return -errno;
try {
std::thread(wait_for_timers, &p, epoll).detach();
} catch (const std::system_error& e) {
log("arm32: no thread for the guest's timers: %s", e.what());
close(epoll);
return -EAGAIN;
}
all.epoll = epoll;
}
timer.fd = timerfd_create(clock, TFD_NONBLOCK | TFD_CLOEXEC);
if (timer.fd < 0) return -errno;
epoll_event ev{};
ev.events = EPOLLIN;
ev.data.u32 = static_cast<std::uint32_t>(id);
all.by_id[id] = timer;
if (epoll_ctl(all.epoll, EPOLL_CTL_ADD, timer.fd, &ev) < 0) {
const int e = errno;
close(timer.fd);
all.by_id.erase(id);
return -e;
}
return 0;
}
}
int guest_timer_create(Process& p, int clock, const GuestSigevent* event, int& id) {
Timers& all = timers();
std::lock_guard<std::mutex> l(all.lock);
id = all.next_id;
GuestTimer timer;
if (event) {
timer.notify = event->notify;
timer.signal = event->signal;
timer.value = event->value;
if (timer.notify == kSigevThreadId) timer.tid = event->tid;
else if (timer.notify != kSigevSignal && timer.notify != kSigevNone) return -EINVAL;
if (timer.notify != kSigevNone && (timer.signal < 1 || timer.signal > 64)) return -EINVAL;
} else {
timer.signal = SIGALRM;
timer.value = static_cast<std::uint32_t>(id);
}
const int r = add_timer(p, id, clock, timer);
if (r == 0) ++all.next_id;
return r;
}
int guest_timer_set(int id, int flags, const itimerspec& now, itimerspec& before) {
Timers& all = timers();
std::lock_guard<std::mutex> l(all.lock);
auto it = all.by_id.find(id);
if (it == all.by_id.end()) return -EINVAL;
return set_or_tell(it->second.fd, flags & TFD_TIMER_ABSTIME, &now, before);
}
int guest_timer_get(int id, itimerspec& now) {
Timers& all = timers();
std::lock_guard<std::mutex> l(all.lock);
auto it = all.by_id.find(id);
if (it == all.by_id.end()) return -EINVAL;
return set_or_tell(it->second.fd, 0, nullptr, now);
}
int guest_timer_overrun(int id) {
Timers& all = timers();
std::lock_guard<std::mutex> l(all.lock);
auto it = all.by_id.find(id);
return it == all.by_id.end() ? -EINVAL : static_cast<int>(it->second.overrun);
}
int guest_timer_delete(Process& p, int id) {
Timers& all = timers();
GuestTimer gone;
{
std::lock_guard<std::mutex> l(all.lock);
auto it = all.by_id.find(id);
if (it == all.by_id.end()) return -EINVAL;
gone = it->second;
close(gone.fd);
all.by_id.erase(it);
}
if (gone.notify == kSigevThreadId) p.drop_timer_signal(gone.tid, gone.signal);
return 0;
}
int guest_interval_timer(Process& p, const itimerspec* now, itimerspec& before) {
Timers& all = timers();
std::lock_guard<std::mutex> l(all.lock);
if (!all.by_id.count(kIntervalTimer)) {
before = itimerspec{};
if (!now) return 0;
GuestTimer timer;
timer.signal = SIGALRM;
const int r = add_timer(p, kIntervalTimer, CLOCK_MONOTONIC, timer);
if (r < 0) return r;
}
return set_or_tell(all.by_id[kIntervalTimer].fd, 0, now, before);
}
}
