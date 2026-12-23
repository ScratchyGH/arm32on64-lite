#pragma once
#include "guest.h"
#include <cstddef>
struct ANativeActivity;
namespace arm32 {
bool native_activity_create(ANativeActivity* host, gaddr on_create, const void* saved, std::size_t saved_size);
}
