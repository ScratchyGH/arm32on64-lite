import sys,re,os,xml.etree.ElementTree as E
registry,out=sys.argv[1:3]
root=E.parse(registry).getroot()
def ours(e):return 'vulkan' in (e.get('api') or 'vulkan').split(',')
types={t.get('name') or t.findtext('name'):t for t in root.findall('types/type') if ours(t)}
aliases={n:t.get('alias') for n,t in types.items() if t.get('alias')}
enums={}
for b in root.findall('enums'):
    for e in b.findall('enum'):
        if e.get('value'):enums[e.get('name')]=e.get('value').strip('()UFLf')
dispatchable={n for n,t in types.items() if t.get('category')=='handle' and (t.findtext('type')=='VK_DEFINE_HANDLE')}
dispatchable|={n for n,a in aliases.items() if a in dispatchable}
scalar4={'uint32_t','int32_t','float','int','VkBool32','VkFlags','VkSampleMask'}
scalar8={'uint64_t','int64_t','double','VkDeviceSize','VkDeviceAddress','VkFlags64'}
small={'uint8_t':1,'int8_t':1,'char':1,'uint16_t':2,'int16_t':2}
opaque={'ANativeWindow':'kWindow','AHardwareBuffer':'kHardwareBuffer'}
def real(t):
    while t in aliases:t=aliases[t]
    return t
def category(t):
    e=types.get(real(t))
    return e.get('category') if e is not None else None
class Field:
    def __init__(s,m):
        s.name=m.findtext('name');s.type=m.findtext('type')
        whole=''.join(m.itertext()) if m.find('comment') is None else ''.join((m.text or '')+''.join((c.text or '')+(c.tail or '') for c in m if c.tag!='comment') for _ in [0])
        s.text=whole;s.stars=whole.count('*');before=whole.split(s.type)[0];s.const='const' in before
        s.size=[enums.get(x,x) for x in re.findall(r'\[\s*(\w+)\s*\]',whole)]
        s.bits=re.search(r':\s*\d+\s*$',whole) is not None
        s.len=(m.get('altlen') or m.get('len') or '').split(',')[0];s.values=m.get('values')
        s.selection=m.get('selection')
members={}
def fields(t):
    t=real(t)
    if t not in members:members[t]=[Field(m) for m in types[t].findall('member') if ours(m)]
    return members[t]
state={}
def same(t):
    t=real(t)
    if t in dispatchable or t in('size_t','void') or t in opaque:return False
    if category(t)=='funcpointer':return False
    if category(t) not in('struct','union'):return True
    if t in state:return state[t]
    state[t]=True
    state[t]=all(not f.stars and same(f.type) for f in fields(t))
    return state[t]
def wide(t):
    t=real(t)
    if t in scalar8:return True
    c=category(t)
    if c=='handle':return t not in dispatchable
    if c=='bitmask' or c=='basetype':
        e=types[t];b=e.findtext('type')
        return b in('VkFlags64','uint64_t')
    return False
known=set(small)|scalar4|scalar8|{'size_t','void'}
bad={}
def usable(t):
    t=real(t)
    if t in bad:return bad[t]
    c=category(t)
    if c is None or c=='external' or t in known:bad[t]=t in known or t in opaque;return bad[t]
    if t in types and types[t].get('requires') and c is None:bad[t]=False;return False
    if c not in('struct','union'):bad[t]=True;return True
    if same(t):bad[t]=all(usable(f.type) for f in fields(t));return bad[t]
    if c=='union':bad[t]=False;return False
    bad[t]=True
    ok=True
    for f in fields(t):
        if f.bits:ok=False
        if category(f.type)=='funcpointer':ok=False
        if category(f.type) in('struct',) and f.name!='pNext' and not usable(f.type):ok=False
        if category(f.type)=='union' and not same(f.type):ok=False
        if category(f.type) is None and real(f.type) not in known and real(f.type) not in opaque:ok=False
        if f.stars>1 and not f.len:ok=False
        if f.stars==1 and category(f.type)=='struct' and not same(f.type) and not f.const and f.name!='pNext' and f.len:ok=False
    bad[t]=ok
    return ok
