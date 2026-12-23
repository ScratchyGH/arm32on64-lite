#pragma once
#include "runtime.h"
#include <android/looper.h>
namespace arm32 {
struct LooperCallback {
ALooper_callbackFunc fn;
void* data;
};
LooperCallback add_looper_callback(gaddr fn, gaddr data);
void keep_looper_callback(const LooperCallback& cb, const void* owner, int fd);
void drop_looper_callback(const LooperCallback& cb);
void drop_looper_callback(const void* owner, int fd);
}
