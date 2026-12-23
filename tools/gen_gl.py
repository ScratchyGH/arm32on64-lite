import os
import re
import sys
import traps
GL_BASE = 0x1000
GL_WAITS_BASE = 0x2000
SPECIAL = {
    "glGetString", "glGetStringi", "glGetIntegerv", "glGetInteger64v", "glMapBufferRange", "glMapBufferRangeEXT", "glMapBufferOES",
    "glUnmapBuffer", "glUnmapBufferOES", "glFlushMappedBufferRange", "glFlushMappedBufferRangeEXT",
    "glGetBufferPointerv", "glGetBufferPointervOES", "glGetPointerv", "glGetPointervKHR",
    "glGetVertexAttribPointerv", "glShaderSource", "glTransformFeedbackVaryings",
    "glGetUniformIndices", "glCreateShaderProgramv", "glCreateShaderProgramvEXT",
    "glFenceSync", "glFenceSyncAPPLE", "glDeleteSync", "glDeleteSyncAPPLE", "glIsSync", "glIsSyncAPPLE",
    "glClientWaitSync", "glClientWaitSyncAPPLE", "glWaitSync", "glWaitSyncAPPLE",
    "glGetSynciv", "glGetSyncivAPPLE", "glDebugMessageCallback", "glDebugMessageCallbackKHR",
    "glEGLImageTargetTexture2DOES", "glEGLImageTargetRenderbufferStorageOES", "glDeleteBuffers",
    "glMultiDrawElementsEXT", "glMultiDrawElementsBaseVertexEXT", "glExtGetBufferPointervQCOM",
}
WAITS = {
    "glFinish", "glClientWaitSync", "glFinishFence",
    "glReadPixels", "glReadnPixels", "glExtGetTexSubImage", "glMapBuffer", "glMapBufferRange",
    "glGetQueryObjectiv", "glGetQueryObjectuiv", "glGetQueryObjecti64v", "glGetQueryObjectui64v", "glGetPerfQueryData",
}
EXTENSION = re.compile(r"(OES|EXT|KHR|APPLE|NV|INTEL|QCOM|AMD|ARM|IMG|ANGLE)$")
TEXTURES = {
    "glCompressedTexImage2D", "glCompressedTexSubImage2D", "glCompressedTexImage3D", "glCompressedTexImage3DOES",
    "glCompressedTexSubImage3D", "glCompressedTexSubImage3DOES", "glTexStorage2D", "glTexStorage2DEXT", "glTexStorage3D",
    "glTexStorage3DEXT", "glTextureStorage2DEXT", "glTextureStorage3DEXT",
}
U64 = {"GLint64", "GLuint64", "GLint64EXT", "GLuint64EXT"}
INTPTR = {"GLintptr", "GLsizeiptr", "GLintptrEXT", "GLsizeiptrEXT"}
FLOAT = {"GLfloat", "GLclampf"}
PROTO = re.compile(r"GL_API(?:CALL)?\s+(.+?)\s*GL_APIENTRY\s+(\w+)\s*\((.*?)\)\s*;")
def parse(paths):
    seen, funcs = set(), []
    for path in paths:
        for line in open(path):
            m = PROTO.search(line)
            if not m:
                continue
            ret, name, params = m.group(1).strip(), m.group(2), m.group(3).strip()
            if name in seen:
                continue
            seen.add(name)
            args = [] if params in ("", "void") else [split_param(p) for p in params.split(",")]
            funcs.append((name, ret, args))
    return funcs
def split_param(p):
    p = p.strip()
    array = re.match(r"(.*\w)\s*\[\w*\]$", p)
    if array:
        p = array.group(1)
        m = re.match(r"(.*?)(\w+)$", p)
        return m.group(1).strip() + " *", m.group(2)
    m = re.match(r"(.*?)(\w+)$", p)
    ctype, pname = m.group(1).strip(), m.group(2)
    if not ctype:
        ctype, pname = pname, "arg"
    return ctype, pname
def base_type(ctype):
    return ctype.replace("const", "").replace("*", "").strip()
OPAQUE = {"GLsync", "GLeglImageOES", "GLDEBUGPROC", "GLDEBUGPROCKHR", "GLeglClientBufferEXT", "GLVULKANPROCNV"}
def kind(ctype, returned=False):
    b = base_type(ctype)
    if ctype.count("*") > (0 if returned else 1) or b in OPAQUE:
        return None
    if "*" in ctype:
        return "p"
    if b in U64:
        return "l"
    if b in INTPTR:
        return "n"
    if b in FLOAT:
        return "f"
    if returned:
        return {"void": "v", "GLboolean": "b"}.get(b, "i")
    return "i"