code=[];done=set();order=[]
def gtype(f):
    t=real(f.type)
    if f.stars:return 'std::uint32_t'
    if t in dispatchable or t=='size_t' or t in opaque:return 'std::uint32_t'
    if category(t)=='struct' and not same(t):return 'G'+t
    return f.type
def dims(f):return ''.join(f'[{x}]' for x in f.size)
def count(f,where):
    n=f.len
    if not n or n=='null-terminated':return '1'
    if 'latex' in n or '(' in n or '/' in n or '+' in n:return None
    return where+n
def need(t):
    t=real(t)
    if t in done or same(t):return
    done.add(t)
    for f in fields(t):
        if category(f.type)=='struct' and f.name!='pNext':need(f.type)
    order.append(t)
def emit(t):
    fs=fields(t)
    code.append(f'struct G{t}{{')
    for f in fs:code.append(f'{gtype(f)} {f.name}{dims(f)};')
    code.append('};')
    code.append(f'void take({t}& h,const G{t}& g,Scratch& s){{')
    for f in fs:
        n=f.name;c=real(f.type)
        if n=='pNext':code.append(f'h.pNext=({"const " if f.const else ""}{f.type}*)chain(g.pNext,s);')
        elif f.stars==0:
            if c in dispatchable:
                if f.size:code.append(f'for(unsigned i=0;i<{f.size[0]};i++)h.{n}[i]=static_cast<{f.type}>(object(g.{n}[i]));')
                else:code.append(f'h.{n}=static_cast<{f.type}>(object(g.{n}));')
            elif category(c)=='struct' and not same(c):
                if f.size:code.append(f'for(unsigned i=0;i<{f.size[0]};i++)take(h.{n}[i],g.{n}[i],s);')
                else:code.append(f'take(h.{n},g.{n},s);')
            elif f.size:code.append(f'std::memcpy(h.{n},g.{n},sizeof h.{n});')
            else:code.append(f'h.{n}=g.{n};')
        elif c in opaque:code.append(f'h.{n}=static_cast<{c}*>(handles().get(HandleKind::{opaque[c]},g.{n}));')
        elif f.stars==1:
            q='const ' if f.const else ''
            if c in dispatchable:code.append(f'h.{n}=objects<{f.type}>(g.{n},{count(f,"g.")},s);')
            elif category(c)=='struct' and not same(c):
                if f.const:code.append(f'h.{n}=list<{f.type},G{c}>(g.{n},{count(f,"g.")},s);')
                else:code.append(f'h.{n}=nullptr;')
            else:code.append(f'h.{n}=static_cast<{q}{f.type}*>(guest_ptr(g.{n}));')
        else:
            if category(c)=='struct' and not same(c):code.append(f'h.{n}=pointers<{f.type},G{c}>(g.{n},{count(f,"g.")},s);')
            else:code.append(f'h.{n}=addresses<{f.type}>(g.{n},{count(f,"g.")},s);')
    code.append('}')
    code.append(f'void give(G{t}& g,const {t}& h){{')
    for f in fs:
        n=f.name;c=real(f.type)
        if f.stars or c in opaque:continue
        if c in dispatchable:
            if f.size:code.append(f'for(unsigned i=0;i<{f.size[0]};i++)g.{n}[i]=handle(h.{n}[i]);')
            else:code.append(f'g.{n}=handle(h.{n});')
        elif category(c)=='struct' and not same(c):
            if f.size:code.append(f'for(unsigned i=0;i<{f.size[0]};i++)give(g.{n}[i],h.{n}[i]);')
            else:code.append(f'give(g.{n},h.{n});')
        elif c=='size_t':code.append(f'g.{n}=static_cast<std::uint32_t>(h.{n});')
        elif f.size:code.append(f'std::memcpy(g.{n},h.{n},sizeof g.{n});')
        else:code.append(f'g.{n}=h.{n};')
    code.append('}')
commands={}
for c in root.findall('commands/command'):
    if not ours(c):continue
    if c.get('alias'):commands[c.get('name')]=c.get('alias')
    else:commands[c.findtext('proto/name')]=c
