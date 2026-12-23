#pragma once
#include "gl_bridge.h"
#include <algorithm>
#include <atomic>
#include <tuple>
namespace arm32{
inline std::atomic<void*> g_gl_entries[0x1000];
inline unsigned gl_index(Thread& t){return t.call_reg(7)&0xfff;}
inline void* gl_entry(unsigned index){
void* f=g_gl_entries[index].load(std::memory_order_relaxed);
if(f)[[likely]]return f;
f=gl_proc(gl_name(index));
g_gl_entries[index].store(f,std::memory_order_relaxed);
return f;
}
template<char K>auto gl_read(Words& w){
if constexpr(K=='p')return gl_ptr(w.u32());
else if constexpr(K=='l')return w.u64();
else if constexpr(K=='n')return static_cast<std::int64_t>(static_cast<std::int32_t>(w.u32()));
else if constexpr(K=='f')return as_float(w.u32());
else return w.u32();
}
template<char K>auto gl_returned(){
if constexpr(K=='v')return;
else if constexpr(K=='b')return std::uint8_t{};
else if constexpr(K=='l')return std::uint64_t{};
else if constexpr(K=='f')return float{};
else return std::uint32_t{};
}
template<char K>using GlArg=decltype(gl_read<K>(std::declval<Words&>()));
template<char R,char... A>using GlFn=decltype(gl_returned<R>())(*)(GlArg<A>...);
inline std::uint64_t gl_none(Thread& t){return gl_missing(gl_name(gl_index(t)));}
template<char R,char... A>std::uint64_t gl_call(Thread& t){
const unsigned index=gl_index(t);
auto f=reinterpret_cast<GlFn<R,A...>>(gl_entry(index));
if(!f)return gl_missing(gl_name(index));
Words w{t};
std::tuple<GlArg<A>...> a{gl_read<A>(w)...};
if constexpr(R=='v'){std::apply(f,a);return 0;}
else if constexpr(R=='f')return float_bits(std::apply(f,a));
else return std::apply(f,a);
}
template<class... A>std::uint64_t gl_watch(Thread& t,void(*watch)(void(*)(A...),A...)){
const unsigned index=gl_index(t);
auto f=reinterpret_cast<void(*)(A...)>(gl_entry(index));
if(!f)return gl_missing(gl_name(index));
Words w{t};
auto read=[&]<class T>(T*){
if constexpr(std::is_pointer_v<T>)return static_cast<T>(gl_ptr(w.u32()));
else return static_cast<T>(w.u32());
};
std::tuple<A...> a{read(static_cast<A*>(nullptr))...};
std::apply([&](A... x){watch(f,x...);},a);
return 0;
}
template<auto W>std::uint64_t gl_watched(Thread& t){return gl_watch(t,W);}
}
