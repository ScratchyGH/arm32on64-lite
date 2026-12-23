#include "own_fds.h"
#include "thread.h"
#include "tzdata.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <elf.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <linux/random.h>
#include <linux/sockios.h>
#include <net/if.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/epoll.h>
#include <sys/file.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <mutex>
#include <string>
#include <set>
#include <netinet/in.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/sysmacros.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif
#include <sys/time.h>
#include <sys/timerfd.h>
#include <sys/times.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <type_traits>
#include <ucontext.h>
#include <unistd.h>
#include <utility>
namespace arm32 {
thread_local std::int64_t t_guest_sleep_ns = 0;
namespace {
struct Timespec32 {
std::int32_t tv_sec;
std::int32_t tv_nsec;
};
struct Timeval32 {
std::int32_t tv_sec;
std::int32_t tv_usec;
};
constexpr std::uint32_t kIfreqArm = 32;
static_assert(offsetof(ifreq, ifr_ifru) == 16 && sizeof(ifreq) >= kIfreqArm);
struct Iovec32 {
std::uint32_t base;
std::uint32_t len;
};
struct Stat64Arm {
std::uint64_t st_dev;
std::uint8_t pad0[4];
std::uint32_t st_ino_low;
std::uint32_t st_mode;
std::uint32_t st_nlink;
std::uint32_t st_uid;
std::uint32_t st_gid;
std::uint64_t st_rdev;
std::uint8_t pad3[4];
std::uint8_t pad4[4];
std::int64_t st_size;
std::uint32_t st_blksize;
std::uint8_t pad5[4];
std::uint64_t st_blocks;
std::uint32_t atime_s;
std::uint32_t atime_ns;
std::uint32_t mtime_s;
std::uint32_t mtime_ns;
std::uint32_t ctime_s;
std::uint32_t ctime_ns;
std::uint64_t st_ino;
};
static_assert(sizeof(Stat64Arm) == 104, "struct stat64 on ARM is 104 bytes");
static_assert(offsetof(Stat64Arm, st_size) == 48 && offsetof(Stat64Arm, st_blocks) == 64 && offsetof(Stat64Arm, st_ino) == 96);
struct __attribute__((packed, aligned(4))) Statfs64Arm {
std::uint32_t f_type;
std::uint32_t f_bsize;
std::uint64_t f_blocks;
std::uint64_t f_bfree;
std::uint64_t f_bavail;
std::uint64_t f_files;
std::uint64_t f_ffree;
std::int32_t f_fsid[2];
std::uint32_t f_namelen;
std::uint32_t f_frsize;
std::uint32_t f_flags;
std::uint32_t f_spare[4];
};
static_assert(sizeof(Statfs64Arm) == 84, "struct statfs64 on ARM EABI is packed to 84 bytes");
struct SigactionArm {
std::uint32_t handler;
std::uint32_t flags;
std::uint32_t restorer;
std::uint64_t mask;
} __attribute__((packed));
static_assert(sizeof(SigactionArm) == 20);
struct Rlimit32 {
std::uint32_t cur;
std::uint32_t max;
};
struct EpollEventArm {
std::uint32_t events;
std::uint32_t pad;
std::uint64_t data;
};
static_assert(sizeof(EpollEventArm) == 16);
struct MsghdrArm {
std::uint32_t name;
std::uint32_t namelen;
std::uint32_t iov;
std::uint32_t iovlen;
std::uint32_t control;
std::uint32_t controllen;
std::int32_t flags;
};
struct MmsghdrArm {
MsghdrArm hdr;
std::uint32_t len;
};
struct CmsghdrArm {
std::uint32_t len;
std::int32_t level;
std::int32_t type;
};
static_assert(sizeof(MsghdrArm) == 28 && sizeof(MmsghdrArm) == 32 && sizeof(CmsghdrArm) == 12);
struct Timespec64 {
std::int64_t tv_sec;
std::int64_t tv_nsec;
};
constexpr std::uint32_t kArmDirectory = 040000, kArmNofollow = 0100000, kArmDirect = 0200000, kArmLargefile = 0400000;
int open_flags_to_host(std::uint32_t f) {
int h = static_cast<int>(f & ~(kArmDirectory | kArmNofollow | kArmDirect | kArmLargefile));
if (f & kArmDirectory) h |= O_DIRECTORY;
if (f & kArmNofollow) h |= O_NOFOLLOW;
if (f & kArmDirect) h |= O_DIRECT;
return h;
}
std::uint32_t open_flags_to_arm(int h) {
std::uint32_t f = static_cast<std::uint32_t>(h & ~(O_DIRECTORY | O_NOFOLLOW | O_DIRECT | O_LARGEFILE));
if (h & O_DIRECTORY) f |= kArmDirectory;
if (h & O_NOFOLLOW) f |= kArmNofollow;
if (h & O_DIRECT) f |= kArmDirect;
return f | kArmLargefile;
}
std::uint32_t err(int e) { return static_cast<std::uint32_t>(-e); }
std::uint32_t res(long r) { return r < 0 ? err(errno) : static_cast<std::uint32_t>(r); }
struct IsysGate {
const std::atomic<std::uint64_t>* pending;
std::uint64_t blocked;
long nr;
};
static_assert(sizeof(std::atomic<std::uint64_t>) == 8 && std::atomic<std::uint64_t>::is_always_lock_free);
}
}
extern "C" std::intptr_t arm32_isys(std::intptr_t a0, std::intptr_t a1, std::intptr_t a2, std::intptr_t a3, std::intptr_t a4, std::intptr_t a5,
const arm32::IsysGate* gate);
extern "C" char arm32_isys_begin[], arm32_isys_end[], arm32_isys_cancel[];
constexpr std::intptr_t kCallSkipped = -513;
namespace arm32 {
namespace {
long blocking(Thread& t, bool restart, long nr, std::intptr_t a0 = 0, std::intptr_t a1 = 0, std::intptr_t a2 = 0, std::intptr_t a3 = 0,
std::intptr_t a4 = 0, std::intptr_t a5 = 0) {
for (;;) {
IsysGate gate{&t.pending, t.sigmask, nr};
std::atomic_thread_fence(std::memory_order_seq_cst);
std::intptr_t r = arm32_isys(a0, a1, a2, a3, a4, a5, &gate);
t.call_skipped = r == kCallSkipped;
if (t.call_skipped) r = -EINTR;
if (r == -EINTR && (restart || t.call_skipped) && !t.signal_ready()) continue;
if (r < 0 && r > -4096) {
errno = static_cast<int>(-r);
return -1;
}
return static_cast<long>(r);
}
}
constexpr bool kRestart = true, kNoRestart = false;
int begin_wait_mask(Thread& t, gaddr at, std::uint32_t size) {
if (!at) return 0;
if (size != sizeof(std::uint64_t)) return -EINVAL;
if (!t.proc.mem.readable(at, sizeof(std::uint64_t))) return -EFAULT;
std::uint64_t mask;
std::memcpy(&mask, t.proc.mem.host(at), sizeof mask);
t.suspend_saved_mask = t.sigmask;
t.sigmask = mask;
return 0;
}
void end_wait_mask(Thread& t, long rc) {
if (!t.suspend_saved_mask) return;
if (rc < 0 && errno == EINTR && t.signal_ready()) return;
t.sigmask = *t.suspend_saved_mask;
t.suspend_saved_mask.reset();
}
class GuestSleep {
public:
GuestSleep() { clock_gettime(CLOCK_MONOTONIC, &start_); }
~GuestSleep() {
timespec end{};
clock_gettime(CLOCK_MONOTONIC, &end);
t_guest_sleep_ns += (end.tv_sec - start_.tv_sec) * 1000000000LL + (end.tv_nsec - start_.tv_nsec);
}
GuestSleep(const GuestSleep&) = delete;
GuestSleep& operator=(const GuestSleep&) = delete;
private:
timespec start_{};
};
long sint(std::uint32_t v) { return static_cast<std::int32_t>(v); }
bool guest_str(Process& p, gaddr g, std::string& out, std::size_t max = PATH_MAX) {
out.clear();
if (!g) return false;
for (std::size_t i = 0; i < max; ++i) {
if (!p.mem.readable(g + static_cast<gaddr>(i), 1)) return false;
char c = static_cast<char>(*p.mem.host(g + static_cast<gaddr>(i)));
if (!c) return true;
out.push_back(c);
}
return false;
}
timespec to_host(const Timespec32& t) { return timespec{t.tv_sec, t.tv_nsec}; }
Timespec32 to_arm(const timespec& t) { return Timespec32{static_cast<std::int32_t>(t.tv_sec), static_cast<std::int32_t>(t.tv_nsec)}; }
void put_stat(Process& p, gaddr dst, const struct stat& st) {
Stat64Arm a{};
a.st_dev = st.st_dev;
a.st_ino_low = static_cast<std::uint32_t>(st.st_ino);
a.st_mode = st.st_mode;
a.st_nlink = static_cast<std::uint32_t>(st.st_nlink);
a.st_uid = st.st_uid;
a.st_gid = st.st_gid;
a.st_rdev = st.st_rdev;
a.st_size = st.st_size;
a.st_blksize = static_cast<std::uint32_t>(st.st_blksize);
a.st_blocks = static_cast<std::uint64_t>(st.st_blocks);
a.atime_s = static_cast<std::uint32_t>(st.st_atim.tv_sec);
a.atime_ns = static_cast<std::uint32_t>(st.st_atim.tv_nsec);
a.mtime_s = static_cast<std::uint32_t>(st.st_mtim.tv_sec);
a.mtime_ns = static_cast<std::uint32_t>(st.st_mtim.tv_nsec);
a.ctime_s = static_cast<std::uint32_t>(st.st_ctim.tv_sec);
a.ctime_ns = static_cast<std::uint32_t>(st.st_ctim.tv_nsec);
a.st_ino = st.st_ino;
std::memcpy(p.mem.host(dst), &a, sizeof a);
}
void put_statfs(Process& p, gaddr dst, const struct statfs& s) {
Statfs64Arm a{};
a.f_type = static_cast<std::uint32_t>(s.f_type);
a.f_bsize = static_cast<std::uint32_t>(s.f_bsize);
a.f_blocks = s.f_blocks;
a.f_bfree = s.f_bfree;
a.f_bavail = s.f_bavail;
a.f_files = s.f_files;
a.f_ffree = s.f_ffree;
std::memcpy(a.f_fsid, &s.f_fsid, sizeof a.f_fsid);
a.f_namelen = static_cast<std::uint32_t>(s.f_namelen);
a.f_frsize = static_cast<std::uint32_t>(s.f_frsize);
a.f_flags = static_cast<std::uint32_t>(s.f_flags);
std::memcpy(p.mem.host(dst), &a, sizeof a);
}
bool get_iovecs(Process& p, gaddr iov, std::uint32_t count, std::vector<iovec>& out) {
if (count > IOV_MAX || !p.mem.readable(iov, count * sizeof(Iovec32))) return false;
out.resize(count);
for (std::uint32_t i = 0; i < count; ++i) {
Iovec32 v;
std::memcpy(&v, p.mem.host(iov + i * sizeof(Iovec32)), sizeof v);
out[i].iov_base = p.mem.host(v.base);
out[i].iov_len = v.len;
}
return true;
}
bool cut_to_readable(Process& p, std::vector<iovec>& list) {
std::size_t before = 0;
for (std::size_t i = 0; i < list.size(); ++i) {
const gaddr from = p.mem.guest(list[i].iov_base);
std::uint64_t reached = 0;
while (reached < list[i].iov_len && p.mem.readable(static_cast<gaddr>(from + reached), 1)) reached = page_up(from + reached + 1) - from;
if (reached < list[i].iov_len) {
list[i].iov_len = reached;
list.resize(i + 1);
return before + reached > 0;
}
before += list[i].iov_len;
}
return true;
}
bool control_to_host(Process& p, gaddr at, std::uint32_t size, std::vector<std::uint64_t>& out, std::size_t& out_size) {
if (!p.mem.readable(at, size)) return false;
out.assign((std::size_t{size} * 2 + CMSG_SPACE(0)) / 8 + 1, 0);
auto* to = reinterpret_cast<std::uint8_t*>(out.data());
out_size = 0;
for (std::uint32_t i = 0; size - i >= sizeof(CmsghdrArm);) {
CmsghdrArm g;
std::memcpy(&g, p.mem.host(at + i), sizeof g);
if (g.len < sizeof g || g.len > size - i) return false;
const std::size_t data = g.len - sizeof g;
cmsghdr h{};
h.cmsg_len = CMSG_LEN(data);
h.cmsg_level = g.level;
h.cmsg_type = g.type;
std::memcpy(to + out_size, &h, sizeof h);
std::memcpy(to + out_size + CMSG_LEN(0), p.mem.host(at + i + sizeof g), data);
out_size += CMSG_SPACE(data);
const std::uint32_t step = (g.len + 3) & ~3u;
if (step >= size - i) break;
i += step;
}
return true;
}
std::uint32_t control_to_guest(Process& p, msghdr& h, gaddr at, std::uint32_t size) {
std::uint32_t used = 0;
bool full = false;
for (cmsghdr* c = CMSG_FIRSTHDR(&h); c; c = CMSG_NXTHDR(&h, c)) {
std::vector<std::uint8_t> data(CMSG_DATA(c), CMSG_DATA(c) + (c->cmsg_len - CMSG_LEN(0)));
if (c->cmsg_level == SOL_SOCKET && (c->cmsg_type == SO_TIMESTAMP || c->cmsg_type == SO_TIMESTAMPNS || c->cmsg_type == SO_TIMESTAMPING)) {
for (std::size_t k = 0; k < data.size() / 8; ++k) std::memmove(&data[k * 4], &data[k * 8], 4);
data.resize(data.size() / 2);
}
const std::uint32_t room = full ? 0 : size - used;
const std::size_t fits = room > sizeof(CmsghdrArm) ? std::min<std::size_t>(data.size(), room - sizeof(CmsghdrArm)) : 0;
if (fits < data.size()) {
h.msg_flags |= MSG_CTRUNC;
if (c->cmsg_level == SOL_SOCKET && (c->cmsg_type == SCM_RIGHTS || c->cmsg_type == 4)) {
for (std::size_t k = fits / 4; k < data.size() / 4; ++k) {
int fd;
std::memcpy(&fd, &data[k * 4], sizeof fd);
close(fd);
}
}
}
if (room < sizeof(CmsghdrArm)) {
h.msg_flags |= MSG_CTRUNC;
full = true;
continue;
}
const CmsghdrArm g{static_cast<std::uint32_t>(sizeof(CmsghdrArm) + fits), c->cmsg_level, c->cmsg_type};
std::memcpy(p.mem.host(at + used), &g, sizeof g);
if (fits) std::memcpy(p.mem.host(at + used + sizeof g), data.data(), fits);
used += std::min<std::uint32_t>((g.len + 3) & ~3u, room);
}
return used;
}
long guest_message(Thread& t, std::uint32_t nr, int fd, gaddr at, int flags) {
Process& p = t.proc;
Memory& m = p.mem;
auto fail = [](int e) { errno = e; return -1L; };
if (!at || !m.readable(at, sizeof(MsghdrArm))) return fail(EFAULT);
MsghdrArm g;
std::memcpy(&g, m.host(at), sizeof g);
std::vector<iovec> v;
if (!get_iovecs(p, g.iov, g.iovlen, v)) return fail(EFAULT);
msghdr h{};
h.msg_name = g.name ? m.host(g.name) : nullptr;
h.msg_namelen = g.namelen;
h.msg_iov = v.data();
h.msg_iovlen = v.size();
std::vector<std::uint64_t> control;
if (g.controllen) {
if (g.controllen > 1 << 20) return fail(ENOBUFS);
if (!g.control || !m.readable(g.control, g.controllen)) return fail(EFAULT);
std::size_t size;
if (nr == 296) {
if (!control_to_host(p, g.control, g.controllen, control, size)) return fail(EINVAL);
} else {
size = std::size_t{g.controllen} * 2 + CMSG_SPACE(0);
control.assign(size / 8 + 1, 0);
}
h.msg_control = control.data();
h.msg_controllen = size;
}
long n = blocking(t, kRestart, nr == 296 ? __NR_sendmsg : __NR_recvmsg, fd, reinterpret_cast<std::intptr_t>(&h), flags);
if (n < 0 || nr == 296) return n;
if (h.msg_controllen) h.msg_controllen = CMSG_ALIGN(h.msg_controllen);
g.controllen =g.controllen ? control_to_guest(p, h, g.control, g.controllen) : 0;
g.namelen = h.msg_namelen;
g.flags = h.msg_flags;
std::memcpy(m.host(at), &g, sizeof g);
return n;
}
int text_fd(const std::string& text, int flags) {
int fd = static_cast<int>(syscall(__NR_memfd_create, "arm32-proc", (flags & O_CLOEXEC) ? 1u : 0u));
if (fd < 0) return -1;
std::size_t done = 0;
while (done < text.size()) {
ssize_t n = write(fd, text.data() + done, text.size() - done);
if (n <= 0) break;
done += static_cast<std::size_t>(n);
}
lseek(fd, 0, SEEK_SET);
return fd;
}
std::string statm_text() {
long size = 0, resident = 0, file = 0, shared = 0, text = 0, data = 0, stack = 0;
const std::pair<const char*, long*> wanted[] = {{"VmSize:", &size}, {"VmRSS:", &resident}, {"RssFile:", &file}, {"RssShmem:", &shared},
{"VmExe:", &text}, {"VmData:", &data}, {"VmStk:", &stack}};
if (FILE* f = std::fopen("/proc/self/status", "re")) {
char line[256];
while (std::fgets(line, sizeof line, f)) {
for (const auto& [name, value] : wanted) {
const std::size_t n = std::strlen(name);
if (std::strncmp(line, name, n) == 0) *value = std::strtol(line + n, nullptr, 10) / 4;
}
}
std::fclose(f);
}
char out[160];
std::snprintf(out, sizeof out, "%ld %ld %ld %ld 0 %ld 0\n", size, resident, file + shared, text, data + stack);
return out;
}
long guest_cpus(const Process& p) {
long cpus = sysconf(_SC_NPROCESSORS_CONF);
return p.max_cpus > 0 && p.max_cpus < cpus ? p.max_cpus : cpus;
}
std::string cpuinfo_text(const Process& p) {
std::string out;
long cpus = guest_cpus(p);
for (long i = 0; i < cpus; ++i) {
out += "processor\t: " + std::to_string(i) + "\n";
out += "model name\t: ARMv7 Processor rev 1 (v7l)\n";
out += "BogoMIPS\t: 38.40\n";
out += "Features\t: half thumb fastmult vfp edsp neon vfpv3 tls vfpv4 idiva idivt vfpd32 lpae evtstrm\n";
out += "CPU implementer\t: 0x41\nCPU architecture: 7\nCPU variant\t: 0x0\nCPU part\t: 0xc0f\nCPU revision\t: 1\n\n";
}
out += "Hardware\t: arm32 runtime\nRevision\t: 0000\nSerial\t\t: 0000000000000000\n";
return out;
}
bool is_own_pid(const Process& p, int pid) {
int guest = p.guest_pid.load();
return pid == getpid() || (guest && pid == guest);
}
struct MappedHeaders {
gaddr at = 0;
std::uint32_t length = 0;
std::uint64_t offset = 0;
};
std::optional<std::uint64_t> library_lead(const Memory& m, const MappedHeaders& headers, std::uint32_t length) {
const std::uint64_t host_page = m.host_page();
if (host_page == kPageSize || headers.length < sizeof(Elf32_Ehdr) || !m.readable(headers.at, headers.length)) return std::nullopt;
const auto* eh = m.ptr<Elf32_Ehdr>(headers.at);
if (std::memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS32 || eh->e_phentsize != sizeof(Elf32_Phdr) ||
std::uint64_t{eh->e_phoff} + std::uint64_t{eh->e_phnum} * sizeof(Elf32_Phdr) > page_up(headers.length)) {
return std::nullopt;
}
std::vector<Elf32_Phdr> segments(eh->e_phnum);
std::memcpy(segments.data(), m.host(headers.at + eh->e_phoff), segments.size() * sizeof(Elf32_Phdr));
std::erase_if(segments, [](const Elf32_Phdr& s) { return s.p_type != PT_LOAD; });
std::uint64_t low = UINT64_MAX, high = 0;
for (const Elf32_Phdr& s : segments) {
low = std::min<std::uint64_t>(low, page_down(s.p_vaddr));
high = std::max(high, page_up(std::uint64_t{s.p_vaddr} + s.p_memsz));
}
if (segments.empty() || high - low != page_up(length)) return std::nullopt;
std::uint64_t best = 0, most = 0;
for (std::uint64_t lead = 0; lead < host_page; lead += kPageSize) {
std::uint64_t bytes = 0;
for (const Elf32_Phdr& s : segments) {
const std::uint64_t from = lead + page_down(s.p_vaddr) - low, to = lead + page_up(std::uint64_t{s.p_vaddr} + s.p_filesz) - low;
if (from % host_page != (headers.offset + page_down(s.p_offset)) % host_page) continue;
const std::uint64_t first = (from + host_page - 1) / host_page * host_page, last = to / host_page * host_page;
if (first < last) bytes += last - first;
}
if (bytes > most) best = lead, most = bytes;
}
return best;
}
template <class Map>
std::int64_t with_room(Process& p, bool anywhere, Map map) {
const std::int64_t at = map();
return at == -ENOMEM && anywhere && p.make_room && p.make_room() ? map() : at;
}
bool is_self_proc(const Process& p, const std::string& path, const char* leaf) {
std::string pid = "/proc/" + std::to_string(getpid()) + "/";
std::string guest_pid = "/proc/" + std::to_string(p.guest_pid.load()) + "/";
std::string rest;
if (path.rfind("/proc/self/", 0) == 0) rest = path.substr(11);
else if (path.rfind(pid, 0) == 0) rest = path.substr(pid.size());
else if (p.guest_pid.load() && path.rfind(guest_pid, 0) == 0) rest = path.substr(guest_pid.size());
else if (path.rfind("/proc/thread-self/", 0) == 0) rest = path.substr(18);
else return false;
if (rest == leaf) return true;
if (rest.rfind("task/", 0) == 0) {
auto slash = rest.find('/', 5);
return slash != std::string::npos && rest.substr(slash + 1) == leaf;
}
return false;
}
struct OldStatArm {
std::uint32_t st_dev, st_ino;
std::uint16_t st_mode, st_nlink, st_uid, st_gid;
std::uint32_t st_rdev, st_size, st_blksize, st_blocks;
std::uint32_t atime_s, atime_ns, mtime_s, mtime_ns, ctime_s, ctime_ns;
std::uint32_t unused[2];
};
static_assert(sizeof(OldStatArm) == 64, "struct stat on ARM is 64 bytes");
int put_old_stat(Process& p, gaddr dst, const struct stat& st) {
if (st.st_ino > 0xffffffffull || st.st_size > 0x7fffffffll) return -EOVERFLOW;
auto id16 = [](unsigned id) { return static_cast<std::uint16_t>(id > 0xffff ? 65534 : id); };
OldStatArm a{};
a.st_dev = static_cast<std::uint32_t>(st.st_dev);
a.st_ino = static_cast<std::uint32_t>(st.st_ino);
a.st_mode = static_cast<std::uint16_t>(st.st_mode);
a.st_nlink = static_cast<std::uint16_t>(std::min<std::uint64_t>(st.st_nlink, 0xffff));
a.st_uid = id16(st.st_uid);
a.st_gid = id16(st.st_gid);
a.st_rdev = static_cast<std::uint32_t>(st.st_rdev);
a.st_size = static_cast<std::uint32_t>(st.st_size);
a.st_blksize = static_cast<std::uint32_t>(st.st_blksize);
a.st_blocks = static_cast<std::uint32_t>(st.st_blocks);
a.atime_s = static_cast<std::uint32_t>(st.st_atim.tv_sec);
a.atime_ns = static_cast<std::uint32_t>(st.st_atim.tv_nsec);
a.mtime_s = static_cast<std::uint32_t>(st.st_mtim.tv_sec);
a.mtime_ns = static_cast<std::uint32_t>(st.st_mtim.tv_nsec);
a.ctime_s = static_cast<std::uint32_t>(st.st_ctim.tv_sec);
a.ctime_ns = static_cast<std::uint32_t>(st.st_ctim.tv_nsec);
std::memcpy(p.mem.host(dst), &a, sizeof a);
return 0;
}
struct Flock32 {
std::int16_t type, whence;
std::int32_t start, len, pid;
};
static_assert(sizeof(Flock32) == 16);
class PropArea {
public:
PropArea() : data_(kBtSize, 0) {}
void add(const std::string& name, const std::string& value) {
if (name.empty() || value.empty()) return;
std::uint32_t node = 0;
for (std::size_t start = 0;;) {
std::size_t dot = name.find('.', start);
std::string token = name.substr(start, dot == std::string::npos ? std::string::npos : dot - start);
if (token.empty() || token.size() > 255) return;
node = child(node, token);
if (dot == std::string::npos) break;
start = dot + 1;
}
if (get(node + kBtProp)) return;
std::string v = value.substr(0, kValueMax - 1);
std::uint32_t info = alloc(4 + kValueMax + name.size() + 1);
set(info, static_cast<std::uint32_t>(v.size()) << 24);
std::memcpy(data_.data() + info + 4, v.data(), v.size());
std::memcpy(data_.data() + info + 4 + kValueMax, name.data(), name.size());
set(node + kBtProp, info);
}
std::vector<std::uint8_t> file() const {
std::vector<std::uint8_t> out(128, 0);
auto put = [&](std::size_t at, std::uint32_t v) { std::memcpy(out.data() + at, &v, 4); };
put(0, static_cast<std::uint32_t>(data_.size()));
put(8, 0x504f5250);
put(12, 0xfc6ed0ab);
out.insert(out.end(), data_.begin(), data_.end());
return out;
}
private:
static constexpr std::uint32_t kBtProp = 4, kBtLeft = 8, kBtRight = 12, kBtChildren = 16, kBtSize = 20;
static constexpr std::size_t kValueMax = 92;
std::uint32_t get(std::uint32_t at) const {
std::uint32_t v;
std::memcpy(&v, data_.data() + at, 4);
return v;
}
void set(std::uint32_t at, std::uint32_t v) { std::memcpy(data_.data() + at, &v, 4); }
std::uint32_t alloc(std::size_t size) {
auto at = static_cast<std::uint32_t>(data_.size());
data_.resize(data_.size() + ((size + 3) & ~std::size_t{3}), 0);
return at;
}
std::uint32_t child(std::uint32_t parent, const std::string& token) {
std::uint32_t link = parent + kBtChildren;
for (;;) {
std::uint32_t cur = get(link);
if (!cur) {
std::uint32_t n = alloc(kBtSize + token.size() + 1);
data_[n] = static_cast<std::uint8_t>(token.size());
std::memcpy(data_.data() + n + kBtSize, token.data(), token.size());
set(link, n);
return n;
}
std::size_t len = data_[cur];
int c = token.size() < len ? -1 : token.size() > len ? 1
: std::strncmp(token.c_str(), reinterpret_cast<const char*>(data_.data() + cur + kBtSize), len);
if (c == 0) return cur;
link = cur + (c < 0 ? kBtLeft : kBtRight);
}
}
std::vector<std::uint8_t> data_;
};
#ifndef __ANDROID__
std::string host_time_zone() {
auto zone_of = [](std::string s) {
if (!s.empty() && s[0] == ':') s.erase(0, 1);
std::size_t at = s.rfind("zoneinfo/");
if (at != std::string::npos) s.erase(0, at + 9);
s.erase(std::find_if(s.begin(), s.end(), [](char c) { return c == '\n' || c == '\r' || c == ' ' || c == '\t'; }), s.end());
return s;
};
if (const char* tz = std::getenv("TZ"); tz && *tz) return zone_of(tz);
int fd = open("/etc/timezone", O_RDONLY | O_CLOEXEC);
if (fd >= 0) {
char line[128];
ssize_t n = read(fd, line, sizeof line);
close(fd);
if (n > 0) {
std::string zone = zone_of(std::string(line, static_cast<std::size_t>(n)));
if (!zone.empty()) return zone;
}
}
char link[PATH_MAX];
ssize_t n = readlink("/etc/localtime", link, sizeof link);
if (n > 0) return zone_of(std::string(link, static_cast<std::size_t>(n)));
return "";
}
#endif
struct Properties {
int fd = -1;
dev_t dev = 0;
ino_t ino = 0;
};
const Properties& properties() {
static const Properties props = [] {
PropArea area;
area.add("ro.product.cpu.abi", "armeabi-v7a");
area.add("ro.product.cpu.abi2", "armeabi");
area.add("ro.product.cpu.abilist", "armeabi-v7a,armeabi");
area.add("ro.product.cpu.abilist32", "armeabi-v7a,armeabi");
static const char* const kHost[] = {
"ro.build.version.sdk", "ro.build.version.release", "ro.build.version.incremental", "ro.build.version.codename",
"ro.build.version.security_patch", "ro.build.id", "ro.build.display.id", "ro.build.fingerprint", "ro.build.type",
"ro.build.tags", "ro.build.date.utc", "ro.product.model", "ro.product.brand", "ro.product.manufacturer",
"ro.product.name", "ro.product.device", "ro.product.board", "ro.board.platform", "ro.hardware", "ro.boot.hardware",
"ro.revision", "ro.product.locale", "ro.opengles.version", "ro.sf.lcd_density", "ro.config.low_ram", "ro.kernel.qemu",
"ro.debuggable", "ro.secure", "persist.sys.timezone", "persist.sys.locale", "dalvik.vm.heapsize",
"dalvik.vm.heapgrowthlimit", "gsm.sim.operator.iso-country", "gsm.operator.iso-country",
};
#ifdef __ANDROID__
for (const char* key : kHost) {
char value[PROP_VALUE_MAX] = "";
if (__system_property_get(key, value) > 0) area.add(key, value);
}
#else
(void)kHost;
static const char* const kLinuxHost[][2] = {
{"ro.build.version.sdk", "28"}, {"ro.build.version.release", "9"}, {"ro.build.version.codename", "REL"},
{"ro.build.type", "user"}, {"ro.build.tags", "release-keys"}, {"ro.product.model", "generic"},
{"ro.product.brand", "generic"}, {"ro.product.manufacturer", "generic"}, {"ro.product.name", "generic"},
{"ro.product.device", "generic"}, {"ro.hardware", "generic"}, {"ro.opengles.version", "196610"},
{"ro.sf.lcd_density", "320"}, {"ro.debuggable", "0"}, {"ro.secure", "1"}, {"ro.kernel.qemu", "0"},
{"dalvik.vm.heapsize", "512m"},
};
for (const auto& kv : kLinuxHost) area.add(kv[0], kv[1]);
if (std::string zone = host_time_zone(); !zone.empty() && zone.size() < 92) area.add("persist.sys.timezone", zone);
#endif
Properties p;
std::vector<std::uint8_t> bytes = area.file();
int fd = static_cast<int>(syscall(__NR_memfd_create, "arm32-properties", 3u  ));
if (fd < 0) return p;
std::size_t done = 0;
while (done < bytes.size()) {
ssize_t n = write(fd, bytes.data() + done, bytes.size() - done);
if (n <= 0) break;
done += static_cast<std::size_t>(n);
}
struct stat st {};
if (done != bytes.size() || fstat(fd, &st) != 0) {
close(fd);
return p;
}
fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK);
p.fd = fd;
p.dev = st.st_dev;
p.ino = st.st_ino;
return p;
}();
return props;
}
void property_owner(struct stat& st) {
const Properties& p = properties();
if (p.fd >= 0 && st.st_dev == p.dev && st.st_ino == p.ino) {
st.st_uid = 0;
st.st_gid = 0;
st.st_mode = S_IFREG | 0444;
}
}
struct CloneStart {
Process* proc;
CloneState state;
std::mutex lock;
std::condition_variable ready;
int tid = 0;
};
void* clone_main(void* arg) {
auto* cs = static_cast<CloneStart*>(arg);
Process& proc = *cs->proc;
int tid = static_cast<int>(gettid());
Thread* t = Thread::start(proc, tid);
if (!t) {
std::lock_guard<std::mutex> g(cs->lock);
cs->tid = -EAGAIN;
cs->ready.notify_one();
return nullptr;
}
const CloneState& st = cs->state;
t->regs() = st.regs;
t->regs()[0] = 0;
t->jit().ExtRegs() = st.ext;
t->jit().SetCpsr(st.cpsr);
t->jit().SetFpscr(st.fpscr);
t->tls = st.tls;
t->sigmask = st.sigmask;
if (st.flags & CLONE_CHILD_CLEARTID) t->clear_child_tid = st.ctid;
if (st.flags & CLONE_CHILD_SETTID) *proc.mem.ptr<std::int32_t>(st.ctid) = tid;
if (st.flags & CLONE_PARENT_SETTID) *proc.mem.ptr<std::int32_t>(st.ptid) = tid;
t->publish();
{
std::lock_guard<std::mutex> g(cs->lock);
cs->tid = tid;
cs->ready.notify_one();
}
t->run();
if (t->clear_child_tid) {
auto* word = proc.mem.ptr<std::int32_t>(t->clear_child_tid);
__atomic_store_n(word, 0, __ATOMIC_SEQ_CST);
syscall(__NR_futex, word, FUTEX_WAKE, INT_MAX, nullptr, nullptr, 0);
}
Thread::end(t);
return nullptr;
}
std::uint32_t do_clone(Thread& t) {
auto& r = t.regs();
std::uint32_t flags = r[0];
if (!(flags & CLONE_VM) || !(flags & CLONE_THREAD)) {
log("arm32: clone without CLONE_VM|CLONE_THREAD (flags %#x) is not supported", flags);
return err(ENOSYS);
}
auto cs = std::make_unique<CloneStart>();
cs->proc = &t.proc;
CloneState& st = cs->state;
st.regs = r;
if (r[1]) st.regs[13] = r[1];
st.ext = t.jit().ExtRegs();
st.cpsr = t.jit().Cpsr();
st.fpscr = t.jit().Fpscr();
st.tls = (flags & CLONE_SETTLS) ? r[3] : t.tls;
st.sigmask = t.sigmask;
st.flags = flags;
st.ptid = r[2];
st.ctid = r[4];
if (t.proc.clone_hook) {
if (int tid = t.proc.clone_hook(t.proc, st); tid > 0) {
if (flags & CLONE_PARENT_SETTID) *t.proc.mem.ptr<std::int32_t>(st.ptid) = tid;
if (flags & CLONE_CHILD_SETTID) *t.proc.mem.ptr<std::int32_t>(st.ctid) = tid;
return static_cast<std::uint32_t>(tid);
}
}
pthread_attr_t attr;
pthread_attr_init(&attr);
pthread_attr_setstacksize(&attr, 4 * 1024 * 1024);
pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
pthread_t h;
int e = pthread_create(&h, &attr, clone_main, cs.get());
pthread_attr_destroy(&attr);
if (e != 0) return err(e);
std::unique_lock<std::mutex> g(cs->lock);
cs->ready.wait(g, [&] { return cs->tid != 0; });
return static_cast<std::uint32_t>(cs->tid);
}
}
void install_interrupt_handler() {
struct sigaction sa {};
sa.sa_sigaction = [](int, siginfo_t*, void* context) {
auto* uc = static_cast<ucontext_t*>(context);
#if defined(__aarch64__)
auto& pc = uc->uc_mcontext.pc;
#else
auto& pc = uc->uc_mcontext.gregs[REG_RIP];
#endif
auto at = static_cast<std::uintptr_t>(pc);
if (at < reinterpret_cast<std::uintptr_t>(arm32_isys_begin) || at >= reinterpret_cast<std::uintptr_t>(arm32_isys_end)) return;
#if defined(__aarch64__)
const auto* gate = reinterpret_cast<const IsysGate*>(uc->uc_mcontext.regs[6]);
#else
const auto* gate = *reinterpret_cast<const IsysGate* const*>(static_cast<std::uintptr_t>(uc->uc_mcontext.gregs[REG_RSP]) + 8);
#endif
if (!(gate->pending->load() & ~gate->blocked)) return;
pc = static_cast<std::remove_reference_t<decltype(pc)>>(reinterpret_cast<std::uintptr_t>(arm32_isys_cancel));
};
sigemptyset(&sa.sa_mask);
sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
sigaction(kInterruptSignal, &sa, nullptr);
}
int Process::send_signal(int tid, int sig, const SigInfo* timer) {
const bool known = sig >= 1 && sig <= 64;
if (!tid && !known) return -EINVAL;
Thread* target = nullptr;
{
std::lock_guard<std::mutex> g(threads_lock);
if (tid) {
auto it = threads.find(tid);
if (it == threads.end()) return -ESRCH;
if (!known) return -EINVAL;
target = it->second;
} else {
for (auto& [id, t] : threads) {
if (!(t->sigmask & (1ull << (sig - 1)))) {
target = t;
break;
}
}
if (!target && !threads.empty()) target = threads.begin()->second;
if (!target) return -ESRCH;
}
{
std::lock_guard<std::mutex> s(sig_lock);
const SigAction& act = sigactions[sig];
bool ignored = act.handler == 1   ||
(act.handler == 0   && (sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH || sig == SIGCONT));
if (ignored && !(target->sigmask & (1ull << (sig - 1)))) return 0;
}
if (timer) {
{
std::lock_guard<std::mutex> s(sig_lock);
timer_signals[static_cast<std::size_t>(sig)] = *timer;
}
target->from_timer.fetch_or(1ull << (sig - 1));
} else {
target->from_thread.fetch_or(1ull << (sig - 1));
}
target->pending.fetch_or(1ull << (sig - 1));
if (g_stats) note_signal(sig);
if (g_trace) log("trace: %d sends %d to %d (mask %#llx)", static_cast<int>(gettid()), sig, target->tid, static_cast<unsigned long long>(target->sigmask));
target->halt();
{
std::lock_guard<std::mutex> w(target->wait_lock);
}
target->wait_cv.notify_all();
std::atomic_thread_fence(std::memory_order_seq_cst);
const std::uint64_t unblockable = (1ull << (SIGKILL - 1)) | (1ull << (SIGSTOP - 1));
const bool blocked = target->sigmask & (1ull << (sig - 1)) & ~unblockable;
if (target->tid != static_cast<int>(gettid()) && !blocked) {
if (target->attached()) pthread_kill(target->host_thread, kInterruptSignal);
else target->wake_detached();
}
}
return 0;
}
void Process::drop_timer_signal(int tid, int sig) {
const std::uint64_t bit = 1ull << (sig - 1);
std::lock_guard<std::mutex> g(threads_lock);
auto it = threads.find(tid);
if (it != threads.end()) it->second->from_timer.fetch_and(~bit);
}
constexpr const char* kGuestTzdata = "/system/usr/share/zoneinfo/tzdata";
static std::string tzdata_file(const Process& p) {
#ifdef __ANDROID__
(void)p;
static const std::string file = [] {
for (const char* f : {"/apex/com.android.tzdata/etc/tz/tzdata", "/apex/com.android.runtime/etc/tz/tzdata"})
if (access(f, R_OK) == 0) return std::string(f);
return std::string(kGuestTzdata);
}();
return file;
#else
return p.sysroot + "/usr/share/zoneinfo/tzdata";
#endif
}
static const std::string& made_tzdata(const Process& p) {
static const std::string made = [&] {
std::string file;
const int fd = open(tzdata_file(p).c_str(), O_RDONLY | O_CLOEXEC);
if (fd < 0) return file;
struct stat st;
if (fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size < (16 << 20)) {
file.resize(static_cast<std::size_t>(st.st_size));
std::size_t have = 0;
while (have < file.size()) {
const ssize_t n = pread(fd, file.data() + have, file.size() - have, static_cast<off_t>(have));
if (n <= 0) break;
have += static_cast<std::size_t>(n);
}
file.resize(have);
}
close(fd);
return with_short_times(file);
}();
return made;
}
static std::string single_slashes(const std::string& given) {
if (given.find("//") == std::string::npos) return given;
std::string path;
path.reserve(given.size());
for (char c : given)
if (c != '/' || path.empty() || path.back() != '/') path += c;
return path;
}
std::string Process::host_path(const std::string& given) const {
const std::string path = single_slashes(given);
if (path == kGuestTzdata) return tzdata_file(*this);
if (path_hook) return path_hook(path);
if (path.rfind("/system/lib/", 0) == 0) return sysroot + "/lib/" + path.substr(12);
if (path == "/system/bin/linker") return sysroot + "/bin/linker";
if (path.rfind("/vendor/lib/", 0) == 0) return sysroot + "/vendor-lib/" + path.substr(12);
return path;
}
std::string Process::host_contents(const std::string& given, bool follow) const {
const std::string host = host_path(given);
return content_hook && !host.empty() && host[0] == '/' ? content_hook(host, follow) : host;
}
const sockaddr* unix_address(const Process& p, const sockaddr* a, socklen_t& len, sockaddr_un& moved) {
if (!a || len <= offsetof(sockaddr_un, sun_path) || a->sa_family != AF_UNIX) return a;
const auto* u = reinterpret_cast<const sockaddr_un*>(a);
if (!u->sun_path[0]) return a;
std::string name(u->sun_path, strnlen(u->sun_path, std::min<std::size_t>(len - offsetof(sockaddr_un, sun_path), sizeof u->sun_path)));
std::string host = p.host_path(name);
if (host == name || host.size() >= sizeof moved.sun_path) return a;
std::memset(&moved, 0, sizeof moved);
moved.sun_family = AF_UNIX;
std::memcpy(moved.sun_path, host.c_str(), host.size() + 1);
len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + host.size() + 1);
return reinterpret_cast<const sockaddr*>(&moved);
}
void note_connect(const sockaddr* a, std::uint32_t len, int error) {
if (!a || len < sizeof(sa_family_t)) return;
char where[128] = "";
if (a->sa_family == AF_UNIX) {
const auto* u = reinterpret_cast<const sockaddr_un*>(a);
std::snprintf(where, sizeof where, "unix %s%.100s", u->sun_path[0] ? "" : "@", u->sun_path[0] ? u->sun_path : u->sun_path + 1);
} else if (a->sa_family == AF_INET && len >= sizeof(sockaddr_in)) {
const auto* in = reinterpret_cast<const sockaddr_in*>(a);
const auto* b = reinterpret_cast<const unsigned char*>(&in->sin_addr);
std::snprintf(where, sizeof where, "inet %u.%u.%u.%u:%u", b[0], b[1], b[2], b[3], ntohs(in->sin_port));
} else {
std::snprintf(where, sizeof where, "family %d", a->sa_family);
}
static std::mutex lock;
static std::set<std::string> seen;
std::lock_guard<std::mutex> guard(lock);
if (seen.insert(where).second) log("stats: connect %s: %s", where, error ? std::strerror(error) : "ok");
}
static bool first_time(std::uint32_t nr, std::uint32_t what = 0) {
static std::mutex lock;
static std::set<std::pair<std::uint32_t, std::uint32_t>> seen;
std::lock_guard<std::mutex> g(lock);
return seen.emplace(nr, what).second;
}
static bool host_allows_renameat2() {
#ifdef __ANDROID__
static const bool allowed = [] {
char v[PROP_VALUE_MAX] = "";
return __system_property_get("ro.build.version.sdk", v) > 0 && std::atoi(v) >= 30;
}();
return allowed;
#else
return true;
#endif
}
std::uint32_t do_syscall(Thread& t, std::uint32_t nr) {
Process& p = t.proc;
Memory& m = p.mem;
auto& r = t.regs();
std::uint32_t a0 = r[0], a1 = r[1], a2 = r[2], a3 = r[3], a4 = r[4], a5 = r[5];
auto H = [&](gaddr g) -> void* { return g ? m.host(g) : nullptr; };
auto P = [&](gaddr g) -> std::intptr_t { return reinterpret_cast<std::intptr_t>(H(g)); };
auto path_arg = [&](gaddr g, std::string& host) -> bool {
std::string s;
if (!guest_str(p, g, s)) return false;
host = p.host_path(s);
return true;
};
auto contents_arg = [&](gaddr g, std::string& host, bool follow = true) -> bool {
std::string s;
if (!guest_str(p, g, s)) return false;
host = p.host_contents(s, follow);
return true;
};
auto dirfd = [](std::uint32_t fd) { return static_cast<int>(fd); };
auto mem_ok = [&](gaddr g, std::uint32_t n) { return g != 0 && m.readable(g, n); };
bool wide = false;
auto is_wide = [&](std::uint32_t older) { nr = older, wide = true; };
switch (nr) {
case 403: is_wide(263); break;
case 404: is_wide(262); break;
case 406: is_wide(264); break;
case 407: is_wide(265); break;
case 408: is_wide(259); break;
case 409: is_wide(258); break;
case 410: is_wide(354); break;
case 411: is_wide(353); break;
case 412: is_wide(348); break;
case 413: is_wide(335); break;
case 414: is_wide(336); break;
case 417: is_wide(365); break;
case 421: is_wide(177); break;
case 422: is_wide(240); break;
case 423: is_wide(161); break;
default: break;
}
const auto time_size = static_cast<std::uint32_t>(wide ? sizeof(Timespec64) : sizeof(Timespec32));
auto time_ok = [&](gaddr g, std::uint32_t n = 1) { return mem_ok(g, n * time_size); };
auto get_time = [&](gaddr g, std::uint32_t i = 0) {
if (!wide) return to_host(*m.ptr<Timespec32>(g + i * time_size));
Timespec64 v;
std::memcpy(&v, m.host(g + i * time_size), sizeof v);
return timespec{static_cast<time_t>(v.tv_sec), static_cast<long>(v.tv_nsec & 0xffffffff)};
};
auto put_time = [&](gaddr g, const timespec& v, std::uint32_t i = 0) {
const Timespec64 w{v.tv_sec, v.tv_nsec};
const Timespec32 o = to_arm(v);
std::memcpy(m.host(g + i * time_size), wide ? static_cast<const void*>(&w) : &o, time_size);
};
switch (nr) {
case 1:
t.exited = true;
t.halt();
return 0;
case 248:
p.exit_code = static_cast<int>(a0 & 0xff);
p.exiting = true;
flush_kept_blocks();
exit_now(static_cast<int>(a0 & 0xff));
case 3:
return res(blocking(t, kRestart, __NR_read, sint(a0), P(a1), a2));
case 4:
return res(blocking(t, kRestart, __NR_write, sint(a0), P(a1), a2));
case 5:
case 322: {
int dfd = nr == 5 ? AT_FDCWD : dirfd(a0);
gaddr path = nr == 5 ? a0 : a1;
std::uint32_t flags = nr == 5 ? a1 : a2;
std::uint32_t mode = nr == 5 ? a2 : a3;
std::string guest;
if (!guest_str(p, path, guest)) return err(EFAULT);
int hflags = open_flags_to_host(flags);
if (is_self_proc(p, guest, "maps") || is_self_proc(p, guest, "smaps")) return res(text_fd(m.maps_text(), hflags));
if (guest == "/proc/cpuinfo") return res(text_fd(cpuinfo_text(p), hflags));
if (m.host_page() > kPageSize && is_self_proc(p, guest, "statm")) return res(text_fd(statm_text(), hflags));
if (p.max_cpus > 0 && (guest == "/sys/devices/system/cpu/possible" || guest == "/sys/devices/system/cpu/present" || guest == "/sys/devices/system/cpu/online")) {
long cpus = guest_cpus(p);
return res(text_fd(cpus > 1 ? "0-" + std::to_string(cpus - 1) + "\n" : "0\n", hflags));
}
if (is_self_proc(p, guest, "auxv")) {
return res(text_fd(std::string(reinterpret_cast<const char*>(p.auxv.data()), p.auxv.size() * sizeof(std::uint32_t)), hflags));
}
if (is_self_proc(p, guest, "exe")) return res(openat(AT_FDCWD, p.host_path(p.exe_path).c_str(), hflags, mode));
if (guest == "/dev/__properties__" && properties().fd >= 0) {
return res(fcntl(properties().fd, (hflags & O_CLOEXEC) ? F_DUPFD_CLOEXEC : F_DUPFD, 0));
}
if (single_slashes(guest) == kGuestTzdata && !made_tzdata(p).empty()) return res(text_fd(made_tzdata(p), hflags));
const bool reads = (hflags & (O_ACCMODE | O_CREAT | O_TRUNC)) == O_RDONLY;
const std::string host = reads ? p.host_contents(guest, !(hflags & O_NOFOLLOW)) : p.host_path(guest);
return res(blocking(t, kRestart, __NR_openat, dfd, reinterpret_cast<std::intptr_t>(host.c_str()), hflags, mode));
}
case 6:
if (is_own_fd(static_cast<int>(a0))) return err(EBADF);
return res(close(static_cast<int>(a0)));
case 19:
return res(lseek(static_cast<int>(a0), static_cast<std::int32_t>(a1), static_cast<int>(a2)));
case 140: {
if (!mem_ok(a3, 8)) return err(EFAULT);
off_t off = static_cast<off_t>((std::uint64_t{a1} << 32) | a2);
off_t r2 = lseek(static_cast<int>(a0), off, static_cast<int>(a4));
if (r2 < 0) return err(errno);
std::int64_t v = r2;
std::memcpy(m.host(a3), &v, sizeof v);
return 0;
}
case 180:
return res(blocking(t, kRestart, __NR_pread64, sint(a0), P(a1), a2, static_cast<std::intptr_t>((std::uint64_t{a5} << 32) | a4)));
case 181:
return res(blocking(t, kRestart, __NR_pwrite64, sint(a0), P(a1), a2, static_cast<std::intptr_t>((std::uint64_t{a5} << 32) | a4)));
case 145:
case 146: {
std::vector<iovec> v;
if (!get_iovecs(p, a1, a2, v)) return err(EFAULT);
return res(blocking(t, kRestart, nr == 145 ? __NR_readv : __NR_writev, sint(a0), reinterpret_cast<std::intptr_t>(v.data()), static_cast<long>(v.size())));
}
case 361:
case 362: {
std::vector<iovec> v;
if (!get_iovecs(p, a1, a2, v)) return err(EFAULT);
const auto at = static_cast<std::intptr_t>((std::uint64_t{a4} << 32) | a3);
return res(blocking(t, kRestart, nr == 361 ? __NR_preadv : __NR_pwritev, sint(a0), reinterpret_cast<std::intptr_t>(v.data()),
static_cast<long>(v.size()), at, 0));
}
case 385: {
std::string name;
if (!guest_str(p, a0, name)) return err(EFAULT);
return res(syscall(__NR_memfd_create, name.c_str(), a1));
}
case 106:
case 107:
case 195:
case 196: {
std::string hp;
if (!contents_arg(a0, hp, nr == 106 || nr == 195)) return err(EFAULT);
struct stat st {};
int rc = (nr == 107 || nr == 196) ? lstat(hp.c_str(), &st) : stat(hp.c_str(), &st);
if (rc < 0) return err(errno);
if (nr == 106 || nr == 107) return mem_ok(a1, sizeof(OldStatArm)) ? err(-put_old_stat(p, a1, st)) : err(EFAULT);
if (!mem_ok(a1, sizeof(Stat64Arm))) return err(EFAULT);
put_stat(p, a1, st);
return 0;
}
case 108:
case 197: {
struct stat st {};
if (fstat(static_cast<int>(a0), &st) < 0) return err(errno);
property_owner(st);
if (nr == 108) return mem_ok(a1, sizeof(OldStatArm)) ? err(-put_old_stat(p, a1, st)) : err(EFAULT);
if (!mem_ok(a1, sizeof(Stat64Arm))) return err(EFAULT);
put_stat(p, a1, st);
return 0;
}
case 327: {
std::string hp;
if (!contents_arg(a1, hp, !(a3 & AT_SYMLINK_NOFOLLOW))) return err(EFAULT);
struct stat st {};
if (fstatat(dirfd(a0), hp.c_str(), &st, static_cast<int>(a3)) < 0) return err(errno);
property_owner(st);
if (!mem_ok(a2, sizeof(Stat64Arm))) return err(EFAULT);
put_stat(p, a2, st);
return 0;
}
case 266: {
std::string hp;
if (!path_arg(a0, hp)) return err(EFAULT);
struct statfs s {};
if (statfs(hp.c_str(), &s) < 0) return err(errno);
if (!mem_ok(a2, sizeof(Statfs64Arm))) return err(EFAULT);
put_statfs(p, a2, s);
return 0;
}
case 267: {
struct statfs s {};
if (fstatfs(static_cast<int>(a0), &s) < 0) return err(errno);
if (!mem_ok(a2, sizeof(Statfs64Arm))) return err(EFAULT);
put_statfs(p, a2, s);
return 0;
}
case 33:
case 334: {
std::string hp;
if (!contents_arg(nr == 33 ? a0 : a1, hp)) return err(EFAULT);
return nr == 33 ? res(access(hp.c_str(), static_cast<int>(a1)))
: res(faccessat(dirfd(a0), hp.c_str(), static_cast<int>(a2), 0));
}
case 85:
case 332: {
gaddr path = nr == 85 ? a0 : a1;
gaddr buf = nr == 85 ? a1 : a2;
std::uint32_t size = nr == 85 ? a2 : a3;
std::string guest;
if (!guest_str(p, path, guest)) return err(EFAULT);
std::string target;
if (is_self_proc(p, guest, "exe")) {
target = p.exe_path;
} else {
char tmp[PATH_MAX];
const std::string host = p.host_contents(guest, false);
ssize_t n = nr == 85 ? readlink(host.c_str(), tmp, sizeof tmp) : readlinkat(dirfd(a0), host.c_str(), tmp, sizeof tmp);
if (n < 0) return err(errno);
target.assign(tmp, static_cast<std::size_t>(n));
std::string lib = p.sysroot + "/lib/";
if (target.rfind(lib, 0) == 0) target = "/system/lib/" + target.substr(lib.size());
target = p.guest_name(target);
}
std::uint32_t n = std::min<std::uint32_t>(size, static_cast<std::uint32_t>(target.size()));
if (n && !mem_ok(buf, n)) return err(EFAULT);
std::memcpy(m.host(buf), target.data(), n);
return n;
}
case 10:
case 328: {
std::string hp;
if (!path_arg(nr == 10 ? a0 : a1, hp)) return err(EFAULT);
return nr == 10 ? res(unlink(hp.c_str())) : res(unlinkat(dirfd(a0), hp.c_str(), static_cast<int>(a2)));
}
case 39:
case 323: {
std::string hp;
if (!path_arg(nr == 39 ? a0 : a1, hp)) return err(EFAULT);
return nr == 39 ? res(mkdir(hp.c_str(), a1)) : res(mkdirat(dirfd(a0), hp.c_str(), a2));
}
case 14:
case 324: {
std::string hp;
if (!path_arg(nr == 14 ? a0 : a1, hp)) return err(EFAULT);
return nr == 14 ? res(syscall(__NR_mknodat, AT_FDCWD, hp.c_str(), a1, a2)) : res(syscall(__NR_mknodat, dirfd(a0), hp.c_str(), a2, a3));
}
case 40: {
std::string hp;
if (!path_arg(a0, hp)) return err(EFAULT);
return res(rmdir(hp.c_str()));
}
case 38:
case 329: {
std::string from, to;
if (!path_arg(nr == 38 ? a0 : a1, from) || !path_arg(nr == 38 ? a1 : a3, to)) return err(EFAULT);
return nr == 38 ? res(rename(from.c_str(), to.c_str())) : res(renameat(dirfd(a0), from.c_str(), dirfd(a2), to.c_str()));
}
case 382: {
std::string from, to;
if (!path_arg(a1, from) || !path_arg(a3, to)) return err(EFAULT);
if (!a4) return res(renameat(dirfd(a0), from.c_str(), dirfd(a2), to.c_str()));
if (!host_allows_renameat2()) return err(EINVAL);
return res(syscall(__NR_renameat2, dirfd(a0), from.c_str(), dirfd(a2), to.c_str(), a4));
}
case 9:
case 330: {
std::string from, to;
if (!path_arg(nr == 9 ? a0 : a1, from) || !path_arg(nr == 9 ? a1 : a3, to)) return err(EFAULT);
return nr == 9 ? res(link(from.c_str(), to.c_str()))
: res(linkat(dirfd(a0), from.c_str(), dirfd(a2), to.c_str(), static_cast<int>(a4)));
}
case 83:
case 331: {
std::string target, hp;
if (!guest_str(p, a0, target) || !path_arg(nr == 83 ? a1 : a2, hp)) return err(EFAULT);
if (!target.empty() && target[0] == '/') target = p.host_path(target);
return res(symlinkat(target.c_str(), nr == 83 ? AT_FDCWD : dirfd(a1), hp.c_str()));
}
case 198:
case 212: {
std::string hp;
if (!path_arg(a0, hp)) return err(EFAULT);
return res(fchownat(AT_FDCWD, hp.c_str(), a1, a2, nr == 198 ? AT_SYMLINK_NOFOLLOW : 0));
}
case 207:
return res(fchown(static_cast<int>(a0), a1, a2));
case 325: {
std::string hp;
if (!path_arg(a1, hp)) return err(EFAULT);
return res(fchownat(dirfd(a0), hp.c_str(), a2, a3, static_cast<int>(a4)));
}
case 226:
case 227:
case 229:
case 230:
case 232:
case 233:
case 235:
case 236: {
std::string hp;
if (!path_arg(a0, hp)) return err(EFAULT);
const char* path = hp.c_str();
const auto* name = static_cast<const char*>(H(a1));
switch (nr) {
case 226: return res(syscall(__NR_setxattr, path, name, H(a2), a3, static_cast<int>(a4)));
case 227: return res(syscall(__NR_lsetxattr, path, name, H(a2), a3, static_cast<int>(a4)));
case 229: return res(syscall(__NR_getxattr, path, name, H(a2), a3));
case 230: return res(syscall(__NR_lgetxattr, path, name, H(a2), a3));
case 232: return res(syscall(__NR_listxattr, path, H(a1), a2));
case 233: return res(syscall(__NR_llistxattr, path, H(a1), a2));
case 235: return res(syscall(__NR_removexattr, path, name));
default: return res(syscall(__NR_lremovexattr, path, name));
}
}
case 228:
return res(syscall(__NR_fsetxattr, static_cast<int>(a0), H(a1), H(a2), a3, static_cast<int>(a4)));
case 231:
return res(syscall(__NR_fgetxattr, static_cast<int>(a0), H(a1), H(a2), a3));
case 234:
return res(syscall(__NR_flistxattr, static_cast<int>(a0), H(a1), a2));
case 237:
return res(syscall(__NR_fremovexattr, static_cast<int>(a0), H(a1)));
case 15:
case 333: {
std::string hp;
if (!path_arg(nr == 15 ? a0 : a1, hp)) return err(EFAULT);
return nr == 15 ? res(chmod(hp.c_str(), a1)) : res(fchmodat(dirfd(a0), hp.c_str(), a2, 0));
}
case 94:
return res(fchmod(static_cast<int>(a0), a1));
case 92:
case 193: {
std::string hp;
if (!path_arg(a0, hp)) return err(EFAULT);
off_t len = nr == 92 ? static_cast<std::int32_t>(a1) : static_cast<off_t>((std::uint64_t{a3} << 32) | a2);
return res(truncate(hp.c_str(), len));
}
case 93:
return res(ftruncate(static_cast<int>(a0), static_cast<std::int32_t>(a1)));
case 194:
return res(ftruncate(static_cast<int>(a0), static_cast<off_t>((std::uint64_t{a3} << 32) | a2)));
case 352:
return res(syscall(__NR_fallocate, static_cast<int>(a0), static_cast<int>(a1), static_cast<off_t>((std::uint64_t{a3} << 32) | a2),
static_cast<off_t>((std::uint64_t{a5} << 32) | a4)));
case 270:
return res(syscall(__NR_fadvise64, static_cast<int>(a0), static_cast<off_t>((std::uint64_t{a3} << 32) | a2),
static_cast<off_t>((std::uint64_t{a5} << 32) | a4), static_cast<int>(a1)));
case 225:
return res(syscall(__NR_readahead, static_cast<int>(a0), static_cast<off_t>((std::uint64_t{a3} << 32) | a2), a4));
case 187:
case 239: {
const std::uint32_t width = nr == 187 ? 4 : 8;
if (a2 && !mem_ok(a2, width)) return err(EFAULT);
std::int64_t at = 0;
if (a2) std::memcpy(&at, m.host(a2), width);
long n = blocking(t, kRestart, __NR_sendfile, sint(a0), sint(a1), a2 ? reinterpret_cast<std::intptr_t>(&at) : 0, a3);
if (n < 0) return err(errno);
if (a2) std::memcpy(m.host(a2), &at, width);
return static_cast<std::uint32_t>(n);
}
case 340:
return res(blocking(t, kRestart, __NR_splice, sint(a0), P(a1), sint(a2), P(a3), a4, a5));
case 342:
return res(blocking(t, kRestart, __NR_tee, sint(a0), sint(a1), a2, a3));
case 36:
sync();
return 0;
case 118:
return res(fsync(static_cast<int>(a0)));
case 148:
return res(fdatasync(static_cast<int>(a0)));
case 217:
return res(syscall(__NR_getdents64, static_cast<int>(a0), H(a1), a2));
case 183: {
char host[PATH_MAX];
if (syscall(__NR_getcwd, host, sizeof host) < 0) return err(errno);
const std::string name = p.guest_name(host);
if (name.size() + 1 > a1) return err(ERANGE);
if (!mem_ok(a0, static_cast<std::uint32_t>(name.size() + 1))) return err(EFAULT);
std::memcpy(m.host(a0), name.c_str(), name.size() + 1);
return static_cast<std::uint32_t>(name.size() + 1);
}
case 12: {
std::string hp;
if (!path_arg(a0, hp)) return err(EFAULT);
return res(chdir(hp.c_str()));
}
case 133:
return res(fchdir(static_cast<int>(a0)));
case 60:
return umask(a0);
case 348: {
std::string hp;
if (a1 && !path_arg(a1, hp)) return err(EFAULT);
timespec ts[2];
timespec* tp = nullptr;
if (a2) {
if (!time_ok(a2, 2)) return err(EFAULT);
ts[0] = get_time(a2);
ts[1] = get_time(a2, 1);
tp = ts;
}
return res(syscall(__NR_utimensat, dirfd(a0), a1 ? hp.c_str() : nullptr, tp, static_cast<int>(a3)));
}
case 41:
return res(dup(static_cast<int>(a0)));
case 63:
if (is_own_fd(static_cast<int>(a1))) return err(EBUSY);
return res(dup2(static_cast<int>(a0), static_cast<int>(a1)));
case 358:
if (is_own_fd(static_cast<int>(a1))) return err(EBUSY);
return res(dup3(static_cast<int>(a0), static_cast<int>(a1), open_flags_to_host(a2)));
case 42:
case 359: {
int fds[2];
if (!mem_ok(a0, sizeof fds)) return err(EFAULT);
if (pipe2(fds, nr == 42 ? 0 : open_flags_to_host(a1)) < 0) return err(errno);
std::memcpy(m.host(a0), fds, sizeof fds);
return 0;
}
case 55:
case 221: {
int fd = static_cast<int>(a0);
switch (a1) {
case F_GETFL: {
int f = fcntl(fd, F_GETFL);
return f < 0 ? err(errno) : open_flags_to_arm(f);
}
case F_SETFL:
return res(fcntl(fd, F_SETFL, open_flags_to_host(a2)));
case 12:
case 13:
case 14: {
if (!mem_ok(a2, sizeof(struct flock))) return err(EFAULT);
int cmd = a1 == 12 ? F_GETLK : a1 == 13 ? F_SETLK : F_SETLKW;
if (cmd == F_SETLKW) return res(blocking(t, kRestart, __NR_fcntl, fd, cmd, P(a2)));
return res(fcntl(fd, cmd, H(a2)));
}
case F_GETLK:
case F_SETLK:
case F_SETLKW: {
if (!mem_ok(a2, sizeof(Flock32))) return err(EFAULT);
Flock32 g;
std::memcpy(&g, m.host(a2), sizeof g);
struct flock h {};
h.l_type = g.type;
h.l_whence = g.whence;
h.l_start = g.start;
h.l_len = g.len;
h.l_pid = g.pid;
long rc = a1 == F_SETLKW ? blocking(t, kRestart, __NR_fcntl, fd, F_SETLKW, reinterpret_cast<std::intptr_t>(&h))
: fcntl(fd, static_cast<int>(a1), &h);
if (rc < 0) return err(errno);
if (a1 == F_GETLK) {
if (h.l_start > 0x7fffffff || h.l_len > 0x7fffffff) return err(EOVERFLOW);
g.type = h.l_type;
g.whence = h.l_whence;
g.start = static_cast<std::int32_t>(h.l_start);
g.len = static_cast<std::int32_t>(h.l_len);
g.pid = h.l_pid;
std::memcpy(m.host(a2), &g, sizeof g);
}
return 0;
}
case 15:
case 16: {
if (!mem_ok(a2, 8)) return err(EFAULT);
return res(fcntl(fd, static_cast<int>(a1), H(a2)));
}
case 17:
if (!mem_ok(a2, 8)) return err(EFAULT);
return res(fcntl(fd, 17, H(a2)));
case 36:
case 37:
case 38: {
if (nr == 55) return err(EINVAL);
if (!mem_ok(a2, sizeof(struct flock))) return err(EFAULT);
if (a1 == 38) return res(blocking(t, kRestart, __NR_fcntl, fd, 38, P(a2)));
return res(fcntl(fd, static_cast<int>(a1), H(a2)));
}
case 1035:
case 1036:
case 1037:
case 1038: {
if (!mem_ok(a2, 8)) return err(EFAULT);
return res(fcntl(fd, static_cast<int>(a1), H(a2)));
}
case F_DUPFD:
case F_GETFD:
case F_SETFD:
case F_SETOWN:
case F_GETOWN:
case F_SETSIG:
case F_GETSIG:
case F_SETLEASE:
case F_GETLEASE:
case F_NOTIFY:
case F_DUPFD_CLOEXEC:
case 1031:
case 1032:
case 1033:
case 1034:
return res(fcntl(fd, static_cast<int>(a1), sint(a2)));
default:
if (first_time(nr, a1)) log("arm32: unhandled fcntl %u on fd %d", a1, fd);
return err(EINVAL);
}
}
case 54: {
int fd = static_cast<int>(a0);
switch (a1) {
case TCGETS:
case TCSETS:
case TCSETSW:
case TCSETSF:
case TIOCGWINSZ:
case TIOCSWINSZ:
case FIONREAD:
case FIONBIO:
return res(ioctl(fd, a1, H(a2)));
case FIOCLEX:
case FIONCLEX:
return res(ioctl(fd, a1));
case RNDGETENTCNT: {
struct stat st {};
if (fstat(fd, &st) < 0) return err(errno);
if (!S_ISCHR(st.st_mode) || major(st.st_rdev) != 1 || (minor(st.st_rdev) != 8 && minor(st.st_rdev) != 9)) return err(ENOTTY);
if (!mem_ok(a2, 4)) return err(EFAULT);
*m.ptr<std::int32_t>(a2) = 256;
return 0;
}
case SIOCGIFNAME:
case SIOCGIFINDEX:
case SIOCGIFFLAGS:
case SIOCGIFADDR:
case SIOCGIFDSTADDR:
case SIOCGIFBRDADDR:
case SIOCGIFNETMASK:
case SIOCGIFMTU:
case SIOCGIFMETRIC:
case SIOCGIFHWADDR: {
if (!mem_ok(a2, kIfreqArm)) return err(EFAULT);
ifreq q{};
std::memcpy(&q, m.host(a2), kIfreqArm);
if (ioctl(fd, a1, &q) < 0) return err(errno);
std::memcpy(m.host(a2), &q, kIfreqArm);
return 0;
}
case SIOCGIFCONF: {
if (!mem_ok(a2, 8)) return err(EFAULT);
std::uint32_t conf[2];
std::memcpy(conf, m.host(a2), sizeof conf);
const std::uint32_t room = conf[1] ? conf[0] / kIfreqArm : 0;
if (room > 4096) return err(EINVAL);
if (room && !mem_ok(conf[1], room * kIfreqArm)) return err(EFAULT);
std::vector<ifreq> list(room);
ifconf c{};
c.ifc_len = static_cast<int>(room * sizeof(ifreq));
c.ifc_req = conf[1] ? list.data() : nullptr;
if (ioctl(fd, SIOCGIFCONF, &c) < 0) return err(errno);
const std::uint32_t n = static_cast<std::uint32_t>(c.ifc_len) / sizeof(ifreq);
for (std::uint32_t i = 0; i < n && i < room; ++i) std::memcpy(m.host(conf[1] + i * kIfreqArm), &list[i], kIfreqArm);
*m.ptr<std::uint32_t>(a2) = n * kIfreqArm;
return 0;
}
default:
if (first_time(nr, a1)) log("arm32: unhandled ioctl %#x on fd %d", a1, fd);
return err(ENOTTY);
}
}
case 192: {
int flags = static_cast<int>(a3);
bool fixed = flags & (MAP_FIXED | 0x100000  );
if ((flags & 0x100000) && m.any_mapped(a0, a1)) return err(EEXIST);
std::uint64_t offset = std::uint64_t{a5} * 4096;
std::string name;
if (!(flags & MAP_ANONYMOUS)) {
char tmp[PATH_MAX];
ssize_t n = readlink(("/proc/self/fd/" + std::to_string(static_cast<int>(a4))).c_str(), tmp, sizeof tmp);
if (n > 0) name.assign(tmp, static_cast<std::size_t>(n));
std::string lib = p.sysroot + "/lib/";
if (name.rfind(lib, 0) == 0) name = "/system/lib/" + name.substr(lib.size());
name = p.guest_name(name);
}
int prot = static_cast<int>(a2);
thread_local MappedHeaders mapped_last;
const MappedHeaders headers = std::exchange(mapped_last, {});
if (flags & MAP_ANONYMOUS) {
const std::optional<std::uint64_t> lead = !fixed && prot == 0 ? library_lead(m, headers, a1) : std::nullopt;
return static_cast<std::uint32_t>(
with_room(p, !fixed, [&] { return lead ? m.map_at(a0, *lead, a1, prot, name) : m.map(a0, a1, prot, fixed, name, offset); }));
}
const int fd = static_cast<int>(a4);
const bool shared = (flags & MAP_TYPE) == MAP_SHARED;
if (shared) {
const std::int64_t own = with_room(p, !fixed, [&] { return m.map_shared(a0, a1, prot, fixed, name, offset, fd); });
if (own != -ENOTSUP) return static_cast<std::uint32_t>(own);
}
const std::int64_t at = with_room(p, !fixed, [&] { return m.map_private(a0, a1, prot, fixed, name, offset, fd); });
if (at >= 0 && shared && (prot & PROT_WRITE)) log("arm32: writable shared file mapping is private here (%s)", name.c_str());
if (at >= 0 && !fixed) mapped_last = {static_cast<gaddr>(at), a1, offset};
return static_cast<std::uint32_t>(at);
}
case 91:
return static_cast<std::uint32_t>(m.unmap(a0, a1));
case 125:
return static_cast<std::uint32_t>(m.protect(a0, a1, static_cast<int>(a2)));
case 163: {
if (a3 & 2  ) return err(EINVAL);
const bool may_move = a3 & 1  ;
return static_cast<std::uint32_t>(with_room(p, may_move, [&] { return m.remap(a0, a1, a2, may_move); }));
}
case 220:
return a2 == MADV_DONTNEED ? static_cast<std::uint32_t>(m.discard(a0, a1)) : 0;
case 144:
return static_cast<std::uint32_t>(m.sync(a0, a1, static_cast<int>(a2)));
case 150:
case 151:
case 152:
case 153:
return 0;
case 219: {
if (a0 & (kPageSize - 1)) return err(EINVAL);
std::uint32_t pages = static_cast<std::uint32_t>(page_up(a1) / kPageSize);
if (!m.mapped(a0, a1)) return err(ENOMEM);
if (pages && !mem_ok(a2, pages)) return err(EFAULT);
std::memset(m.host(a2), 1, pages);
return 0;
}
case 45: {
if (a0 < m.brk_start) return m.brk_end;
gaddr old_top = static_cast<gaddr>(page_up(m.brk_end));
gaddr new_top = static_cast<gaddr>(page_up(a0));
if (new_top > old_top && m.any_mapped(old_top, new_top - old_top)) return m.brk_end;
if (new_top > old_top && m.map(old_top, new_top - old_top, kProtRead | kProtWrite, true, "[heap]") < 0) return m.brk_end;
if (new_top < old_top) m.unmap(new_top, old_top - new_top);
m.brk_end = a0;
return a0;
}
case 20:
return static_cast<std::uint32_t>(getpid());
case 224:
return static_cast<std::uint32_t>(t.tid);
case 64:
return static_cast<std::uint32_t>(getppid());
case 24:
case 199:
return getuid();
case 47:
case 200:
return getgid();
case 49:
case 201:
return geteuid();
case 50:
case 202:
return getegid();
case 205: {
if (a0 > 65536) return err(EINVAL);
if (a0 && !mem_ok(a1, a0 * 4)) return err(EFAULT);
std::vector<gid_t> g(a0);
int n = getgroups(static_cast<int>(a0), g.data());
if (n < 0) return err(errno);
for (int i = 0; i < n && a0; ++i) m.ptr<std::uint32_t>(a1)[i] = g[static_cast<std::size_t>(i)];
return static_cast<std::uint32_t>(n);
}
case 209:
case 211: {
uid_t ids[3];
if ((nr == 209 ? getresuid(&ids[0], &ids[1], &ids[2]) : getresgid(&ids[0], &ids[1], &ids[2])) < 0) return err(errno);
const gaddr to[3] = {a0, a1, a2};
for (int i = 0; i < 3; ++i) {
if (!mem_ok(to[i], 4)) return err(EFAULT);
*m.ptr<std::uint32_t>(to[i]) = ids[i];
}
return 0;
}
case 57:
return res(setpgid(static_cast<pid_t>(a0), static_cast<pid_t>(a1)));
case 65:
return res(getpgid(0));
case 114:
case 280:
return err(ECHILD);
case 376:
case 377: {
if (!is_own_pid(p, static_cast<int>(a0))) return err(static_cast<std::int32_t>(a0) <= 0 ? ESRCH : EPERM);
std::vector<iovec> here, there;
if (!get_iovecs(p, a1, a2, here) || !get_iovecs(p, a3, a4, there)) return err(EFAULT);
if (!cut_to_readable(p, here) || !cut_to_readable(p, there)) return err(EFAULT);
return res(syscall(nr == 376 ? __NR_process_vm_readv : __NR_process_vm_writev, getpid(), here.data(), static_cast<unsigned long>(here.size()),
there.data(), static_cast<unsigned long>(there.size()), static_cast<unsigned long>(a5)));
}
case 132:
return res(getpgid(static_cast<pid_t>(a0)));
case 147:
return res(getsid(static_cast<pid_t>(a0)));
case 66:
return res(setsid());
case 122: {
if (!mem_ok(a0, 6 * 65)) return err(EFAULT);
struct utsname u {};
uname(&u);
std::strncpy(u.machine, "armv7l", sizeof u.machine);
std::memcpy(m.host(a0), &u, 6 * 65);
return 0;
}
case 116: {
if (!mem_ok(a0, 64)) return err(EFAULT);
struct sysinfo s {};
sysinfo(&s);
std::uint32_t out[16] = {};
out[0] = static_cast<std::uint32_t>(s.uptime);
out[1] = static_cast<std::uint32_t>(s.loads[0]);
out[2] = static_cast<std::uint32_t>(s.loads[1]);
out[3] = static_cast<std::uint32_t>(s.loads[2]);
std::uint64_t unit = s.mem_unit ? s.mem_unit : 1;
std::uint64_t total = s.totalram * unit;
std::uint32_t mem_unit = 1;
while (total / mem_unit > 0xffffffffull) mem_unit *= 2;
auto scale = [&](unsigned long v) { return static_cast<std::uint32_t>(v * unit / mem_unit); };
out[4] = scale(s.totalram);
out[5] = scale(s.freeram);
out[6] = scale(s.sharedram);
out[7] = scale(s.bufferram);
out[8] = scale(s.totalswap);
out[9] = scale(s.freeswap);
out[10] = s.procs;
out[11] = scale(s.totalhigh);
out[12] = scale(s.freehigh);
out[13] = mem_unit;
std::memcpy(m.host(a0), out, 64);
return 0;
}
case 191: {
if (!mem_ok(a1, sizeof(Rlimit32))) return err(EFAULT);
struct rlimit rl {};
if (getrlimit(static_cast<int>(a0), &rl) < 0) return err(errno);
Rlimit32 o{rl.rlim_cur > 0xffffffffull ? 0xffffffffu : static_cast<std::uint32_t>(rl.rlim_cur),
rl.rlim_max > 0xffffffffull ? 0xffffffffu : static_cast<std::uint32_t>(rl.rlim_max)};
std::memcpy(m.host(a1), &o, sizeof o);
return 0;
}
case 75: {
if (!mem_ok(a1, sizeof(Rlimit32))) return err(EFAULT);
auto* g = m.ptr<Rlimit32>(a1);
struct rlimit rl {g->cur == 0xffffffffu ? RLIM_INFINITY : g->cur, g->max == 0xffffffffu ? RLIM_INFINITY : g->max};
return res(setrlimit(static_cast<int>(a0), &rl));
}
case 369:
return res(syscall(__NR_prlimit64, static_cast<pid_t>(a0), static_cast<int>(a1), H(a2), H(a3)));
case 77: {
if (!mem_ok(a1, 18 * 4)) return err(EFAULT);
struct rusage ru {};
if (getrusage(static_cast<int>(a0), &ru) < 0) return err(errno);
std::uint32_t out[18];
out[0] = static_cast<std::uint32_t>(ru.ru_utime.tv_sec);
out[1] = static_cast<std::uint32_t>(ru.ru_utime.tv_usec);
out[2] = static_cast<std::uint32_t>(ru.ru_stime.tv_sec);
out[3] = static_cast<std::uint32_t>(ru.ru_stime.tv_usec);
const long* longs = &ru.ru_maxrss;
for (int i = 0; i < 14; ++i) out[4 + i] = static_cast<std::uint32_t>(longs[i]);
std::memcpy(m.host(a1), out, sizeof out);
return 0;
}
case 43: {
struct tms tm {};
if (a0 && !mem_ok(a0, 16)) return err(EFAULT);
clock_t c = times(&tm);
if (a0) {
std::uint32_t out[4] = {static_cast<std::uint32_t>(tm.tms_utime), static_cast<std::uint32_t>(tm.tms_stime),
static_cast<std::uint32_t>(tm.tms_cutime), static_cast<std::uint32_t>(tm.tms_cstime)};
std::memcpy(m.host(a0), out, sizeof out);
}
return static_cast<std::uint32_t>(c);
}
case 172: {
switch (a0) {
case PR_SET_NAME:
case PR_GET_NAME:
return res(prctl(static_cast<int>(a0), H(a1)));
case 0x53564d41:
return 0;
case PR_SET_DUMPABLE:
case PR_GET_DUMPABLE:
case PR_SET_PDEATHSIG:
case PR_SET_NO_NEW_PRIVS:
case PR_GET_NO_NEW_PRIVS:
return res(prctl(static_cast<int>(a0), a1, a2, a3, a4));
default:
if (first_time(nr, a0)) log("arm32: unhandled prctl %u", a0);
return err(EINVAL);
}
}
case 136:
return 0;
case 384:
return res(syscall(__NR_getrandom, H(a0), a1, a2));
case 345: {
if ((a0 && !mem_ok(a0, 4)) || (a1 && !mem_ok(a1, 4))) return err(EFAULT);
unsigned cpu = 0, node = 0;
syscall(__NR_getcpu, &cpu, &node, nullptr);
if (a0) *m.ptr<std::uint32_t>(a0) = cpu;
if (a1) *m.ptr<std::uint32_t>(a1) = node;
return 0;
}
case 263: {
if (!time_ok(a1)) return err(EFAULT);
timespec ts{};
if (clock_gettime(static_cast<clockid_t>(a0), &ts) < 0) return err(errno);
put_time(a1, ts);
return 0;
}
case 264: {
if (a1 && !time_ok(a1)) return err(EFAULT);
timespec ts{};
if (clock_getres(static_cast<clockid_t>(a0), &ts) < 0) return err(errno);
if (a1) put_time(a1, ts);
return 0;
}
case 262:
return err(EPERM);
case 78: {
if (a0 && !mem_ok(a0, sizeof(Timeval32))) return err(EFAULT);
timeval tv{};
gettimeofday(&tv, nullptr);
if (a0) {
Timeval32 o{static_cast<std::int32_t>(tv.tv_sec), static_cast<std::int32_t>(tv.tv_usec)};
std::memcpy(m.host(a0), &o, sizeof o);
}
return 0;
}
case 162: {
if (!mem_ok(a0, sizeof(Timespec32)) || (a1 && !mem_ok(a1, sizeof(Timespec32)))) return err(EFAULT);
timespec req = to_host(*m.ptr<Timespec32>(a0)), rem{};
long rc;
GuestSleep sleeping;
for (;;) {
rem = req;
rc = blocking(t, kNoRestart, __NR_nanosleep, reinterpret_cast<std::intptr_t>(&req), reinterpret_cast<std::intptr_t>(&rem));
if (!(rc < 0 && errno == EINTR && !t.signal_ready())) break;
req = rem;
}
if (rc < 0 && errno == EINTR && a1) {
Timespec32 o = to_arm(rem);
std::memcpy(m.host(a1), &o, sizeof o);
}
return rc < 0 ? err(errno) : 0;
}
case 265: {
if (!time_ok(a2) || (a3 && !time_ok(a3))) return err(EFAULT);
timespec req = get_time(a2), rem{};
long rc;
GuestSleep sleeping;
for (;;) {
rem = req;
rc = blocking(t, kNoRestart, __NR_clock_nanosleep, sint(a0), sint(a1), reinterpret_cast<std::intptr_t>(&req), reinterpret_cast<std::intptr_t>(&rem));
if (!(rc < 0 && errno == EINTR && !t.signal_ready())) break;
if (!(a1 & TIMER_ABSTIME)) req = rem;
}
if (rc < 0 && errno == EINTR && a3 && !(a1 & TIMER_ABSTIME)) put_time(a3, rem);
return rc < 0 ? err(errno) : 0;
}
case 240: {
int op = static_cast<int>(a1);
int cmd = op & FUTEX_CMD_MASK;
bool waits = cmd == FUTEX_WAIT || cmd == FUTEX_WAIT_BITSET || cmd == FUTEX_LOCK_PI || cmd == FUTEX_LOCK_PI2 ||
cmd == FUTEX_WAIT_REQUEUE_PI;
timespec ts{};
void* arg4 = reinterpret_cast<void*>(static_cast<std::uintptr_t>(a3));
if (waits && a3) {
if (!time_ok(a3)) return err(EFAULT);
ts = get_time(a3);
arg4 = &ts;
}
if (!waits) return res(syscall(__NR_futex, H(a0), op, a2, arg4, H(a4), sint(a5)));
return res(blocking(t, kNoRestart, __NR_futex, P(a0), op, a2, reinterpret_cast<std::intptr_t>(arg4), P(a4), sint(a5)));
}
case 158:
return res(sched_yield());
case 241:
return res(syscall(__NR_sched_setaffinity, static_cast<pid_t>(a0), a1, H(a2)));
case 242: {
if (!mem_ok(a2, a1)) return err(EFAULT);
std::vector<std::uint8_t> mask(std::max<std::size_t>(8, (std::size_t{a1} + 7) & ~std::size_t{7}), 0);
long n = syscall(__NR_sched_getaffinity, static_cast<pid_t>(a0), mask.size(), mask.data());
if (n < 0) return err(errno);
if (p.max_cpus > 0) {
for (std::size_t bit = static_cast<std::size_t>(guest_cpus(p)); bit < mask.size() * 8; ++bit) mask[bit / 8] &= static_cast<std::uint8_t>(~(1u << (bit % 8)));
}
std::uint32_t copy = std::min<std::uint32_t>(a1, static_cast<std::uint32_t>(n));
for (std::size_t i = copy; i < static_cast<std::size_t>(n); ++i) {
if (mask[i]) return err(EINVAL);
}
std::memcpy(m.host(a2), mask.data(), copy);
return copy;
}
case 154:
return res(syscall(__NR_sched_setparam, static_cast<pid_t>(a0), H(a1)));
case 155:
return res(syscall(__NR_sched_getparam, static_cast<pid_t>(a0), H(a1)));
case 156:
return res(syscall(__NR_sched_setscheduler, static_cast<pid_t>(a0), static_cast<int>(a1), H(a2)));
case 157:
return res(syscall(__NR_sched_getscheduler, static_cast<pid_t>(a0)));
case 159:
return res(sched_get_priority_max(static_cast<int>(a0)));
case 161: {
timespec ts{};
if (!time_ok(a1)) return err(EFAULT);
if (sched_rr_get_interval(static_cast<pid_t>(a0), &ts) < 0) return err(errno);
put_time(a1, ts);
return 0;
}
case 160:
return res(sched_get_priority_min(static_cast<int>(a0)));
case 96:
return res(syscall(__NR_getpriority, static_cast<int>(a0), static_cast<id_t>(a1)));
case 97:
return res(setpriority(static_cast<int>(a0), static_cast<id_t>(a1), static_cast<int>(a2)));
case 256:
t.clear_child_tid = a0;
return static_cast<std::uint32_t>(t.tid);
case 338:
return 0;
case 120:
return do_clone(t);
case 2:
case 190:
case 11:
log("arm32: fork/exec is not supported (syscall %u)", nr);
return err(ENOSYS);
case 174: {
SigactionArm n{};
if (a1) {
if (!mem_ok(a1, sizeof n)) return err(EFAULT);
std::memcpy(&n, m.host(a1), sizeof n);
}
if (a0 == 0 || a0 > 64 || (a1 && (a0 == SIGKILL || a0 == SIGSTOP))) return err(EINVAL);
if (a2 && !mem_ok(a2, sizeof n)) return err(EFAULT);
std::lock_guard<std::mutex> g(p.sig_lock);
auto& slot = p.sigactions[a0];
const SigactionArm o{slot.handler, slot.flags, slot.restorer, slot.mask};
if (a1) slot = Process::SigAction{n.handler, n.flags, n.restorer, n.mask};
if (a2) std::memcpy(m.host(a2), &o, sizeof o);
return 0;
}
case 175: {
std::uint64_t old = t.sigmask;
if ((a1 && !mem_ok(a1, 8)) || (a2 && !mem_ok(a2, 8))) return err(EFAULT);
if (a1) {
std::uint64_t s;
std::memcpy(&s, m.host(a1), sizeof s);
if (a0 == SIG_BLOCK) t.sigmask |= s;
else if (a0 == SIG_UNBLOCK) t.sigmask &= ~s;
else if (a0 == SIG_SETMASK) t.sigmask = s;
else return err(EINVAL);
}
if (a2) std::memcpy(m.host(a2), &old, sizeof old);
return 0;
}
case 186: {
const std::uint32_t state = t.altstack_state(t.regs()[13]);
const std::uint32_t o[3] = {t.altstack_sp, state, t.altstack_size};
if ((a0 && !mem_ok(a0, sizeof o)) || (a1 && !mem_ok(a1, sizeof o))) return err(EFAULT);
if (a0) {
std::uint32_t n[3];
std::memcpy(n, m.host(a0), sizeof n);
constexpr std::uint32_t kOnStack = 1, kDisable = 2, kLeast = 2048;
if (state == kOnStack) return err(EPERM);
if (n[1] > kDisable) return err(EINVAL);
if (n[1] != kDisable && n[2] < kLeast) return err(ENOMEM);
t.altstack_sp = n[1] == kDisable ? 0 : n[0];
t.altstack_size = n[1] == kDisable ? 0 : n[2];
}
if (a1) std::memcpy(m.host(a1), o, sizeof o);
return 0;
}
case 37: {
if (!is_own_pid(p, static_cast<int>(a0)) && a0 != 0) return res(kill(static_cast<pid_t>(a0), static_cast<int>(a1)));
if (a1 == 0) return 0;
return static_cast<std::uint32_t>(p.send_signal(0, static_cast<int>(a1)));
}
case 238:
case 268: {
int tid = static_cast<int>(nr == 268 ? a1 : a0);
int sig = static_cast<int>(nr == 268 ? a2 : a1);
if (tid <= 0 || (nr == 268 && static_cast<int>(a0) <= 0)) return err(EINVAL);
if (nr == 268 && !is_own_pid(p, static_cast<int>(a0))) return err(ESRCH);
if (sig == 0) {
std::lock_guard<std::mutex> g(p.threads_lock);
return p.threads.count(tid) ? 0 : err(ESRCH);
}
return static_cast<std::uint32_t>(p.send_signal(tid, sig));
}
case 67: {
std::uint32_t n[4] = {};
if (a1) {
if (!mem_ok(a1, sizeof n)) return err(EFAULT);
std::memcpy(n, m.host(a1), sizeof n);
}
if (a0 == 0 || a0 > 64 || (a1 && (a0 == SIGKILL || a0 == SIGSTOP))) return err(EINVAL);
if (a2 && !mem_ok(a2, sizeof n)) return err(EFAULT);
std::lock_guard<std::mutex> g(p.sig_lock);
auto& slot = p.sigactions[a0];
const std::uint32_t o[4] = {slot.handler, static_cast<std::uint32_t>(slot.mask), slot.flags, slot.restorer};
if (a1) slot = Process::SigAction{n[0], n[2], n[3], n[1]};
if (a2) std::memcpy(m.host(a2), o, sizeof o);
return 0;
}
case 257: {
if (!mem_ok(a2, 4) || (a1 && !mem_ok(a1, 64))) return err(EFAULT);
GuestSigevent event{};
if (a1) std::memcpy(&event, m.host(a1), sizeof event);
int id = 0;
const int rc = guest_timer_create(p, static_cast<int>(a0), a1 ? &event : nullptr, id);
if (rc == 0) *m.ptr<std::int32_t>(a2) = id;
return static_cast<std::uint32_t>(rc);
}
case 258:
case 259: {
const gaddr told = nr == 258 ? a3 : a1;
if ((nr == 258 && !time_ok(a2, 2)) || ((nr == 259 || told) && !time_ok(told, 2))) return err(EFAULT);
itimerspec before{};
const int rc = nr == 258 ? guest_timer_set(static_cast<int>(a0), static_cast<int>(a1), itimerspec{get_time(a2), get_time(a2, 1)}, before)
: guest_timer_get(static_cast<int>(a0), before);
if (rc == 0 && told) put_time(told, before.it_interval), put_time(told, before.it_value, 1);
return static_cast<std::uint32_t>(rc);
}
case 260:
return static_cast<std::uint32_t>(guest_timer_overrun(static_cast<int>(a0)));
case 261:
return static_cast<std::uint32_t>(guest_timer_delete(p, static_cast<int>(a0)));
case 104:
case 105: {
if (a0 != ITIMER_REAL) return err(EINVAL);
const gaddr set = nr == 104 ? a1 : 0, told = nr == 104 ? a2 : a1;
if ((set && !mem_ok(set, 2 * sizeof(Timeval32))) || ((nr == 105 || told) && !mem_ok(told, 2 * sizeof(Timeval32)))) return err(EFAULT);
itimerspec now{}, before{};
if (set) {
const auto* g = m.ptr<Timeval32>(set);
now.it_interval = timespec{g[0].tv_sec, g[0].tv_usec * 1000L};
now.it_value = timespec{g[1].tv_sec, g[1].tv_usec * 1000L};
}
const int rc = guest_interval_timer(p, nr == 104 ? &now : nullptr, before);
if (rc < 0) return static_cast<std::uint32_t>(rc);
if (told) {
auto* g = m.ptr<Timeval32>(told);
g[0] = Timeval32{static_cast<std::int32_t>(before.it_interval.tv_sec), static_cast<std::int32_t>(before.it_interval.tv_nsec / 1000)};
g[1] = Timeval32{static_cast<std::int32_t>(before.it_value.tv_sec), static_cast<std::int32_t>(before.it_value.tv_nsec / 1000)};
}
return 0;
}
case 119:
case 173:
return t.sigreturn();
case 179: {
std::uint64_t mask;
if (!mem_ok(a0, sizeof mask)) return err(EFAULT);
std::memcpy(&mask, m.host(a0), sizeof mask);
t.suspend_saved_mask = t.sigmask;
t.sigmask = mask;
if (g_trace) log("trace: %d sigsuspend mask %#llx pending %#llx", t.tid, static_cast<unsigned long long>(mask), static_cast<unsigned long long>(t.pending.load()));
std::unique_lock<std::mutex> g(t.wait_lock);
t.wait_cv.wait(g, [&] { return (t.pending.load() & ~t.sigmask) != 0 || p.exiting.load(); });
return err(EINTR);
}
case 176: {
if (!mem_ok(a0, 8)) return err(EFAULT);
std::uint64_t s = t.pending.load() & t.sigmask;
std::memcpy(m.host(a0), &s, sizeof s);
return 0;
}
case 177: {
std::uint64_t set;
if (!mem_ok(a0, sizeof set) || (a1 && !mem_ok(a1, 128))) return err(EFAULT);
std::memcpy(&set, m.host(a0), sizeof set);
auto deadline = std::chrono::steady_clock::time_point::max();
if (a2) {
if (!time_ok(a2)) return err(EFAULT);
const timespec ts = get_time(a2);
deadline = std::chrono::steady_clock::now() + std::chrono::seconds(ts.tv_sec) + std::chrono::nanoseconds(ts.tv_nsec);
}
std::optional<SigInfo> info;
int sig = 0;
while (!info) {
std::unique_lock<std::mutex> g(t.wait_lock);
bool got = t.wait_cv.wait_until(g, deadline, [&] { return (t.pending.load() & (set | ~t.sigmask)) != 0 || p.exiting.load(); });
if (!got) return err(EAGAIN);
std::uint64_t in_set = t.pending.load() & set;
if (!in_set) return err(EINTR);
sig = __builtin_ctzll(in_set) + 1;
info = t.take_signal(sig);
}
if (a1) {
std::memset(m.host(a1), 0, 128);
auto* out = m.ptr<std::uint32_t>(a1);
out[0] = static_cast<std::uint32_t>(sig);
out[2] = static_cast<std::uint32_t>(info->code);
std::copy(info->words.begin(), info->words.end(), out + 3);
}
return static_cast<std::uint32_t>(sig);
}
case 168: {
auto ms = static_cast<std::int32_t>(a2);
timespec ts{ms / 1000, (ms % 1000) * 1'000'000L};
return res(blocking(t, kRestart, __NR_ppoll, P(a0), a1, ms < 0 ? 0 : reinterpret_cast<std::intptr_t>(&ts), 0, 8));
}
case 336: {
timespec ts{};
timespec* tp = nullptr;
if (a2) {
if (!time_ok(a2)) return err(EFAULT);
ts = get_time(a2);
tp = &ts;
}
if (const int e = begin_wait_mask(t, a3, a4)) return err(-e);
const long rc = blocking(t, kRestart, __NR_ppoll, P(a0), a1, reinterpret_cast<std::intptr_t>(tp), 0, 8);
end_wait_mask(t, rc);
return res(rc);
}
case 142: {
timespec ts{};
timespec* tp = nullptr;
if (a4) {
if (!mem_ok(a4, sizeof(Timeval32))) return err(EFAULT);
auto* g = m.ptr<Timeval32>(a4);
ts = timespec{g->tv_sec, g->tv_usec * 1000L};
tp = &ts;
}
long rc = blocking(t, kRestart, __NR_pselect6, sint(a0), P(a1), P(a2), P(a3), reinterpret_cast<std::intptr_t>(tp), 0);
if (rc >= 0 && a4) {
Timeval32 o{static_cast<std::int32_t>(ts.tv_sec), static_cast<std::int32_t>(ts.tv_nsec / 1000)};
std::memcpy(m.host(a4), &o, sizeof o);
}
return res(rc);
}
case 335: {
timespec ts{};
timespec* tp = nullptr;
if (a4) {
if (!time_ok(a4)) return err(EFAULT);
ts = get_time(a4);
tp = &ts;
}
std::uint32_t mask[2] = {0, 0};
if (a5) {
if (!mem_ok(a5, sizeof mask)) return err(EFAULT);
std::memcpy(mask, m.host(a5), sizeof mask);
}
if (const int e = begin_wait_mask(t, mask[0], mask[1])) return err(-e);
long rc = blocking(t, kRestart, __NR_pselect6, sint(a0), P(a1), P(a2), P(a3), reinterpret_cast<std::intptr_t>(tp), 0);
end_wait_mask(t, rc);
if (rc >= 0 && a4) put_time(a4, ts);
return res(rc);
}
case 250:
return res(epoll_create(static_cast<int>(a0)));
case 357:
return res(epoll_create1(open_flags_to_host(a0)));
case 251: {
epoll_event ev{};
if (a3) {
if (!mem_ok(a3, sizeof(EpollEventArm))) return err(EFAULT);
EpollEventArm g;
std::memcpy(&g, m.host(a3), sizeof g);
ev.events = g.events;
ev.data.u64 = g.data;
}
return res(epoll_ctl(static_cast<int>(a0), static_cast<int>(a1), static_cast<int>(a2), a3 ? &ev : nullptr));
}
case 252:
case 346: {
if (a2 == 0 || a2 > INT_MAX / sizeof(EpollEventArm)) return err(EINVAL);
const int max = static_cast<int>(std::min<std::uint32_t>(a2, 4096));
if (!mem_ok(a1, static_cast<std::uint32_t>(max) * sizeof(EpollEventArm))) return err(EFAULT);
std::vector<epoll_event> evs(static_cast<std::size_t>(max));
if (const int e = nr == 346 ? begin_wait_mask(t, a4, a5) : 0) return err(-e);
long n = blocking(t, kNoRestart, __NR_epoll_pwait, sint(a0), reinterpret_cast<std::intptr_t>(evs.data()), max, sint(a3), 0, 8);
end_wait_mask(t, n);
if (n < 0) return err(errno);
for (int i = 0; i < n; ++i) {
EpollEventArm g{evs[static_cast<std::size_t>(i)].events, 0, evs[static_cast<std::size_t>(i)].data.u64};
std::memcpy(m.host(a1 + static_cast<gaddr>(i) * sizeof g), &g, sizeof g);
}
return static_cast<std::uint32_t>(n);
}
case 360:
return res(syscall(__NR_inotify_init1, open_flags_to_host(a0)));
case 317: {
std::string hp;
if (!path_arg(a1, hp)) return err(EFAULT);
return res(syscall(__NR_inotify_add_watch, static_cast<int>(a0), hp.c_str(), a2));
}
case 318:
return res(syscall(__NR_inotify_rm_watch, static_cast<int>(a0), static_cast<int>(a1)));
case 143:
return res(blocking(t, kRestart, __NR_flock, sint(a0), sint(a1)));
case 351:
return res(eventfd(a0, 0));
case 356:
return res(eventfd(a0, open_flags_to_host(a1)));
case 350:
return res(timerfd_create(static_cast<int>(a0), open_flags_to_host(a1)));
case 353:
case 354: {
itimerspec set{}, old{};
const gaddr told = nr == 353 ? a3 : a1;
if ((nr == 354 || told) && !time_ok(told, 2)) return err(EFAULT);
if (nr == 353) {
if (!time_ok(a2, 2)) return err(EFAULT);
set = itimerspec{get_time(a2), get_time(a2, 1)};
}
const int rc = nr == 353 ? timerfd_settime(static_cast<int>(a0), static_cast<int>(a1), &set, &old) : timerfd_gettime(static_cast<int>(a0), &old);
if (rc < 0) return err(errno);
if (told) put_time(told, old.it_interval), put_time(told, old.it_value, 1);
return 0;
}
case 281:
return res(socket(static_cast<int>(a0), static_cast<int>(a1), static_cast<int>(a2)));
case 288:
return res(socketpair(static_cast<int>(a0), static_cast<int>(a1), static_cast<int>(a2), static_cast<int*>(H(a3))));
case 282: {
sockaddr_un moved;
socklen_t len = a2;
if (a2 > sizeof(sockaddr_storage)) return err(EINVAL);
if (a2 && !mem_ok(a1, a2)) return err(EFAULT);
const sockaddr* at = unix_address(p, static_cast<const sockaddr*>(H(a1)), len, moved);
return res(bind(static_cast<int>(a0), at, len));
}
case 283: {
sockaddr_un moved;
socklen_t moved_len = a2;
if (a2 > sizeof(sockaddr_storage)) return err(EINVAL);
if (a2 && !mem_ok(a1, a2)) return err(EFAULT);
const auto* to = unix_address(p, static_cast<const sockaddr*>(H(a1)), moved_len, moved);
const bool was_moved = to == reinterpret_cast<const sockaddr*>(&moved);
static const char kPropertyService[] = "/dev/socket/property_service";
static std::atomic<int> property_refused{0};
const bool property = to && a2 >= offsetof(sockaddr_un, sun_path) + sizeof kPropertyService &&
to->sa_family == AF_UNIX &&
std::strcmp(reinterpret_cast<const sockaddr_un*>(to)->sun_path, kPropertyService) == 0;
const int refused = property ? property_refused.load(std::memory_order_relaxed) : 0;
long r = refused ? -1 : blocking(t, kNoRestart, __NR_connect, sint(a0), was_moved ? reinterpret_cast<std::intptr_t>(&moved) : P(a1), moved_len);
const int e = refused ? refused : r < 0 ? errno : 0;
if (property && r < 0 && !refused && e != EINTR) property_refused.store(e, std::memory_order_relaxed);
if (g_stats) note_connect(to, a2, e);
return r < 0 ? err(e) : static_cast<std::uint32_t>(r);
}
case 284:
return res(listen(static_cast<int>(a0), static_cast<int>(a1)));
case 285:
return res(blocking(t, kRestart, __NR_accept4, sint(a0), P(a1), P(a2), 0));
case 366:
return res(blocking(t, kRestart, __NR_accept4, sint(a0), P(a1), P(a2), open_flags_to_host(a3)));
case 286:
return res(getsockname(static_cast<int>(a0), static_cast<sockaddr*>(H(a1)), static_cast<socklen_t*>(H(a2))));
case 287:
return res(getpeername(static_cast<int>(a0), static_cast<sockaddr*>(H(a1)), static_cast<socklen_t*>(H(a2))));
case 289:
case 290:
return res(blocking(t, kRestart, __NR_sendto, sint(a0), P(a1), a2, sint(a3), nr == 290 ? P(a4) : 0, nr == 290 ? a5 : 0));
case 291:
case 292:
return res(blocking(t, kRestart, __NR_recvfrom, sint(a0), P(a1), a2, sint(a3), nr == 292 ? P(a4) : 0, nr == 292 ? P(a5) : 0));
case 293:
return res(shutdown(static_cast<int>(a0), static_cast<int>(a1)));
case 294: {
if (a1 == SOL_SOCKET && (a2 == SO_RCVTIMEO || a2 == SO_SNDTIMEO)) {
if (!mem_ok(a3, sizeof(Timeval32))) return err(EFAULT);
auto* g = m.ptr<Timeval32>(a3);
timeval tv{g->tv_sec, g->tv_usec};
return res(setsockopt(static_cast<int>(a0), SOL_SOCKET, static_cast<int>(a2), &tv, sizeof tv));
}
return res(setsockopt(static_cast<int>(a0), static_cast<int>(a1), static_cast<int>(a2), H(a3), a4));
}
case 295: {
if (a1 == SOL_SOCKET && (a2 == SO_RCVTIMEO || a2 == SO_SNDTIMEO)) {
if (!mem_ok(a3, sizeof(Timeval32)) || !mem_ok(a4, 4)) return err(EFAULT);
timeval tv{};
socklen_t len = sizeof tv;
if (getsockopt(static_cast<int>(a0), SOL_SOCKET, static_cast<int>(a2), &tv, &len) < 0) return err(errno);
Timeval32 o{static_cast<std::int32_t>(tv.tv_sec), static_cast<std::int32_t>(tv.tv_usec)};
std::memcpy(m.host(a3), &o, sizeof o);
*m.ptr<std::uint32_t>(a4) = sizeof o;
return 0;
}
return res(getsockopt(static_cast<int>(a0), static_cast<int>(a1), static_cast<int>(a2), H(a3), static_cast<socklen_t*>(H(a4))));
}
case 296:
case 297:
return res(guest_message(t, nr, static_cast<int>(a0), a1, static_cast<int>(a2)));
case 365:
case 374: {
const bool receive = nr == 365;
const std::uint32_t count = std::min<std::uint32_t>(a2, IOV_MAX);
if (count && !mem_ok(a1, static_cast<std::uint32_t>(count * sizeof(MmsghdrArm)))) return err(EFAULT);
timespec end{};
if (receive && a4) {
if (!time_ok(a4)) return err(EFAULT);
const timespec wait = get_time(a4);
clock_gettime(CLOCK_MONOTONIC, &end);
end.tv_sec += wait.tv_sec + (end.tv_nsec + wait.tv_nsec) / 1000000000;
end.tv_nsec = (end.tv_nsec + wait.tv_nsec) % 1000000000;
}
int flags = static_cast<int>(a3) & ~MSG_WAITFORONE;
std::uint32_t done = 0;
for (; done < count; ++done) {
const gaddr at = a1 + static_cast<gaddr>(done * sizeof(MmsghdrArm));
long n = guest_message(t, receive ? 297 : 296, static_cast<int>(a0), at, flags);
if (n < 0) {
if (done) break;
return err(errno);
}
*m.ptr<std::uint32_t>(at + offsetof(MmsghdrArm, len)) = static_cast<std::uint32_t>(n);
if (receive && (a3 & MSG_WAITFORONE)) flags |= MSG_DONTWAIT;
if (receive && a4) {
timespec now{};
clock_gettime(CLOCK_MONOTONIC, &now);
if (now.tv_sec > end.tv_sec || (now.tv_sec == end.tv_sec && now.tv_nsec >= end.tv_nsec)) {
++done;
break;
}
}
}
return done;
}
case 0xf0001:
t.fatal("breakpoint system call", r[15]);
case 0xf0002:
if (a1 > a0) invalidate_code(a0, a1 - a0);
return 0;
case 0xf0005:
t.tls = a0;
return 0;
default:
if (first_time(nr)) log("arm32: unhandled system call %u (r0 %#x r1 %#x r2 %#x) at pc %#x", nr, a0, a1, a2, r[15]);
return err(ENOSYS);
}
}
}