want=[];hidden=[]
def names(e):return [c.get('name') for r in e.findall('require') if ours(r) for c in r.findall('command')]
for f in root.findall('feature'):
    if ours(f):want+=names(f)
platforms={'android'}
skip=re.compile(r'video|ray_tracing|acceleration|micromap|device_generated|NVX?_|AMDX|HUAWEI|INTEL|SEC_|ARM_tensors|ARM_data_graph|debug_report|debug_utils|debug_marker|display|device_fault|full_screen|descriptor_heap|map_memory_placed|external_memory_host|validation|layer_settings|frame_boundary|cuda|opacity')
usedexts=[]
for x in root.findall('extensions/extension'):
    if 'vulkan' not in (x.get('supported') or '').split(','):continue
    n=x.get('name');cs=names(x)
    if (x.get('platform') and x.get('platform') not in platforms) or skip.search(n) or x.get('provisional'):hidden.append(n);continue
    usedexts.append((n,cs));want+=cs
want=list(dict.fromkeys(want))
manual={'vkGetInstanceProcAddr','vkGetDeviceProcAddr'}
wrapped={'vkCreateInstance','vkEnumerateInstanceExtensionProperties','vkEnumerateDeviceExtensionProperties','vkAllocateMemory','vkFreeMemory','vkUnmapMemory'}
hand={'vkMapMemory':0x10fff1,'vkMapMemory2':0x10fff2,'vkMapMemory2KHR':0x10fff2,'vkUnmapMemory2':0x10fff3,'vkUnmapMemory2KHR':0x10fff3}
waits={'vkWaitForFences','vkQueueWaitIdle','vkDeviceWaitIdle','vkAcquireNextImageKHR','vkAcquireNextImage2KHR','vkQueuePresentKHR','vkWaitSemaphores','vkWaitSemaphoresKHR','vkQueueSubmit','vkQueueSubmit2','vkQueueSubmit2KHR','vkGetQueryPoolResults','vkCreateGraphicsPipelines','vkCreateComputePipelines','vkWaitForPresentKHR','vkWaitForPresent2KHR'}
bodies=[];good=[];lost=[]
sigs=set()
def command(name):
    c=commands[name]
    while isinstance(c,str):c=commands[c]
    ps=[Field(p) for p in c.findall('param') if ours(p)]
    ret=c.findtext('proto/type')
    pre=[];call=[];post=[]
    cond=[]
    for f in ps:
        n=f.name;t=real(f.type);st=category(t)
        if not usable(t) and not(f.type=='VkAllocationCallbacks'):return None
        if st=='funcpointer':return None
        if f.type=='VkAllocationCallbacks':pre.append('w.u32();');call.append('nullptr');continue
        if f.stars==0 and not f.size:
            if t in dispatchable:pre.append(f'auto {n}=static_cast<{f.type}>(object(w.u32()));')
            elif st=='struct' or st=='union':return None
            elif t=='float':pre.append(f'float {n}=as_float(w.u32());')
            elif t=='size_t':pre.append(f'std::size_t {n}=w.u32();')
            elif st=='handle':pre.append(f'auto {n}=reinterpret_cast<{f.type}>(w.u64());')
            elif wide(t):pre.append(f'auto {n}=static_cast<{f.type}>(w.u64());')
            else:pre.append(f'auto {n}=static_cast<{f.type}>(w.u32());')
            call.append(n);continue
        if t in opaque:
            if f.stars!=1:return None
            pre.append(f'auto {n}=static_cast<{t}*>(handles().get(HandleKind::{opaque[t]},w.u32()));');call.append(n);continue
        if f.stars==2:return None
        raw=f'{n}At'
        if same(t) or t=='void':
            q='const ' if f.const else ''
            pre.append(f'auto {n}=static_cast<{q}{f.type}*>(guest_ptr(w.u32()));')
            call.append(n if len(f.size)<2 else f'reinterpret_cast<const {f.type}(*)[{f.size[-1]}]>({n})');continue
        pre.append(f'std::uint32_t {raw}=w.u32();')
        k=count(f,'')
        if k is None:return None
        cond.append((f,raw,k))
        call.append(n)
        if t=='size_t':
            pre.append(f'std::size_t {n}Host={raw}?*static_cast<std::uint32_t*>(guest_ptr({raw})):0;')
            pre.append(f'auto {n}={raw}?&{n}Host:nullptr;')
            post.append(f'if({raw})*static_cast<std::uint32_t*>(guest_ptr({raw}))=static_cast<std::uint32_t>({n}Host);');cond.pop();continue
    for f,raw,k in cond:
        n=f.name;t=real(f.type)
        lenp=next((p for p in ps if p.name==f.len),None)
        expr=k
        if lenp is not None and lenp.stars:expr=f'({k}?*{k}:0)'
        elif f.len and '->' in f.len:
            base=f.len.split('->')[0]
        if t in dispatchable:
            if f.const:pre.append(f'auto {n}=objects<{f.type}>({raw},{expr},s);')
            else:
                pre.append(f'std::uint32_t {n}Most=static_cast<std::uint32_t>({expr});auto {n}={raw}?s.make<{f.type}>({n}Most):nullptr;')
                now=f'std::min<std::uint32_t>({n}Most,{expr})'
                good_=f'result>=0&&' if ret=='VkResult' else ''
                post.append(f'if({good_}{raw})for(std::uint32_t i=0;i<{now};i++)static_cast<std::uint32_t*>(guest_ptr({raw}))[i]=handle({n}[i]);')
        else:
            need(t)
            if f.const:pre.append(f'auto {n}=list<{f.type},G{t}>({raw},{expr},s);')
            else:
                pre.append(f'std::uint32_t {n}Most=static_cast<std::uint32_t>({expr});auto {n}=const_cast<{f.type}*>(list<{f.type},G{t}>({raw},{n}Most,s));')
                post.append(f'if({raw}){{auto* to=static_cast<G{t}*>(guest_ptr({raw}));for(std::uint32_t i=0;i<{n}Most;i++)give(to[i],{n}[i]);s.settle();}}')
    ordered=[x for x in pre]
    r=[f'std::uint64_t run_{name}(Thread& t){{','Words w{t};','Scratch s;']
    r+=ordered
    r.append(f'static auto f=reinterpret_cast<PFN_{name}>(entry("{name}"));')
    zero='return 0;' if ret=='void' else 'return static_cast<std::uint32_t>(VK_ERROR_EXTENSION_NOT_PRESENT);' if ret=='VkResult' else 'return 0;'
    r.append(f'if(!f){zero}')
    r.append(('auto result=' if ret!='void' else '')+f'f({",".join(call)});')
    r+=post
    r.append('return 0;' if ret=='void' else 'return static_cast<std::uint32_t>(result);' if ret in('VkResult','uint32_t','VkBool32') else 'return static_cast<std::uint64_t>(result);')
    r.append('}')
    return r
