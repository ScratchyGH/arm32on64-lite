#include "settings.h"
#include "runtime.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
namespace arm32{
const std::string& app_package(){
static const std::string package=[]{
char line[256];
int fd=open("/proc/self/cmdline",O_RDONLY|O_CLOEXEC);
if(fd<0)return std::string();
ssize_t n=read(fd,line,sizeof line-1);
close(fd);
line[n>0?n:0]=0;
std::string name=line;
name=name.substr(0,name.find(':'));
if(name.find('.')==std::string::npos)return std::string();
for(char c:name)if(!std::isalnum(static_cast<unsigned char>(c))&&c!='_'&&c!='.')return std::string();
return name;
}();
return package;
}
std::vector<std::string> app_data_folders(){
std::vector<std::string> folders;
const std::string& package=app_package();
if(package.empty())return folders;
for(const std::string& folder:{"/data/user/"+std::to_string(getuid()/100000)+"/"+package,"/data/data/"+package}){
struct stat st{};
if(!stat(folder.c_str(),&st)&&S_ISDIR(st.st_mode))folders.push_back(folder);
}
return folders;
}
std::string setting(const char* key){
std::string name="ARM32ON64_";
for(;*key;++key)name+=static_cast<char>(std::toupper(static_cast<unsigned char>(*key)));
const char* v=std::getenv(name.c_str());
return v?v:"";
}
bool setting_on(const char* key,bool fallback){
const std::string v=setting(key);
return v=="on"||v=="1"?true:v=="off"||v=="0"?false:fallback;
}
void settings_load(){
g_trace=setting_on("trace",false);
g_stats=setting_on("stats",false);
}
}
