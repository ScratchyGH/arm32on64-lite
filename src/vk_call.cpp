#include "vk_bridge.h"
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
namespace arm32{
namespace{
enum Move:std::uint16_t{kCopy,kPlace,kChain,kObject,kShort,kWindow,kBuffer,kObjects,kList,kAddresses,kPointers};
enum Take:std::uint8_t{kWord,kLong,kFloat,kPointer,kOne,kNone,kNativeWindow,kHardware,kSize,kMany,kStructs,kNewObjects,kFill};
struct VkStep{std::uint16_t move,guest,host,extra,shape;};
struct VkShape{std::uint16_t first,steps,guest,host;};
struct VkLink{std::uint32_t type;std::uint16_t shape;};
template<std::size_t N>consteval std::array<VkLink,N> vk_sorted(std::array<VkLink,N> a){
std::sort(a.begin(),a.end(),[](auto& x,auto& y){return x.type<y.type;});
return a;
}
}
#include "vk_tables.h"
namespace{
using Byte=unsigned char;
struct Scratch{
alignas(16) Byte near_[6144];
std::size_t used=0;
std::vector<std::unique_ptr<std::max_align_t[]>> far_;
struct Later{std::uint32_t shape,at;const Byte* host;};
Later back[24];
std::size_t backs=0;
std::vector<Later> more;
Byte* make(std::size_t size){
size=std::max<std::size_t>((size+15)&~std::size_t{15},16);
Byte* p;
if(size<=sizeof near_-used){p=near_+used;used+=size;}
else p=reinterpret_cast<Byte*>(far_.emplace_back(new std::max_align_t[size/sizeof(std::max_align_t)+1]).get());
std::memset(p,0,size);
return p;
}
void later(Later l){if(backs<std::size(back))back[backs++]=l;else more.push_back(l);}
};
template<class T>T load(const void* p){T v;std::memcpy(&v,p,sizeof v);return v;}
template<class T>void store(void* p,T v){std::memcpy(p,&v,sizeof v);}
void copy(Byte* to,const Byte* from,std::size_t n){
if(n>48||n&3){std::memcpy(to,from,n);return;}
for(;n>=8;n-=8,to+=8,from+=8)store(to,load<std::uint64_t>(from));
if(n)store(to,load<std::uint32_t>(from));
}
void* named(Move kind,std::uint32_t handle){return handles().get(kind==kWindow?HandleKind::kWindow:HandleKind::kHardwareBuffer,handle);}
void take(const VkShape& shape,Byte* h,const Byte* g,Scratch& s);
Byte* list(unsigned which,std::uint32_t at,std::size_t n,Scratch& s){
if(!at)return nullptr;
const VkShape& shape=kVkShapes[which];
Byte* h=s.make(shape.host*n);
auto* g=static_cast<const Byte*>(guest_ptr(at));
for(std::size_t i=0;i<n;i++)take(shape,h+shape.host*i,g+shape.guest*i,s);
return h;
}
void* objects(std::uint32_t at,std::size_t n,Scratch& s){
if(!at)return nullptr;
auto** h=reinterpret_cast<void**>(s.make(8*n));
auto* g=static_cast<const std::uint32_t*>(guest_ptr(at));
for(std::size_t i=0;i<n;i++)h[i]=vk_object(g[i]);
return h;
}
void unknown(std::uint32_t type){
static std::mutex lock;
static std::vector<std::uint32_t> told;
std::lock_guard<std::mutex> l(lock);
if(std::find(told.begin(),told.end(),type)!=told.end())return;
told.push_back(type);
log("arm32: vulkan: structure %u is left out",type);
}
const void* chain(std::uint32_t at,Scratch& s){
const void* first=nullptr;
Byte* last=nullptr;
while(at){
auto* g=static_cast<const Byte*>(guest_ptr(at));
const auto type=load<std::uint32_t>(g);
auto* i=std::lower_bound(kVkLinks.data(),kVkLinks.data()+kVkLinks.size(),type,[](const VkLink& l,std::uint32_t t){return l.type<t;});
if(i!=kVkLinks.data()+kVkLinks.size()&&i->type==type){
const VkShape& shape=kVkShapes[i->shape];
Byte* h=s.make(shape.host);
take({static_cast<std::uint16_t>(shape.first+2),static_cast<std::uint16_t>(shape.steps-2),shape.guest,shape.host},h,g,s);
store(h,type);
s.later({i->shape,at,h});
if(last)store<const void*>(last+8,h);
else first=h;
last=h;
}else unknown(type);
at=load<std::uint32_t>(g+4);
}
return first;
}
void take(const VkShape& shape,Byte* h,const Byte* g,Scratch& s){
const VkStep* e=kVkSteps+shape.first;
for(auto* end=e+shape.steps;e!=end;e++){
if(e->move==kCopy){copy(h+e->host,g+e->guest,e->extra);continue;}
const auto at=load<std::uint32_t>(g+e->guest);
const std::size_t n=e->move<kObjects?0:e->extra==0xffff?1:load<std::uint32_t>(g+e->extra);
void* to=nullptr;
switch(e->move){
case kPlace:to=guest_ptr(at);break;
case kChain:to=const_cast<void*>(chain(at,s));break;
case kObject:to=vk_object(at);break;
case kShort:to=reinterpret_cast<void*>(std::uintptr_t{at});break;
case kWindow:case kBuffer:to=named(static_cast<Move>(e->move),at);break;
case kObjects:to=objects(at,n,s);break;
case kList:to=list(e->shape,at,n,s);break;
default:if(at){
auto** all=reinterpret_cast<void**>(s.make(8*n));
auto* from=static_cast<const std::uint32_t*>(guest_ptr(at));
for(std::size_t i=0;i<n;i++)all[i]=e->move==kPointers?list(e->shape,from[i],1,s):guest_ptr(from[i]);
to=all;
}
}
store(h+e->host,to);
}
}
void give(const VkShape& shape,Byte* g,const Byte* h){
const VkStep* e=kVkSteps+shape.first;
for(auto* end=e+shape.steps;e!=end;e++){
if(e->move==kCopy)copy(g+e->guest,h+e->host,e->extra);
else if(e->move==kObject)store(g+e->guest,vk_handle(load<void*>(h+e->host)));
else if(e->move==kShort)store(g+e->guest,static_cast<std::uint32_t>(load<std::uint64_t>(h+e->host)));
}
}
std::atomic<PFN_vkVoidFunction> g_entries[std::size(kVkStart)];
}
bool vk_hidden(const char* name){return std::any_of(std::begin(kVkHidden),std::end(kVkHidden),[&](auto* h){return !std::strcmp(h,name);});}
std::uint64_t vk_call(Thread& t){
const unsigned index=t.call_reg(7)&0xfff;
const std::uint8_t* code=kVkCode+kVkStart[index];
const unsigned kind=*code++,params=*code++;
auto f=g_entries[index].load(std::memory_order_relaxed);
if(!f)[[unlikely]]{
f=vk_entry(kVkNames+kVkNameAt[index]);
if(!f)return kind==1?static_cast<std::uint32_t>(VK_ERROR_EXTENSION_NOT_PRESENT):0;
g_entries[index].store(f,std::memory_order_relaxed);
}
Words w{t};
std::uint64_t a[16]{};
float real[8]{};
unsigned ints=0,reals=0,waiting=0;
struct Wait{std::uint8_t take,arg;std::uint16_t shape;const std::uint8_t* count;std::uint32_t most;}wait[8];
for(unsigned i=0;i<params;i++){
const auto take=*code++;
if(take==kFloat){real[reals++]=as_float(w.u32());continue;}
auto& x=a[ints];
auto pointer=[&](const void* p){x=reinterpret_cast<std::uintptr_t>(p);};
switch(take){
case kWord:x=w.u32();break;
case kLong:x=w.u64();break;
case kPointer:pointer(guest_ptr(w.u32()));break;
case kOne:pointer(vk_object(w.u32()));break;
case kNone:w.u32();break;
case kNativeWindow:pointer(named(kWindow,w.u32()));break;
case kHardware:pointer(named(kBuffer,w.u32()));break;
default:{
Wait& o=wait[waiting++]={take,static_cast<std::uint8_t>(ints),0,nullptr,0};
if(take==kStructs||take==kFill){o.shape=static_cast<std::uint16_t>(code[0]|code[1]<<8);code+=2;}
if(take!=kSize){o.count=code;code+=4;}
x=w.u32();
}
}
ints++;
}
Scratch s;
auto count=[&](const std::uint8_t* c)->std::uint32_t{
if(!c[0])return 1;
const auto v=a[c[1]];
if(c[0]==1)return static_cast<std::uint32_t>(v);
return v?*reinterpret_cast<const std::uint32_t*>(v+(c[2]|c[3]<<8)):0;
};
std::uint32_t raw[8];
for(unsigned i=0;i<waiting;i++){
Wait& o=wait[i];
auto& x=a[o.arg];
raw[i]=static_cast<std::uint32_t>(x);
void* p=nullptr;
if(!raw[i]){}
else if(o.take==kSize){p=s.make(8);store(p,std::uint64_t{*static_cast<std::uint32_t*>(guest_ptr(raw[i]))});}
else{
o.most=count(o.count);
if(o.take==kMany)p=objects(raw[i],o.most,s);
else if(o.take==kNewObjects)p=s.make(std::size_t{8}*o.most);
else p=list(o.shape,raw[i],o.most,s);
}
x=reinterpret_cast<std::uintptr_t>(p);
}
std::uint64_t r;
if(!reals&&ints<=8)r=reinterpret_cast<std::uint64_t(*)(std::uint64_t,std::uint64_t,std::uint64_t,std::uint64_t,std::uint64_t,std::uint64_t,std::uint64_t,std::uint64_t)>(f)(a[0],a[1],a[2],a[3],a[4],a[5],a[6],a[7]);
else{
using U=std::uint64_t;
r=reinterpret_cast<U(*)(U,U,U,U,U,U,U,U,float,float,float,float,float,float,float,float,U,U,U,U,U,U,U,U)>(f)(a[0],a[1],a[2],a[3],a[4],a[5],a[6],a[7],real[0],real[1],real[2],real[3],real[4],real[5],real[6],real[7],a[8],a[9],a[10],a[11],a[12],a[13],a[14],a[15]);
}
for(unsigned i=0;i<waiting;i++){
const Wait& o=wait[i];
if(!raw[i])continue;
auto* to=static_cast<Byte*>(guest_ptr(raw[i]));
auto* from=reinterpret_cast<const Byte*>(a[o.arg]);
if(o.take==kSize)store(to,static_cast<std::uint32_t>(load<std::uint64_t>(from)));
else if(o.take==kNewObjects&&(kind!=1||static_cast<std::int32_t>(r)>=0))for(std::uint32_t n=std::min(o.most,count(o.count)),k=0;k<n;k++)store(to+4*k,vk_handle(load<void*>(from+8*k)));
else if(o.take==kFill){
const VkShape& shape=kVkShapes[o.shape];
for(std::uint32_t k=0;k<o.most;k++)give(shape,to+shape.guest*k,from+shape.host*k);
}
}
if(std::any_of(wait,wait+waiting,[](auto& o){return o.take==kFill;})){
auto settle=[](const Scratch::Later& l){give(kVkShapes[l.shape],static_cast<Byte*>(guest_ptr(l.at)),l.host);};
std::for_each(s.back,s.back+s.backs,settle);
std::for_each(s.more.begin(),s.more.end(),settle);
}
return kind==0?0:kind==3?r:static_cast<std::uint32_t>(r);
}
}
