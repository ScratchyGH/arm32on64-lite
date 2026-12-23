inline PFN_vkVoidFunction entry(const char* name){return vk_entry(name);}
template<class T>std::uint32_t handle(T* object){return vk_handle(object);}
inline void* object(std::uint32_t h){return vk_object(h);}
class Scratch{
alignas(16) unsigned char near_[6144];
std::size_t used_=0;
std::vector<std::unique_ptr<std::max_align_t[]>> far_;
struct Settle{void(*run)(std::uint32_t,const void*);std::uint32_t at;const void* host;};
std::vector<Settle> back_;
public:
template<class T>T* make(std::size_t n){
std::size_t size=(sizeof(T)*n+15)&~std::size_t{15};
if(!size)size=16;
void* p;
if(used_+size<=sizeof near_){p=near_+used_;used_+=size;}
else{far_.emplace_back(new std::max_align_t[size/sizeof(std::max_align_t)+1]);p=far_.back().get();}
std::memset(p,0,size);
return static_cast<T*>(p);
}
void later(void(*run)(std::uint32_t,const void*),std::uint32_t at,const void* host){back_.push_back({run,at,host});}
void settle(){for(auto& b:back_)b.run(b.at,b.host);back_.clear();}
};
template<class T>T* objects(std::uint32_t at,std::size_t n,Scratch& s){
if(!at)return nullptr;
auto* h=s.make<T>(n);
auto* g=static_cast<const std::uint32_t*>(guest_ptr(at));
for(std::size_t i=0;i<n;i++)h[i]=static_cast<T>(object(g[i]));
return h;
}
const void* chain(std::uint32_t at,Scratch& s);
template<class T>const T* const* addresses(std::uint32_t at,std::size_t n,Scratch& s){
if(!at)return nullptr;
auto** h=s.make<const T*>(n);
auto* g=static_cast<const std::uint32_t*>(guest_ptr(at));
for(std::size_t i=0;i<n;i++)h[i]=static_cast<const T*>(guest_ptr(g[i]));
return h;
}
inline void unknown(std::uint32_t type){
static std::mutex lock;
static std::vector<std::uint32_t> told;
std::lock_guard<std::mutex> l(lock);
if(std::find(told.begin(),told.end(),type)!=told.end())return;
told.push_back(type);
log("arm32: vulkan: structure %u is left out",type);
}
