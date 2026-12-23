#include <cstddef>
extern "C" [[gnu::visibility("hidden")]] char* __cxa_demangle(const char*,char*,std::size_t*,int* status){
if(status)*status=-2;
return nullptr;
}
