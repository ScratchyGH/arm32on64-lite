#include "gl_bridge.h"
#include "vk_bridge.h"
#include "jni_bridge.h"
#include "native_activity.h"
#include "settings.h"
#include <algorithm>
#include <cctype>
#include <android/native_activity.h>
#include <climits>
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <mutex>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
namespace arm32 {
namespace {
std::once_flag g_start_once;
bool g_started = false;
std::string g_dir;
bool exists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }
std::string app_path(const std::string& path) {
if (path.rfind("/system/bin/", 0) == 0) return g_dir + "/libarm32s-" + path.substr(12) + ".so";
if (path.rfind("/system/lib/", 0) == 0) return g_dir + "/libarm32s-" + path.substr(12);
if (path.rfind("/arm32/lib/", 0) == 0) return g_dir + "/libarm32g-" + path.substr(11);
if (path.size() > g_dir.size() + 1 && path.compare(0, g_dir.size() + 1, g_dir + "/") == 0) {
std::string file = path.substr(g_dir.size() + 1);
if (file.find('/') == std::string::npos && file.rfind("libarm32", 0) != 0) {
std::string guest = g_dir + "/libarm32g-" + file;
if (exists(guest)) return guest;
}
}
return path;
}
constexpr std::string_view kProxyMark = "\narm32on64 proxy for ";
std::string stands_for(const std::string& path, bool follow) {
const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | (follow ? 0 : O_NOFOLLOW));
if (fd < 0) return "";
char end[kProxyMark.size() + NAME_MAX];
struct stat st {};
ssize_t n = 0;
if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) n = pread(fd, end, sizeof end, std::max<off_t>(0, st.st_size - static_cast<off_t>(sizeof end)));
close(fd);
if (n <= 0) return "";
const std::string_view text(end, static_cast<std::size_t>(n));
const std::size_t at = text.rfind(kProxyMark);
if (at == std::string_view::npos) return "";
const std::string_view name = text.substr(at + kProxyMark.size());
return name.find('/') == std::string_view::npos ? std::string(name) : "";
}
std::string app_contents(const std::string& host, bool follow) {
if (host.find(".so", host.rfind('/') + 1) == std::string::npos || host.rfind(g_dir + "/libarm32", 0) == 0) return host;
const std::string name = stands_for(host, follow);
if (name.empty()) return host;
const std::string guest = g_dir + "/libarm32g-" + name;
return exists(guest) ? guest : host;
}
std::string app_name(const std::string& host) {
std::string g = g_dir + "/libarm32g-", s = g_dir + "/libarm32s-";
if (host.rfind(g, 0) == 0) return g_dir + "/" + host.substr(g.size());
if (host.rfind(s, 0) == 0) return "/system/lib/" + host.substr(s.size());
return host;
}
std::string app_code_cache() {
for (const std::string& data : app_data_folders()) {
const std::string folder = data + "/code_cache";
struct stat st {};
if (stat(folder.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) return folder;
}
return {};
}
std::string process_file_name() {
char buffer[256] = {};
const int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
if (fd >= 0) {
(void)!read(fd, buffer, sizeof buffer - 1);
close(fd);
}
std::string name = buffer;
for (char& c : name) {
if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_') c = '_';
}
return name.empty() ? app_package() : name;
}
void copy_java_env(JavaVM* vm, const char* name) {
JNIEnv* env = nullptr;
if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return;
jclass os = env->FindClass("android/system/Os");
jmethodID get = os ? env->GetStaticMethodID(os, "getenv", "(Ljava/lang/String;)Ljava/lang/String;") : nullptr;
if (!get) {
env->ExceptionClear();
if (os) env->DeleteLocalRef(os);
return;
}
jstring key = env->NewStringUTF(name);
auto value = static_cast<jstring>(env->CallStaticObjectMethod(os, get, key));
if (env->ExceptionCheck()) {
env->ExceptionClear();
value = nullptr;
}
if (value) {
if (const char* text = env->GetStringUTFChars(value, nullptr)) {
setenv(name, text, 1);
env->ReleaseStringUTFChars(value, text);
}
env->DeleteLocalRef(value);
}
env->DeleteLocalRef(key);
env->DeleteLocalRef(os);
}
bool start(JavaVM* vm) {
std::call_once(g_start_once, [&] {
Dl_info here{};
dladdr(reinterpret_cast<const void*>(&app_path), &here);
const std::string self = here.dli_fname ? here.dli_fname : "";
g_dir = self.substr(0, self.rfind('/'));
copy_java_env(vm, "ARM32ON64_APP_DATA");
settings_load();
Guest& g = Guest::get();
g.proc.path_hook = app_path;
g.proc.name_hook = app_name;
g.proc.content_hook = app_contents;
const bool exact = setting("accuracy") == "exact";
g.proc.fastmem = !exact && setting_on("fastmem", true);
g.proc.mem.host_guards = g.proc.fastmem;
g.proc.fast_neon = !exact && setting_on("fastneon", true);
g.proc.fast_atomics = !exact && setting_on("fastatomics", true);
g.proc.fp_flags = exact;
if (exact || !g.proc.fastmem || !g.proc.fast_neon || !g.proc.fast_atomics) {
log("arm32: accuracy: fastmem %s, fast NEON %s, fast atomics %s, FPSCR flags %s", g.proc.fastmem ? "on" : "off",
g.proc.fast_neon ? "on" : "off", g.proc.fast_atomics ? "on" : "off", g.proc.fp_flags ? "exact" : "ignored");
}
const bool check = setting("codecache") == "check";
if (check || setting_on("codecache", true)) {
const std::string folder = app_code_cache();
if (!folder.empty()) open_kept_blocks(g.proc, folder + "/arm32on64", process_file_name(), check);
else log("arm32: code cache: off, the app has no code_cache folder");
} else {
log("arm32: code cache: off (codecache=off)");
}
std::string error;
g_started = g.start(g_dir, "/system/bin/arm32-agent",
{"PATH=/system/bin", "ANDROID_ROOT=/system", "ANDROID_DATA=/data", "LD_LIBRARY_PATH=/arm32/lib"}, error);
if (!g_started) {
log("arm32: cannot start the guest: %s", error.c_str());
return;
}
jni_init(vm);
gl_register();
egl_register();
vk_register();
android_register();
android_newer_register();
input_register();
native_activity_register();
opensl_register();
pixels_register();
aaudio_register();
media_register();
start_diagnostics(g.proc);
JNIEnv* env = nullptr;
if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) {
focus_watch_start(vm, env);
}
});
return g_started;
}
gaddr load(const std::string& name) {
Guest& g = Guest::get();
if (g_trace) log("trace: loading the 32-bit %s", name.c_str());
gaddr h = g.dlopen(g_dir + "/" + name, RTLD_NOW);
if (!h) log("arm32: cannot load the 32-bit %s: %s", name.c_str(), g.dlerror().c_str());
return h;
}
std::string library_of(const char* self) {
const std::string path = self ? self : "";
const std::string name = stands_for(path, true);
return name.empty() ? path.substr(path.rfind('/') + 1) : name;
}
}
}
extern "C" __attribute__((visibility("default"))) jint arm32_proxy_onload(JavaVM* vm, const char* self_path) {
using namespace arm32;
const std::string name = library_of(self_path);
if (!start(vm)) return JNI_ERR;
Guest& g = Guest::get();
gaddr h = load(name);
if (!h) return JNI_ERR;
JNIEnv* env = nullptr;
if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) jni_bind_exports(env, h, g_dir + "/libarm32g-" + name);
gaddr onload = g.dlsym(h, "JNI_OnLoad");
jint version = onload ? jni_call_onload(onload) : JNI_VERSION_1_6;
if (g_trace) log("trace: %s loaded, JNI_OnLoad returned %#x", name.c_str(), version);
return version;
}
extern "C" __attribute__((visibility("default"))) void arm32_proxy_native_activity(ANativeActivity* activity, void* saved,
std::size_t saved_size, const char* self_path) {
using namespace arm32;
const std::string name = library_of(self_path);
gaddr h = start(activity->vm) ? load(name) : 0;
gaddr on_create = h ? Guest::get().dlsym(h, "ANativeActivity_onCreate") : 0;
if (h && !on_create) log("arm32: the 32-bit %s has no ANativeActivity_onCreate", name.c_str());
if (g_trace && on_create) log("trace: starting the native activity of the 32-bit %s", name.c_str());
if (!on_create || !native_activity_create(activity, on_create, saved, saved_size)) {
log("arm32: the native activity of %s cannot start", name.c_str());
ANativeActivity_finish(activity);
}
}
