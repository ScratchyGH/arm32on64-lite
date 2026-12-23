#include "runtime.h"
#include <android/log.h>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <unistd.h>
namespace arm32{
bool g_trace=false;
bool g_stats=false;
void exit_now(int code){
std::fflush(stdout);
std::fflush(stderr);
_exit(code);
}
void log(const char* fmt,...){
const int saved_errno=errno;
char buf[1025];
va_list ap;
va_start(ap,fmt);
std::vsnprintf(buf,sizeof buf-1,fmt,ap);
va_end(ap);
const std::size_t length=std::strlen(buf);
buf[length]='\n';
(void)!write(2,buf,length+1);
buf[length]=0;
__android_log_write(ANDROID_LOG_INFO,"arm32",buf);
errno=saved_errno;
}
}