def main():
    inc, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    funcs = parse([os.path.join(inc, "GLES3/gl32.h"), os.path.join(inc, "GLES2/gl2ext.h")])
    es23 = len(funcs)
    es1 = parse([os.path.join(inc, "GLES/gl.h"), os.path.join(inc, "GLES/glext.h")])
    known = {name for name, _, _ in funcs}
    funcs += [f for f in es1 if f[0] not in known]
    es1_names = {name for name, _, _ in es1}
    header = traps.header("gen_gl.py", "the NDK GLES headers")
    stubs, stubs1 = list(header), list(header)
    names, kinds, specials, watches, declared = [], [], [], [], []
    waiting = set()
    for index, (name, ret, args) in enumerate(funcs):
        plain_name = EXTENSION.sub("", name)
        if plain_name in WAITS:
            waiting.add(plain_name)
            base, offset = "kReentrantBase", GL_WAITS_BASE + index
            number = 0x00200000 + offset
        else:
            base, offset = "kHostBase", GL_BASE + index
            number = 0x00100000 + offset
        if index < es23:
            stubs.append(f"    trap {name}, {number:#x}")
        if name in es1_names:
            stubs1.append(f"    trap {name}, {number:#x}")
        names.append(name)
        if name in SPECIAL:
            specials.append(f"{{{index},&gl_special_{name}}},")
            kinds.append("")
            continue
        shape = [kind(ret, True)] + [kind(ctype) for ctype, _ in args]
        if name in TEXTURES:
            kinds.append("")
            watches.append((index, name))
            sig = ", ".join(ctype for ctype, _ in args)
            declared.append(f"void tex_{name}(void(*)({sig}),{sig});")
            continue
        kinds.append("?" if None in shape else "".join(shape))
    unknown = TEXTURES - set(names)
    if unknown:
        sys.exit(f"gen_gl: no such functions: {sorted(unknown)}")
    if waiting != WAITS:
        sys.exit(f"gen_gl: no such functions: {sorted(WAITS - waiting)}")
    shapes = sorted(set(kinds) - {""})
    code = ['#include "gl_call.h"', "namespace arm32{"]
    code += declared
    code.append("namespace{")
    code.append("constexpr HostFn kCalls[]={" + ",".join("&gl_none" if k == "?" else "&gl_call<'" + "','".join(k) + "'>" for k in shapes) + "};")
    code.append("constexpr std::uint8_t kShape[]={" + ",".join(str(shapes.index(k)) if k else "255" for k in kinds) + "};")
    code.append("constexpr struct{std::uint16_t index;HostFn call;}kOwn[]={")
    code += specials
    for index, name in watches:
        code.append(f"{{{index},&gl_watched<&tex_{name}>}},")
    code += ["};", 'constexpr char kNames[]="' + "\\0\"\n\"".join(names) + '";']
    places, at = [], 0
    for n in names:
        places.append(at)
        at += len(n) + 1
    code.append("constexpr std::uint16_t kPlace[]={" + ",".join(map(str, places)) + "};")
    code += ["}", "const char* gl_name(unsigned index){return kNames+kPlace[index];}", "void gl_register(){",
             "auto put=[](unsigned index,HostFn f){",
             "constexpr std::uint16_t waits[]={" + ",".join(str(i) for i, n in enumerate(names) if EXTENSION.sub("", n) in WAITS) + "};",
             f"const bool slow=std::find(std::begin(waits),std::end(waits),index)!=std::end(waits);",
             f"register_host_fn((slow?kReentrantBase+{GL_WAITS_BASE:#x}:kHostBase+{GL_BASE:#x})+index,f);", "};",
             "for(unsigned i=0;i<std::size(kShape);i++)if(kShape[i]!=255)put(i,kCalls[kShape[i]]);",
             "for(auto& o:kOwn)put(o.index,o.call);", "}", "}"]
    assert len(shapes) < 255 and at < 65536 and len(names) <= 0x1000
    stubs.append("    .section .note.GNU-stack, \"\", %progbits")
    stubs1.append("    .section .note.GNU-stack, \"\", %progbits")
    open(os.path.join(out, "gl_stubs.S"), "w").write("\n".join(stubs) + "\n")
    open(os.path.join(out, "gl1_stubs.S"), "w").write("\n".join(stubs1) + "\n")
    open(os.path.join(out, "gl_thunks.cpp"), "w").write("\n".join(code) + "\n")
    print(f"gen_gl: {len(shapes)} call shapes, {len(funcs)} functions, {len(es1)} of them in ES 1, {len(funcs) - es23} only there")
if __name__ == "__main__":
    main()
