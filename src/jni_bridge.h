#pragma once
#include "guest.h"
#include <initializer_list>
#include <jni.h>
namespace arm32 {
void jni_init(JavaVM* vm);
gaddr jni_guest_vm();
gaddr jni_guest_env();
void jni_set_env(JNIEnv* env);
jint jni_call_onload(gaddr fn);
std::uint64_t jni_call_native(gaddr fn, std::initializer_list<std::uint32_t> args);
std::uint32_t jni_new_global(jobject o);
void jni_delete_global(std::uint32_t handle);
void jni_bind_exports(JNIEnv* e, gaddr handle, const std::string& file);
bool jni_unity_has_focus();
void focus_watch_start(JavaVM* vm, JNIEnv* env);
JNIEnv* jni_env();
jobject jni_object(std::uint32_t handle);
std::uint32_t jni_local(jobject o);
}
