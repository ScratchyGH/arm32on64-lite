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
done=set();order=[]
widths={'float':4,'int':4,'size_t':8,'void':1,'VkBool32':4,'VkFlags':4,'VkSampleMask':4,'uint32_t':4,'int32_t':4}
widths.update({t:8 for t in scalar8});widths.update(small)
def amount(f):
    n=1
    for x in f.size:n*=int(x)
    return n
def measure(t,host):
    t=real(t)
    if t in opaque:raise ValueError(t)
    if t in dispatchable or t=='size_t':return (8,8) if host else (4,4)
    if t in widths:return widths[t],widths[t]
    if category(t) in('struct','union'):
        l=layout(t,host);return l[1],l[2]
    return (8,8) if wide(t) else (4,4)
layouts={}
def layout(t,host):
    t=real(t)
    if (t,host) in layouts:return layouts[t,host]
    at={};end=0;most=1;union=category(t)=='union';bits=0
    for f in fields(t):
        w,a=((8,8) if host else (4,4)) if f.stars or category(f.type)=='funcpointer' else measure(f.type,host)
        if f.bits:
            n=int(re.search(r':\s*(\d+)\s*$',f.text)[1])
            if bits+n>32 or not bits:end=(end+3)//4*4;base=end;end+=4;bits=0
            at[f.name]=base;bits+=n;most=max(most,4);continue
        bits=0
        start=0 if union else (end+a-1)//a*a
        at[f.name]=start;end=max(end,start+w*amount(f));most=max(most,a)
    layouts[t,host]=(at,(end+most-1)//most*most,most)
    return layouts[t,host]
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
        if category(f.type)=='struct' and f.name!='pNext' and not same(f.type):need(f.type)
    order.append(t)
COPY,PLACE,CHAIN,OBJECT,SHORT,WINDOW,BUFFER,OBJECTS,LIST,ADDRESSES,POINTERS=range(11)
def steps(t,g0=0,h0=0):
    g,h=layout(t,False)[0],layout(t,True)[0];out=[]
    for f in fields(t):
        n=f.name;c=real(f.type);G,H=g0+g[n],h0+h[n]
        def number():
            if f.len in('','null-terminated'):return 0xffff
            assert re.fullmatch(r'\w+',f.len),(t,f.len)
            assert measure(next(x for x in fields(t) if x.name==f.len).type,False)[0]==4,(t,n)
            return g0+g[f.len]
        if n=='pNext':out.append((CHAIN,G,H,0,0))
        elif f.stars==0:
            if c in dispatchable or c=='size_t':
                for k in range(amount(f)):out.append((SHORT if c=='size_t' else OBJECT,G+4*k,H+8*k,0,0))
            elif category(c)=='struct' and not same(c):
                gw,hw=measure(c,False)[0],measure(c,True)[0]
                for k in range(amount(f)):out+=steps(c,G+gw*k,H+hw*k)
            else:
                w=measure(c,False)[0]*amount(f);last=out[-1] if out else None
                if last and last[0]==COPY and last[2]-last[1]==H-G and G-last[1]-last[3]<8:out[-1]=(COPY,last[1],last[2],G+w-last[1],0)
                else:out.append((COPY,G,H,w,0))
        elif c in opaque:out.append((WINDOW if c=='ANativeWindow' else BUFFER,G,H,0,0))
        elif f.stars==1:
            if c in dispatchable:out.append((OBJECTS,G,H,number(),0))
            elif category(c)=='struct' and not same(c):
                if f.const:out.append((LIST,G,H,number(),c))
            else:out.append((PLACE,G,H,0,0))
        elif category(c)=='struct' and not same(c):out.append((POINTERS,G,H,number(),c))
        else:out.append((ADDRESSES,G,H,number(),0))
    return out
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
A_WORD,A_LONG,A_FLOAT,A_POINTER,A_OBJECT,A_NONE,A_WINDOW,A_BUFFER,A_SIZE,A_OBJECTS,A_LIST,A_NEW_OBJECTS,A_FILL=range(13)
def command(name):
    c=commands[name]
    while isinstance(c,str):c=commands[c]
    ps=[Field(p) for p in c.findall('param') if ours(p)]
    ret=c.findtext('proto/type');out=[]
    def number(f):
        if not f.len or f.len=='null-terminated':return [0,0,0,0]
        base,_,member=f.len.partition('->')
        k=next((i for i,p in enumerate(ps) if p.name==base),None)
        if k is None:raise LookupError
        k-=sum(not p.stars and real(p.type)=='float' for p in ps[:k])
        if member:
            p=next(p for p in ps if p.name==base);at=layout(p.type,True)[0][member];return [3,k,at&255,at>>8]
        return [2 if next(p for p in ps if p.name==base).stars else 1,k,0,0]
    for f in ps:
        t=real(f.type);st=category(t)
        if f.type=='VkAllocationCallbacks':out.append([A_NONE]);continue
        if not usable(t) or st=='funcpointer':return None
        if f.stars==0 and not f.size:
            if t in dispatchable:out.append([A_OBJECT])
            elif st in('struct','union'):return None
            elif t=='float':out.append([A_FLOAT])
            elif st=='handle' or t!='size_t' and wide(t):out.append([A_LONG])
            else:out.append([A_WORD])
            continue
        if t in opaque:
            if f.stars!=1:return None
            out.append([A_WINDOW if t=='ANativeWindow' else A_BUFFER]);continue
        if f.stars==2:return None
        if same(t) or t=='void':out.append([A_POINTER]);continue
        if t=='size_t':out.append([A_SIZE]);continue
        if count(f,'') is None:return None
        try:n=number(f)
        except LookupError:return None
        if t in dispatchable:out.append([A_OBJECTS if f.const else A_NEW_OBJECTS]+n)
        else:out.append([A_LIST if f.const else A_FILL,t]+n)
    kind=0 if ret=='void' else 1 if ret=='VkResult' else 2 if ret in('uint32_t','VkBool32') else 3
    for p in out:
        for x in p:
            if isinstance(x,str):need(x)
    assert len(out)<=16 and sum(o[0]==A_FLOAT for o in out)<=8,name
    return kind,out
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
numbers=[(n,k) for n,k in hand.items()]
index={t:i for i,t in enumerate(order)}
pool=[];first=[];seen={}
for t in order:
    st=[(a,b,c,d,index[e] if e else 0) for a,b,c,d,e in steps(t)]
    key=tuple(st)
    assert t not in {real(n) for _,n in links} or [x[0] for x in st[:2]]==[COPY,CHAIN],t
    if key not in seen:seen[key]=len(pool);pool+=st
    first.append((seen[key],len(st),layout(t,False)[1],layout(t,True)[1]))
assert len(pool)<65536 and all(max(p)<65536 for p in pool)
stream=[];starts=[];known_streams={}
for n,(kind,ps) in bodies:
    b=[kind,len(ps)]
    for p in ps:
        for x in p:b+=[index[x]&255,index[x]>>8] if isinstance(x,str) else [x]
    b=tuple(b)
    if b not in known_streams:known_streams[b]=len(stream);stream+=b
    starts.append(known_streams[b])
ordered=sorted(range(len(good)),key=lambda i:good[i] in waits)
good=[good[i] for i in ordered];starts=[starts[i] for i in ordered]
names_at=[];at=0
for k,n in enumerate(good):
    names_at.append(at);at+=len(n)+1
    numbers.append((n,(0x208000 if n in waits else 0x108000)+k))
assert at<65536 and len(good)<0x1000
o=[]
o.append('constexpr VkStep kVkSteps[]={'+','.join('{%d,%d,%d,%d,%d}'%p for p in pool)+'};')
o.append('constexpr VkShape kVkShapes[]={'+','.join('{%d,%d,%d,%d}'%f for f in first)+'};')
o.append('constexpr auto kVkLinks=vk_sorted(std::array{'+','.join(f'VkLink{{{v},{index[real(n)]}}}' for v,n in links)+'});')
o.append('constexpr std::uint8_t kVkCode[]={'+','.join(map(str,stream))+'};')
o.append('constexpr std::uint16_t kVkStart[]={'+','.join(map(str,starts))+'};')
o.append('constexpr std::uint16_t kVkNameAt[]={'+','.join(map(str,names_at))+'};')
o.append('constexpr char kVkNames[]="'+'\\0"\n"'.join(good)+'";')
o.append('void vk_register_generated(){')
o.append(f'for(unsigned i=0;i<{len(good)};i++)register_host_fn((i<{sum(n not in waits for n in good)}?0x108000:0x208000)+i,&vk_call);')
for n,num in numbers:
    if n in wrapped:o.append(f'register_host_fn({num:#x},&vk_{n});')
o.append('}')
o.append('constexpr const char* kVkHidden[]={'+','.join(f'"{x}"' for x in sorted(set(hidden)))+'};')
open(out+'/vk_tables.h','w').write('\n'.join(o)+'\n')
v=['#define VK_NO_PROTOTYPES','#define VK_USE_PLATFORM_ANDROID_KHR','#include <vulkan/vulkan.h>','#include <cstddef>']
for t in {t for t,_ in layouts if category(t)=='struct'}:
    for host in(True,False):
        at,size,_=layout(t,host)
        v.append('#if __SIZEOF_POINTER__=='+('8' if host else '4'))
        v.append(f'static_assert(sizeof({t})=={size});')
        v+=[f'static_assert(offsetof({t},{n})=={a});' for n,a in at.items() if not next(f for f in fields(t) if f.name==n).bits]
        v.append('#endif')
open(out+'/vk_check.cpp','w').write('\n'.join(v)+'\n')
h=['#pragma once','#include "guest.h"','namespace arm32{']
for n in good:
    if n in wrapped:h.append(f'std::uint64_t vk_{n}(Thread& t);')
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
