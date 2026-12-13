/* osrsnx host harness: GL/EGL that answers like a working ES 3.2 driver but
 * draws nothing, so the engine's CPU side runs as it would on the console. */
#define GL_GLEXT_PROTOTYPES 1
#define EGL_EGLEXT_PROTOTYPES 1
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/syscall.h>
#define ELOG(...) do { fprintf(stderr, "[egl %5ld] ", (long)syscall(SYS_gettid)); fprintf(stderr, __VA_ARGS__); fputc(10, stderr); } while (0)

typedef struct { const char* name; void* fn; } StubEntry;
extern const StubEntry g_gl_stubs[];

static const char* EXTS[] = {
    "GL_EXT_texture_filter_anisotropic", "GL_EXT_texture_compression_s3tc", "GL_OES_depth24",
    "GL_OES_element_index_uint", "GL_OES_texture_npot", "GL_OES_vertex_array_object", "GL_EXT_draw_buffers",
    "GL_EXT_instanced_arrays", "GL_EXT_map_buffer_range", "GL_KHR_debug", "GL_KHR_texture_compression_astc_ldr",
    "GL_EXT_color_buffer_float", "GL_EXT_copy_image", "GL_OES_copy_image", "GL_EXT_texture_storage",
    "GL_OES_mapbuffer", "GL_EXT_buffer_storage", "GL_EXT_texture_border_clamp", "GL_OES_get_program_binary",
    "GL_EXT_shader_framebuffer_fetch_non_coherent", "GL_ANDROID_extension_pack_es31a", "GL_OES_EGL_image",
};
#define NEXTS (int)(sizeof(EXTS) / sizeof(EXTS[0]))
static char g_ext_string[2048];

const GLubyte* glGetString(GLenum name) {
    switch (name) {
    case GL_VENDOR: return (const GLubyte*)"Mesa";
    case GL_RENDERER: return (const GLubyte*)"osrsnx host stub (no rendering)";
    case GL_VERSION: return (const GLubyte*)"OpenGL ES 3.2 osrsnx-host";
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte*)"OpenGL ES GLSL ES 3.20";
    case GL_EXTENSIONS:
        if (!g_ext_string[0])
            for (int i = 0; i < NEXTS; i++) {
                strcat(g_ext_string, EXTS[i]);
                strcat(g_ext_string, " ");
            }
        return (const GLubyte*)g_ext_string;
    }
    return (const GLubyte*)"";
}

const GLubyte* glGetStringi(GLenum name, GLuint i) {
    if (name == GL_EXTENSIONS && i < (GLuint)NEXTS)
        return (const GLubyte*)EXTS[i];
    return NULL;
}

static GLint int_value(GLenum p) {
    switch (p) {
    case GL_NUM_EXTENSIONS: return NEXTS;
    case GL_MAJOR_VERSION: return 3;
    case GL_MINOR_VERSION: return 2;
    case GL_MAX_TEXTURE_SIZE: return 16384;
    case GL_MAX_CUBE_MAP_TEXTURE_SIZE: return 16384;
    case GL_MAX_3D_TEXTURE_SIZE: return 2048;
    case GL_MAX_ARRAY_TEXTURE_LAYERS: return 2048;
    case GL_MAX_RENDERBUFFER_SIZE: return 16384;
    case GL_MAX_VIEWPORT_DIMS: return 16384;
    case GL_MAX_VERTEX_ATTRIBS: return 16;
    case GL_MAX_TEXTURE_IMAGE_UNITS: return 32;
    case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: return 96;
    case GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS: return 32;
    case GL_MAX_DRAW_BUFFERS: return 8;
    case GL_MAX_COLOR_ATTACHMENTS: return 8;
    case GL_MAX_SAMPLES: return 8;
    case GL_MAX_UNIFORM_BUFFER_BINDINGS: return 72;
    case GL_MAX_UNIFORM_BLOCK_SIZE: return 65536;
    case GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT: return 64;
    case GL_MAX_VERTEX_UNIFORM_VECTORS: return 4096;
    case GL_MAX_FRAGMENT_UNIFORM_VECTORS: return 4096;
    case GL_MAX_VARYING_VECTORS: return 32;
    case GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT: return 16;
    case GL_NUM_PROGRAM_BINARY_FORMATS: return 0;
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS: return 0;
    case GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS: return 16;
    case GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS: return 1024;
    case GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT: return 16;
    case GL_MAX_ELEMENT_INDEX: return 0x7fffffff;
    }
    return 1;
}

