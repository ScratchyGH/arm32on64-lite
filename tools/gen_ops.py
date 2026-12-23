import re,sys,os,glob
root,out=sys.argv[1:3]
def text(*names):return '\n'.join(open(os.path.join(root,n)).read() for n in names)
methods={}
for m in re.finditer(r'^[\w:<>, ]+? IREmitter::(\w+)\([^{]*\{(.*?)^\}',text('ir/ir_emitter.cpp'),re.M|re.S):methods[m[1]]=methods.get(m[1],'')+m[2]
front=[os.path.relpath(f,root) for f in glob.glob(root+'/frontend/A32/**/*.*',recursive=True) if 'disassembler' not in f]
passes=[f'ir/opt/{n}.cpp' for n in('polyfill_pass','constant_propagation_pass','a32_constant_memory_reads_pass','a32_get_set_elimination_pass','dead_code_elimination_pass','identity_removal_pass')]
words=set(re.findall(r'\w+',text(*front,*passes)))
live=set();todo=[n for n in methods if n in words]
while todo:
    n=todo.pop()
    if n not in live:live.add(n);todo+=[w for w in re.findall(r'\b(\w+)\(',methods[n]) if w in methods]
used={'Void','Identity'}
for n in live:used|=set(re.findall(r'Opcode::(\w+)',methods[n]))
used|=set(re.findall(r'Opcode::(\w+)',text('frontend/A32/a32_ir_emitter.cpp',*passes[1:])))
known=[{'A32OPC':'A32','A64OPC':'A64'}.get(k,'')+n for k,n in re.findall(r'^(OPCODE|A32OPC|A64OPC)\((\w+)',text('ir/opcodes.inc'),re.M)]
kept=[n for n in known if n in used and not n.startswith('A64')]
open(os.path.join(out,'used_opcodes.inc'),'w').write(''.join(f'case IR::Opcode::{n}:EmitIR<IR::Opcode::{n}>(code,ctx,inst);break;\n' for n in kept))
print(len(kept),'of',len(known),'operations are reachable')