for n in want:
    if n in manual or n in hand or n not in commands:continue
    b=command(n)
    if b is None:lost.append(n)
    else:bodies.append((n,b));good.append(n)
gs=set(good)|manual|set(hand)
for n,cs in usedexts:
    if any(c not in gs for c in cs):hidden.append(n)
usednames={n for n,cs in usedexts}
dead=set(hidden)
links=[]
for n,t in types.items():
    if t.get('category')!='struct' or t.get('alias') or not t.get('structextends'):continue
    f=fields(n)
    if not f or f[0].name!='sType' or not f[0].values or not usable(n):continue
    links.append((f[0].values,n))
allowed=set()
def required(e):
    for r in e.findall('require'):
        if ours(r):
            for t in r.findall('type'):allowed.add(real(t.get('name')))
for f in root.findall('feature'):
    if ours(f):required(f)
for x in root.findall('extensions/extension'):
    if x.get('name') in usednames and x.get('name') not in dead:required(x)
links=[(v,n) for v,n in links if n in allowed]
for v,n in links:need(n)
for t in order:emit(t)
o=['#include "vk_bridge.h"','namespace arm32{','namespace{',
open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'vk_scratch.inc')).read()]
o+=[f'struct G{t};\nvoid take({t}&,const G{t}&,Scratch&);\nvoid give(G{t}&,const {t}&);' for t in order]
o+=['template<class T,class G>const T* list(std::uint32_t at,std::size_t n,Scratch& s){','if(!at)return nullptr;','auto* h=s.make<T>(n);','auto* g=static_cast<const G*>(guest_ptr(at));','for(std::size_t i=0;i<n;i++)take(h[i],g[i],s);','return h;','}',
'template<class T,class G>const T* const* pointers(std::uint32_t at,std::size_t n,Scratch& s){','if(!at)return nullptr;','auto** h=s.make<const T*>(n);','auto* g=static_cast<const std::uint32_t*>(guest_ptr(at));','for(std::size_t i=0;i<n;i++)h[i]=list<T,G>(g[i],1,s);','return h;','}']
o+=code
o+=['template<class T,class G>VkBaseOutStructure* link(std::uint32_t at,Scratch& s){','auto* h=s.make<T>(1);','T& to=*h;','G plain=*static_cast<const G*>(guest_ptr(at));','plain.pNext=0;','take(to,plain,s);','s.later([](std::uint32_t where,const void* from){G& g=*static_cast<G*>(guest_ptr(where));const std::uint32_t next=g.pNext;give(g,*static_cast<const T*>(from));g.pNext=next;},at,h);','return reinterpret_cast<VkBaseOutStructure*>(h);','}']
o+=['const void* chain(std::uint32_t at,Scratch& s){','VkBaseOutStructure first{},*last=&first;','while(at){','auto* g=static_cast<const std::uint32_t*>(guest_ptr(at));','switch(g[0]){']
for v,n in links:o.append(f'case {v}:last->pNext=link<{n},G{n}>(at,s);break;')
o+=['default:unknown(g[0]);at=g[1];continue;','}','last=last->pNext;','at=g[1];','}','return first.pNext;','}']
for n,b in bodies:o+=b
o+=['}','void vk_register_generated(){']
numbers=[(n,k) for n,k in hand.items()]
plain,re_=0x108000,0x208000
for n in good:
    if n in waits:num=re_;re_+=1
    else:num=plain;plain+=1
    numbers.append((n,num))
    o.append(f'register_host_fn({num:#x},&{"vk_"+n if n in wrapped else "run_"+n});')