void glGetIntegerv(GLenum p, GLint* v) {
    if (!v) return;
    if (p == GL_MAX_VIEWPORT_DIMS) { v[0] = v[1] = 16384; return; }
    if (p == GL_VIEWPORT) { v[0] = v[1] = 0; v[2] = 1280; v[3] = 720; return; }
    if (p == GL_COMPRESSED_TEXTURE_FORMATS || p == GL_PROGRAM_BINARY_FORMATS) return;
    if (p == GL_MAX_COMPUTE_WORK_GROUP_COUNT || p == GL_MAX_COMPUTE_WORK_GROUP_SIZE) { v[0] = 1024; return; }
    *v = int_value(p);
}
void glGetInteger64v(GLenum p, GLint64* v) { if (v) *v = int_value(p); }
void glGetFloatv(GLenum p, GLfloat* v) {
    if (!v) return;
    if (p == GL_ALIASED_LINE_WIDTH_RANGE || p == GL_ALIASED_POINT_SIZE_RANGE) { v[0] = 1; v[1] = 64; return; }
    *v = (GLfloat)int_value(p);
}
void glGetBooleanv(GLenum p, GLboolean* v) { if (v) *v = GL_FALSE; (void)p; }
GLenum glGetError(void) { return GL_NO_ERROR; }

static GLuint g_next_id = 1;
static GLuint next_id(void) { return __atomic_fetch_add(&g_next_id, 1, __ATOMIC_RELAXED); }
static void gen(GLsizei n, GLuint* ids) { for (GLsizei i = 0; i < n; i++) ids[i] = next_id(); }
void glGenTextures(GLsizei n, GLuint* ids) { gen(n, ids); }
void glGenBuffers(GLsizei n, GLuint* ids) { gen(n, ids); }
void glGenFramebuffers(GLsizei n, GLuint* ids) { gen(n, ids); }
void glGenRenderbuffers(GLsizei n, GLuint* ids) { gen(n, ids); }
void glGenVertexArrays(GLsizei n, GLuint* ids) { gen(n, ids); }
void glGenQueries(GLsizei n, GLuint* ids) { gen(n, ids); }
void glGenSamplers(GLsizei n, GLuint* ids) { gen(n, ids); }
void glGenTransformFeedbacks(GLsizei n, GLuint* ids) { gen(n, ids); }
void glGenProgramPipelines(GLsizei n, GLuint* ids) { gen(n, ids); }
GLuint glCreateShader(GLenum t) { (void)t; return next_id(); }
GLuint glCreateProgram(void) { return next_id(); }
GLboolean glIsTexture(GLuint id) { return id != 0; }
GLboolean glIsBuffer(GLuint id) { return id != 0; }
GLboolean glIsFramebuffer(GLuint id) { return id != 0; }
GLboolean glIsProgram(GLuint id) { return id != 0; }
GLboolean glIsShader(GLuint id) { return id != 0; }
GLboolean glIsEnabled(GLenum c) { (void)c; return GL_FALSE; }

void glGetShaderiv(GLuint s, GLenum p, GLint* v) {
    (void)s;
    if (v) *v = (p == GL_COMPILE_STATUS) ? GL_TRUE : 0;
}
void glGetProgramiv(GLuint s, GLenum p, GLint* v) {
    (void)s;
    if (v) *v = (p == GL_LINK_STATUS || p == GL_VALIDATE_STATUS) ? GL_TRUE : 0;
}
void glGetShaderInfoLog(GLuint s, GLsizei max, GLsizei* len, GLchar* log) {
    (void)s;
    if (len) *len = 0;
    if (log && max) log[0] = 0;
}
void glGetProgramInfoLog(GLuint s, GLsizei max, GLsizei* len, GLchar* log) { glGetShaderInfoLog(s, max, len, log); }
GLint glGetUniformLocation(GLuint p, const GLchar* n) { (void)p; (void)n; return (GLint)(next_id() & 0x3ff); }
GLint glGetAttribLocation(GLuint p, const GLchar* n) { (void)p; (void)n; return 0; }
GLuint glGetUniformBlockIndex(GLuint p, const GLchar* n) { (void)p; (void)n; return 0; }
GLuint glGetProgramResourceIndex(GLuint p, GLenum i, const GLchar* n) { (void)p; (void)i; (void)n; return 0; }
GLenum glCheckFramebufferStatus(GLenum t) { (void)t; return GL_FRAMEBUFFER_COMPLETE; }

