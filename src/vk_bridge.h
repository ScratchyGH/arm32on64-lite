#pragma once
#include "gl_bridge.h"
#include "vk_wrapped.h"
#include <algorithm>
#include <memory>
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
namespace arm32{
PFN_vkVoidFunction vk_entry(const char* name);
std::uint32_t vk_handle(const void* object);
void* vk_object(std::uint32_t handle);
void vk_register();
void vk_register_generated();
extern const char* const kVkHidden[];
}