o.append('}')
o.append('const char* const kVkHidden[]={'+','.join(f'"{x}"' for x in sorted(set(hidden)))+',nullptr};')
for n in good:
    if n in wrapped:o.append(f'std::uint64_t plain_{n}(Thread& t){{return run_{n}(t);}}')
o.append('}')
open(out+'/vk_thunks.cpp','w').write('\n'.join(o)+'\n')
h=['#pragma once','#include "guest.h"','namespace arm32{']
for n in good:
    if n in wrapped:h.append(f'std::uint64_t vk_{n}(Thread& t);\nstd::uint64_t plain_{n}(Thread& t);')
h.append('}')
open(out+'/vk_wrapped.h','w').write('\n'.join(h)+'\n')
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import traps
asm=traps.header('gen_vk.py','vk.xml')
for n,num in numbers:asm.append(f'    trap {n}, {num:#x}')
asm.append(f'    trap vk_offered, 0x10fff0')
allnames=sorted([n for n,_ in numbers]+sorted(manual))
asm+=['    .section .note.GNU-stack, "", %progbits']
open(out+'/vk_stubs.S','w').write('\n'.join(asm)+'\n')
c=['typedef void(*Entry)(void);','struct Item{const char* name;Entry entry;};']
c+=[f'extern void {n}(void);' for n in allnames if n not in manual]
c+=['Entry vkGetInstanceProcAddr(void*,const char*);','Entry vkGetDeviceProcAddr(void*,const char*);','static const struct Item items[]={']
c+=[f'{{"{n}",(Entry){n}}},' for n in allnames]
c+=['};','static const int amount=%d;'%len(allnames)]
open(out+'/vk_names.h','w').write('\n'.join(c)+'\n')
print(len(good),'commands,',len(order),'converted structs,',len(links),'chain structs, not offered:',' '.join(lost)[:1500])