/* buffers: sizes per object, so a map gives real memory of the right size */
#define MAXBUF 65536
static GLsizeiptr g_size[MAXBUF];
static void* g_store[MAXBUF];
static __thread GLuint g_bound[16];
static int slot(GLenum t) { return (int)(t & 0xf); }
void glBindBuffer(GLenum t, GLuint b) { g_bound[slot(t)] = b; }
void glBufferData(GLenum t, GLsizeiptr size, const void* data, GLenum usage) {
    (void)usage;
    GLuint b = g_bound[slot(t)] % MAXBUF;
    free(g_store[b]);
    g_store[b] = calloc(1, size > 0 ? (size_t)size : 1);
    g_size[b] = size;
    if (data && size > 0) memcpy(g_store[b], data, (size_t)size);
}
void* glMapBufferRange(GLenum t, GLintptr off, GLsizeiptr len, GLbitfield access) {
    (void)access;
    GLuint b = g_bound[slot(t)] % MAXBUF;
    if (!g_store[b] || off + len > g_size[b]) {
        free(g_store[b]);
        g_store[b] = calloc(1, (size_t)(off + len) + 16);
        g_size[b] = off + len;
    }
    return (char*)g_store[b] + off;
}
void* glMapBufferOES(GLenum t, GLenum access) {
    (void)access;
    GLuint b = g_bound[slot(t)] % MAXBUF;
    if (!g_store[b]) g_store[b] = calloc(1, 1 << 20), g_size[b] = 1 << 20;
    return g_store[b];
}
GLboolean glUnmapBuffer(GLenum t) { (void)t; return GL_TRUE; }
GLboolean glUnmapBufferOES(GLenum t) { (void)t; return GL_TRUE; }

static uintptr_t g_sync = 0x1000;
GLsync glFenceSync(GLenum c, GLbitfield f) { (void)c; (void)f; return (GLsync)__atomic_add_fetch(&g_sync, 16, __ATOMIC_RELAXED); }
GLenum glClientWaitSync(GLsync s, GLbitfield f, GLuint64 t) { (void)s; (void)f; (void)t; return GL_ALREADY_SIGNALED; }
GLboolean glIsSync(GLsync s) { return s != 0; }
void glGetSynciv(GLsync s, GLenum p, GLsizei n, GLsizei* len, GLint* v) {
    (void)s; (void)n;
    if (len) *len = 1;
    if (v) *v = (p == GL_SYNC_STATUS) ? GL_SIGNALED : 0;
}

/* ---- EGL ---- */
static __thread EGLContext g_cur_ctx;
static __thread EGLSurface g_cur_draw, g_cur_read;
static uintptr_t g_handles = 0x100;
static void* handle(void) { return (void*)__atomic_add_fetch(&g_handles, 16, __ATOMIC_RELAXED); }

