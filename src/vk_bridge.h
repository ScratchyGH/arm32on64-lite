#pragma once
#include "gl_bridge.h"
#include "vk_wrapped.h"
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
namespace arm32{
PFN_vkVoidFunction vk_entry(const char* name);
std::uint32_t vk_handle(const void* object);
void* vk_object(std::uint32_t handle);
bool vk_hidden(const char* extension);
std::uint64_t vk_call(Thread& t);
void vk_register();
void vk_register_generated();
}
