#include <cstddef>
#include <dlfcn.h>
#include <jni.h>
struct ANativeActivity;
extern "C" jint arm32_proxy_onload(JavaVM* vm, const char* self_path);
extern "C" void arm32_proxy_native_activity(ANativeActivity* activity, void* saved, std::size_t saved_size, const char* self_path);
static const char* self_path(const void* symbol) {
Dl_info info{};
dladdr(symbol, &info);
return info.dli_fname;
}
extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
return arm32_proxy_onload(vm, self_path(reinterpret_cast<const void*>(&JNI_OnLoad)));
}
extern "C" JNIEXPORT void ANativeActivity_onCreate(ANativeActivity* activity, void* saved, std::size_t saved_size) {
arm32_proxy_native_activity(activity, saved, saved_size, self_path(reinterpret_cast<const void*>(&ANativeActivity_onCreate)));
}