EGLDisplay eglGetDisplay(EGLNativeDisplayType d) { (void)d; ELOG("eglGetDisplay"); return (EGLDisplay)1; }
EGLDisplay eglGetPlatformDisplay(EGLenum p, void* d, const EGLAttrib* a) { (void)p; (void)d; (void)a; return (EGLDisplay)1; }
EGLDisplay eglGetPlatformDisplayEXT(EGLenum p, void* d, const EGLint* a) { (void)p; (void)d; (void)a; return (EGLDisplay)1; }
EGLBoolean eglInitialize(EGLDisplay d, EGLint* ma, EGLint* mi) { (void)d; ELOG("eglInitialize"); if (ma) *ma = 1; if (mi) *mi = 5; return EGL_TRUE; }
EGLBoolean eglChooseConfig(EGLDisplay d, const EGLint* a, EGLConfig* c, EGLint size, EGLint* num) {
    (void)d; (void)a;
    if (c && size > 0) c[0] = (EGLConfig)1;
    if (num) *num = 1;
    return EGL_TRUE;
}
EGLBoolean eglGetConfigs(EGLDisplay d, EGLConfig* c, EGLint size, EGLint* num) { return eglChooseConfig(d, NULL, c, size, num); }
EGLBoolean eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint a, EGLint* v) {
    (void)d; (void)c;
    switch (a) {
    case EGL_RED_SIZE: case EGL_GREEN_SIZE: case EGL_BLUE_SIZE: case EGL_ALPHA_SIZE: *v = 8; break;
    case EGL_DEPTH_SIZE: *v = 24; break;
    case EGL_STENCIL_SIZE: *v = 8; break;
    case EGL_SAMPLES: case EGL_SAMPLE_BUFFERS: *v = 0; break;
    case EGL_RENDERABLE_TYPE: *v = EGL_OPENGL_ES2_BIT | EGL_OPENGL_ES3_BIT; break;
    case EGL_SURFACE_TYPE: *v = EGL_WINDOW_BIT | EGL_PBUFFER_BIT; break;
    case EGL_NATIVE_VISUAL_ID: *v = 1; break;
    case EGL_CONFIG_ID: *v = 1; break;
    default: *v = 0;
    }
    return EGL_TRUE;
}
EGLSurface eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint* a) {
    (void)d; (void)c; (void)a;
    void* h = handle();
    ELOG("eglCreateWindowSurface(window %p) -> %p", (void*)w, h);
    return h;
}
EGLSurface eglCreatePbufferSurface(EGLDisplay d, EGLConfig c, const EGLint* a) {
    (void)d; (void)c; (void)a;
    void* h = handle();
    ELOG("eglCreatePbufferSurface -> %p", h);
    return h;
}
EGLContext eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext s, const EGLint* a) {
    (void)d; (void)c; (void)a;
    void* h = handle();
    ELOG("eglCreateContext(share %p) -> %p", s, h);
    return h;
}
EGLBoolean eglDestroyContext(EGLDisplay d, EGLContext c) { (void)d; ELOG("eglDestroyContext(%p)", c); return EGL_TRUE; }
EGLBoolean eglDestroySurface(EGLDisplay d, EGLSurface s) { (void)d; ELOG("eglDestroySurface(%p)", s); return EGL_TRUE; }
EGLBoolean eglTerminate(EGLDisplay d) { (void)d; ELOG("eglTerminate"); return EGL_TRUE; }
EGLBoolean eglMakeCurrent(EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext c) {
    (void)d;
    ELOG("eglMakeCurrent(draw %p, read %p, ctx %p) (was ctx %p)", dr, rd, c, g_cur_ctx);
    g_cur_ctx = c;
    g_cur_draw = dr;
    g_cur_read = rd;
    return EGL_TRUE;
}
EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface s) {
    (void)d;
    static int n;
    if (n++ < 5) ELOG("eglSwapBuffers(%p)", s);
    struct timespec ts = {0, 16000000};
    nanosleep(&ts, NULL);
    return EGL_TRUE;
}
EGLBoolean eglSwapInterval(EGLDisplay d, EGLint i) { (void)d; (void)i; return EGL_TRUE; }
EGLBoolean eglQuerySurface(EGLDisplay d, EGLSurface s, EGLint a, EGLint* v) {
    (void)d; (void)s;
    *v = a == EGL_WIDTH ? 1280 : a == EGL_HEIGHT ? 720 : 0;
    return EGL_TRUE;
}
EGLBoolean eglQueryContext(EGLDisplay d, EGLContext c, EGLint a, EGLint* v) {
    (void)d; (void)c;
    *v = a == EGL_CONTEXT_CLIENT_VERSION ? 3 : 0;
    return EGL_TRUE;
}
EGLint eglGetError(void) { return EGL_SUCCESS; }
const char* eglQueryString(EGLDisplay d, EGLint n) {
    (void)d;
    if (n == EGL_VERSION) return "1.5 osrsnx-host";
    if (n == EGL_VENDOR) return "osrsnx";
    if (n == EGL_CLIENT_APIS) return "OpenGL_ES";
    return "";
}
EGLContext eglGetCurrentContext(void) { return g_cur_ctx; }
EGLDisplay eglGetCurrentDisplay(void) { return g_cur_ctx ? (EGLDisplay)1 : EGL_NO_DISPLAY; }
EGLSurface eglGetCurrentSurface(EGLint r) { return r == EGL_READ ? g_cur_read : g_cur_draw; }
EGLBoolean eglBindAPI(EGLenum a) { (void)a; return EGL_TRUE; }

static void noop(void) {}
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* name) {
    for (const StubEntry* e = g_gl_stubs; e->name; e++)
        if (strcmp(e->name, name) == 0)
            return (__eglMustCastToProperFunctionPointerType)e->fn;
    return (__eglMustCastToProperFunctionPointerType)noop;
}
