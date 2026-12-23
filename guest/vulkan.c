#include "vk_names.h"
extern int vk_offered(const char* name);
static int order(const char* a,const char* b){
while(*a&&*a==*b)a++,b++;
return *(const unsigned char*)a-*(const unsigned char*)b;
}
static Entry find(const char* name){
int low=0,high=amount;
while(low<high){
int middle=(low+high)/2,way=order(items[middle].name,name);
if(!way)return items[middle].entry;
if(way<0)low=middle+1;
else high=middle;
}
return 0;
}
__attribute__((visibility("default"))) Entry vkGetInstanceProcAddr(void* instance,const char* name){
(void)instance;
Entry e=find(name);
return e&&(e==(Entry)vkGetInstanceProcAddr||e==(Entry)vkGetDeviceProcAddr||vk_offered(name))?e:0;
}
__attribute__((visibility("default"))) Entry vkGetDeviceProcAddr(void* device,const char* name){return vkGetInstanceProcAddr(device,name);}
