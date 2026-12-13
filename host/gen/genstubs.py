import re,sys
over=set(open('/home/claude/host/gen/overrides.txt').read().split())
out=['/* generated: default GL/EGL stubs (return 0) */','#define GL_GLEXT_PROTOTYPES 1','#define EGL_EGLEXT_PROTOTYPES 1',
     '#include <EGL/egl.h>','#include <EGL/eglext.h>','#include <GLES3/gl32.h>','#include <GLES2/gl2ext.h>','#include <string.h>','']
names=[]
def parse(path, api, entry):
    txt=open(path).read()
    for m in re.finditer(api+r'\s+(.+?)\s*'+entry+r'\s+(\w+)\s*\((.*?)\);', txt, re.S):
        ret,name,args=m.group(1).strip(),m.group(2),' '.join(m.group(3).split())
        if name in names: continue
        names.append(name)
        if name in over: continue
        body = '' if ret=='void' else ' return (%s)0;'%ret
        out.append('%s %s(%s) {%s}'%(ret,name,args if args else 'void',body))
parse('/home/claude/host/compat/include/GLES3/gl32.h','GL_APICALL','GL_APIENTRY')
parse('/home/claude/host/compat/include/GLES2/gl2ext.h','GL_APICALL','GL_APIENTRY')
parse('/home/claude/host/compat/include/EGL/egl.h','EGLAPI','EGLAPIENTRY')
parse('/home/claude/host/compat/include/EGL/eglext.h','EGLAPI','EGLAPIENTRY')
out.append('')
out.append('typedef struct { const char* name; void* fn; } StubEntry;')
out.append('const StubEntry g_gl_stubs[] = {')
for n in names: out.append('    {"%s", (void*)&%s},'%(n,n))
out.append('    {0, 0}};')
open('/home/claude/host/gen/glstubs_gen.c','w').write('\n'.join(out)+'\n')
print(len(names))
