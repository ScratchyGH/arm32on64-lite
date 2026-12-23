#pragma once
#include <functional>
#include <string>
namespace arm32 {
bool gl_withheld_extension(const char* name);
bool gl_withheld_function(const char* name);
std::string gl_offered_extensions(const char* list);
using GlNameAt = std::function<const char*(unsigned)>;
unsigned gl_offered_count(unsigned count, const GlNameAt& name);
unsigned gl_driver_index(unsigned index, unsigned count, const GlNameAt& name);
std::string egl_offered_extensions(const char* list);
bool egl_offered_extension(const char* name);
}
