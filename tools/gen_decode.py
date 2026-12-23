import re,sys,os
source,out=sys.argv[1:3]
def text_of(name):return open(os.path.join(source,name+'.inc')).read()
def rows(name):
    r=[]
    for m in re.finditer(r'^INST\((\w+),\s*"([^"]*)"\s*,\s*"([^"]*)"\)',text_of(name),re.M):
        fn,text,bits=m.groups();n=len(bits);mask=expected=0;args=[];last=''
        for i,c in enumerate(bits):
            at=n-1-i
            if c in'01':mask|=1<<at;expected|=int(c)<<at
            if c in'01-':last='';continue
            if c!=last:args.append([0,0]);last=c
            args[-1][0]|=1<<at;args[-1][1]=at
        r.append((fn,text,mask,expected,args))
    assert len(r)==len(re.findall('^INST',text_of(name),re.M)),name
    return r
def strict(r):return sorted(r,key=lambda x:-x[2].bit_count())
def asimd(r):
    early={'VBIC, VMOV, VMVN, VORR (immediate)','VEXT','VTBL','VTBX','VDUP (scalar)'}
    late={'VMLA (scalar)','VMLAL (scalar)','VQDMLAL/VQDMLSL (scalar)','VMUL (scalar)','VMULL (scalar)','VQDMULL (scalar)','VQDMULH (scalar)','VQRDMULH (scalar)'}
    first=[x for x in r if x[1] in early];rest=[x for x in r if x[1] not in early]
    last=[x for x in rest if x[1] in late]
    return first+strict([x for x in rest if x[1] not in late])+last
vfp=rows('vfp');top=0xf0000000
tables={'Arm':(strict(rows('arm')),32,0),'Thumb16':(rows('thumb16'),16,0),'Thumb32':(rows('thumb32'),32,0),'Asimd':(asimd(rows('asimd')),32,0),
'Vfp':([x for x in vfp if x[2]&top!=top],32,0),'VfpAlways':([x for x in vfp if x[2]&top==top],32,0)}
def lists(r,a,la,b,lb):
    res=[]
    def cut(v):return (v>>a&(1<<la)-1)|(v>>b&(1<<lb)-1)<<la
    pairs=[(cut(m),cut(e)) for _,_,m,e,_ in r]
    for i in range(1<<la+lb):res.append(tuple(k for k,(m,e) in enumerate(pairs) if i&m==e))
    return res
def best(r,width,bits):
    score=None
    for la in range(1,bits):
        lb=bits-la
        for a in range(width-la+1):
            for b in range(a+la,width-lb+1):
                def cut(v):return (v>>a&(1<<la)-1)|(v>>b&(1<<lb)-1)<<la
                s=sum(2.0**-cut(m).bit_count()*(1+2.0**-m.bit_count()*0) for _,_,m,_,_ in r)
                if score is None or s<score[0]:score=(s,a,la,b,lb)
    return score
o=['namespace {'];public=[]
for name,(r,width,_) in tables.items():
    s,a,la,b,lb=best(r,width,9 if len(r)>40 else 5)
    pool=[];where={};start=[]
    for l in lists(r,a,la,b,lb):
        l+=(len(r),)
        if l not in where:where[l]=len(pool);pool+=l
        start.append(where[l])
    print(name,len(r),'kinds,',len(pool),'places,','%.1f'%s,'looked at')
    kind='u8' if len(r)<256 else 'u16'
    o.append(f'constexpr Decoded k{name}[]={{')
    for fn,text,m,e,args in r:o.append(f'{{{m:#x},{e:#x},&Call<&TranslatorVisitor::{fn}'+''.join(f',Field<{x:#x},{y}>' for x,y in args)+'>},')
    o.append('{0,0,nullptr}};')
    o.append(f'constexpr {kind} k{name}Places[]={{'+','.join(map(str,pool))+'};')
    o.append(f'constexpr u16 k{name}Start[]={{'+','.join(map(str,start))+'};')
    public.append(f'const Decoded* Decode{name}(u32 i){{return Find(k{name},k{name}Places+k{name}Start[(i>>{a}&{(1<<la)-1})|(i>>{b}&{(1<<lb)-1})<<{la}],i);}}')
o.append('}')
o+=public
o.append('#ifdef DECODE_NAMES')
for name,(r,_,_) in tables.items():o.append(f'const char* const k{name}Names[]={{'+','.join('"%s"'%x[1] for x in r)+'};')
o.append('#endif')
open(os.path.join(out,'decode_tables.inc'),'w').write('\n'.join(o)+'\n')
