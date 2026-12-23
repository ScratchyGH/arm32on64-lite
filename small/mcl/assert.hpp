#pragma once
#include <cstdio>
#include <exception>
#include <fmt/format.h>
#include <stdexcept>
#include <type_traits>
#include "mcl/hint/assume.hpp"
namespace mcl::detail{
[[noreturn,gnu::cold,gnu::noinline]]inline void stop(const char* file,int line){
std::fprintf(stderr,"dynarmic stopped at %s:%d\n",file,line);
std::terminate();
}
}
#define ASSERT(...) do{if(!(__VA_ARGS__))[[unlikely]]::mcl::detail::stop(__FILE_NAME__,__LINE__);}while(0)
#define ASSERT_MSG(expr,...) ASSERT(expr)
#define ASSERT_FALSE(...) ::mcl::detail::stop(__FILE_NAME__,__LINE__)
#define UNREACHABLE() ASSERT_FALSE()
#define DEBUG_ASSERT(expr) ASSUME(expr)
#define DEBUG_ASSERT_MSG(expr,...) ASSUME(expr)
