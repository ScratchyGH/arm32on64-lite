#include "vk_bridge.h"
#include <dlfcn.h>
#include <atomic>
#include <mutex>
namespace arm32{
namespace{
std::mutex g_objects_lock;
std::unordered_map<const void*,std::uint32_t> g_numbers;
std::array<std::atomic<void*>,1u<<16> g_objects;
std::uint32_t g_next=1;
VkInstance g_instance=nullptr;
void* library(){
static void* lib=dlopen("libvulkan.so",RTLD_NOW|RTLD_LOCAL);
return lib;
}
struct Block{std::uint64_t size=0;gaddr at=0;gaddr base=0;std::uint32_t length=0;};
std::mutex g_memory_lock;
std::unordered_map<std::uint64_t,Block> g_memory;
template<class F>F host(const char* name){return reinterpret_cast<F>(vk_entry(name));}
std::uint32_t code(VkResult r){return static_cast<std::uint32_t>(r);}
std::uint32_t show(VkDevice device,VkDeviceMemory memory,std::uint64_t offset,std::uint64_t size,std::uint32_t out){
auto map=host<PFN_vkMapMemory>("vkMapMemory");
const auto key=reinterpret_cast<std::uint64_t>(memory);
std::lock_guard<std::mutex> l(g_memory_lock);
Block& m=g_memory[key];
if(size==VK_WHOLE_SIZE)size=m.size>offset?m.size-offset:0;
void* p=nullptr;
const VkResult r=map(device,memory,offset,size,0,&p);
if(r!=VK_SUCCESS)return code(r);
gaddr at=gmem().guest(p);
if(!at){
const std::int64_t lent=gmem().lend(p,size,"[vulkan]");
if(lent<0){
static std::atomic<bool> told{false};
if(!told.exchange(true))log("arm32: vulkan: no room to show %llu bytes",static_cast<unsigned long long>(size));
host<PFN_vkUnmapMemory>("vkUnmapMemory")(device,memory);
return code(VK_ERROR_MEMORY_MAP_FAILED);
}
at=static_cast<gaddr>(lent);
m.base=at;
m.length=static_cast<std::uint32_t>(size);
}
m.at=at;
if(out)*gmem().ptr<std::uint32_t>(out)=at;
return code(VK_SUCCESS);
}
void hide(VkDeviceMemory memory){
std::lock_guard<std::mutex> l(g_memory_lock);
auto i=g_memory.find(reinterpret_cast<std::uint64_t>(memory));
if(i==g_memory.end()||!i->second.length)return;
Block& m=i->second;
const gaddr start=m.base&~0xfffu;
gmem().unmap(start,((m.base+m.length+0xfff)&~0xfffu)-start);
m.length=0;
m.at=m.base=0;
}
bool hidden(const char* name){
for(auto* h=kVkHidden;*h;h++)if(!std::strcmp(*h,name))return true;
return false;
}
template<class F>std::uint64_t extensions(F query,std::uint32_t count_at,std::uint32_t list_at){
std::uint32_t n=0;
VkResult r=query(&n,nullptr);
if(r<0)return code(r);
std::vector<VkExtensionProperties> all(n);
r=query(&n,all.data());
if(r<0)return code(r);
all.resize(n);
all.erase(std::remove_if(all.begin(),all.end(),[](auto& e){return hidden(e.extensionName);}),all.end());
auto* count=gmem().ptr<std::uint32_t>(count_at);
if(!list_at){*count=static_cast<std::uint32_t>(all.size());return 0;}
const std::uint32_t fit=std::min<std::uint32_t>(*count,static_cast<std::uint32_t>(all.size()));
std::memcpy(guest_ptr(list_at),all.data(),fit*sizeof(VkExtensionProperties));
*count=fit;
return code(fit<all.size()?VK_INCOMPLETE:VK_SUCCESS);
}
std::uint64_t offered(Thread& t){
Words w{t};
auto* name=static_cast<const char*>(guest_ptr(w.u32()));
return vk_entry(name)?1:0;
}
std::uint64_t map_memory(Thread& t){
Words w{t};
auto device=static_cast<VkDevice>(vk_object(w.u32()));
auto memory=reinterpret_cast<VkDeviceMemory>(w.u64());
const std::uint64_t offset=w.u64(),size=w.u64();
w.u32();
return show(device,memory,offset,size,w.u32());
}
struct MapInfo{std::uint32_t type,next,flags,pad;std::uint64_t memory,offset,size;};
std::uint64_t map_memory2(Thread& t){
Words w{t};
auto device=static_cast<VkDevice>(vk_object(w.u32()));
auto* info=static_cast<const MapInfo*>(guest_ptr(w.u32()));
return show(device,reinterpret_cast<VkDeviceMemory>(info->memory),info->offset,info->size,w.u32());
}
struct UnmapInfo{std::uint32_t type,next,flags,pad;std::uint64_t memory;};
std::uint64_t unmap_memory2(Thread& t){
Words w{t};
auto device=static_cast<VkDevice>(vk_object(w.u32()));
auto memory=reinterpret_cast<VkDeviceMemory>(static_cast<const UnmapInfo*>(guest_ptr(w.u32()))->memory);
hide(memory);
host<PFN_vkUnmapMemory>("vkUnmapMemory")(device,memory);
return 0;
}
}
PFN_vkVoidFunction vk_entry(const char* name){
static auto get=reinterpret_cast<PFN_vkGetInstanceProcAddr>(library()?dlsym(library(),"vkGetInstanceProcAddr"):nullptr);
if(!get)return nullptr;
if(auto f=reinterpret_cast<PFN_vkVoidFunction>(dlsym(library(),name)))return f;
return g_instance?get(g_instance,name):nullptr;
}
std::uint32_t vk_handle(const void* object){
if(!object)return 0;
std::lock_guard<std::mutex> l(g_objects_lock);
auto [i,fresh]=g_numbers.try_emplace(object,0);
if(fresh){
if(g_next>=g_objects.size())g_next=1;
if(void* old=g_objects[g_next].exchange(const_cast<void*>(object)))g_numbers.erase(old);
g_numbers[object]=g_next++;
}
return 0x50000000u|g_numbers[object];
}
void* vk_object(std::uint32_t h){return (h>>16)==0x5000?g_objects[h&0xffff].load(std::memory_order_acquire):nullptr;}
std::uint64_t vk_vkCreateInstance(Thread& t){
const std::uint64_t r=plain_vkCreateInstance(t);
if(!static_cast<std::uint32_t>(r))g_instance=static_cast<VkInstance>(vk_object(*gmem().ptr<std::uint32_t>(t.arg(2))));
return r;
}
std::uint64_t vk_vkEnumerateInstanceExtensionProperties(Thread& t){
Words w{t};
auto* layer=static_cast<const char*>(guest_ptr(w.u32()));
const std::uint32_t count=w.u32(),list=w.u32();
return extensions([&](std::uint32_t* n,VkExtensionProperties* p){return host<PFN_vkEnumerateInstanceExtensionProperties>("vkEnumerateInstanceExtensionProperties")(layer,n,p);},count,list);
}
std::uint64_t vk_vkEnumerateDeviceExtensionProperties(Thread& t){
Words w{t};
auto device=static_cast<VkPhysicalDevice>(vk_object(w.u32()));
auto* layer=static_cast<const char*>(guest_ptr(w.u32()));
const std::uint32_t count=w.u32(),list=w.u32();
return extensions([&](std::uint32_t* n,VkExtensionProperties* p){return host<PFN_vkEnumerateDeviceExtensionProperties>("vkEnumerateDeviceExtensionProperties")(device,layer,n,p);},count,list);
}
std::uint64_t vk_vkAllocateMemory(Thread& t){
const std::uint64_t size=*gmem().ptr<std::uint64_t>(t.arg(1)+8);
const std::uint64_t r=plain_vkAllocateMemory(t);
if(!static_cast<std::uint32_t>(r)){
std::lock_guard<std::mutex> l(g_memory_lock);
g_memory[*gmem().ptr<std::uint64_t>(t.arg(3))]=Block{size};
}
return r;
}
std::uint64_t vk_vkFreeMemory(Thread& t){
const std::uint64_t memory=t.arg(2)|std::uint64_t{t.arg(3)}<<32;
hide(reinterpret_cast<VkDeviceMemory>(memory));
{
std::lock_guard<std::mutex> l(g_memory_lock);
g_memory.erase(memory);
}
return plain_vkFreeMemory(t);
}
std::uint64_t vk_vkUnmapMemory(Thread& t){
hide(reinterpret_cast<VkDeviceMemory>(t.arg(2)|std::uint64_t{t.arg(3)}<<32));
return plain_vkUnmapMemory(t);
}
void vk_register(){
if(!library())return;
vk_register_generated();
register_host_fn(0x10fff0,&offered);
register_host_fn(0x10fff1,&map_memory);
register_host_fn(0x10fff2,&map_memory2);
register_host_fn(0x10fff3,&unmap_memory2);
}
}
