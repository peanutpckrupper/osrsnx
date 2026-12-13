/* SPDX-License-Identifier: MIT
 * osrsnx: the NDK libraries the engine links: liblog, the parts of
 * libandroid it uses (ALooper, AAssetManager, AConfiguration, ANativeWindow),
 * and the EGL calls that need the console's window.
 */
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include <EGL/egl.h>
#include <GLES3/gl31.h>

#include "jvm.h"
#include "osrsnx.h"
#include "shim.h"

/* ------------------------------------------------------------------ */
/* liblog                                                              */
/* ------------------------------------------------------------------ */

static const char* prio_name(int prio) {
    static const char* const names[] = {"?", "?", "V", "D", "I", "W", "E", "F", "S"};
    return prio >= 0 && prio <= 8 ? names[prio] : "?";
}

int b___android_log_print(int prio, const char* tag, const char* fmt, ...) {
    char t[96];
    snprintf(t, sizeof(t), "%s/%s", prio_name(prio), tag ? tag : "");
    va_list ap;
    va_start(ap, fmt);
    log_vwrite(t, fmt, ap);
    va_end(ap);
    return 1;
}

void b___android_log_assert(const char* cond, const char* tag, const char* fmt, ...) {
    char msg[1024] = "";
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(msg, sizeof(msg), fmt, ap);
        va_end(ap);
    }
    fatal("assertion failed (%s) %s: %s", cond ? cond : "", tag ? tag : "", msg);
}

/* ------------------------------------------------------------------ */
/* ALooper                                                             */
/* ------------------------------------------------------------------ */

#define ALOOPER_POLL_WAKE     (-1)
#define ALOOPER_POLL_CALLBACK (-2)
#define ALOOPER_POLL_TIMEOUT  (-3)
#define ALOOPER_POLL_ERROR    (-4)
#define ALOOPER_EVENT_INPUT  (1 << 0)
#define ALOOPER_EVENT_OUTPUT (1 << 1)
#define ALOOPER_EVENT_ERROR  (1 << 2)
#define ALOOPER_EVENT_HANGUP (1 << 3)
#define ALOOPER_PREPARE_ALLOW_NON_CALLBACKS 1

typedef int (*ALooper_callbackFunc)(int fd, int events, void* data);

typedef struct LooperFd {
    int fd;
    int ident;
    int events;
    ALooper_callbackFunc callback;
    void* data;
} LooperFd;

typedef struct ALooper {
    uint32_t magic;
    int refs;
    Mutex lock;
    LooperFd* fds;
    int nfds, capfds;
} ALooper;

#define LOOPER_MAGIC 0x4C4F4F50u
static __thread ALooper* t_looper;

ALooper* b_ALooper_forThread(void) {
    return t_looper;
}

ALooper* b_ALooper_prepare(int opts) {
    (void)opts;
    if (!t_looper) {
        ALooper* l = calloc(1, sizeof(*l));
        l->magic = LOOPER_MAGIC;
        l->refs = 1;
        mutexInit(&l->lock);
        t_looper = l;
    }
    return t_looper;
}

void b_ALooper_acquire(ALooper* l) {
    if (l)
        __atomic_add_fetch(&l->refs, 1, __ATOMIC_ACQ_REL);
}

void b_ALooper_release(ALooper* l) {
    // A looper belongs to its thread for the life of the thread.
    if (l)
        __atomic_sub_fetch(&l->refs, 1, __ATOMIC_ACQ_REL);
}

int b_ALooper_addFd(ALooper* l, int fd, int ident, int events, ALooper_callbackFunc cb, void* data) {
    if (!l || fd < 0)
        return -1;
    mutexLock(&l->lock);
    int i;
    for (i = 0; i < l->nfds; i++)
        if (l->fds[i].fd == fd)
            break;
    if (i == l->nfds) {
        if (l->nfds == l->capfds) {
            l->capfds = l->capfds ? l->capfds * 2 : 8;
            l->fds = realloc(l->fds, l->capfds * sizeof(*l->fds));
        }
        l->nfds++;
    }
    l->fds[i] = (LooperFd){fd, cb ? ALOOPER_POLL_CALLBACK : ident, events, cb, data};
    mutexUnlock(&l->lock);
    fd_notify_all();
    return 1;
}

int b_ALooper_removeFd(ALooper* l, int fd) {
    if (!l)
        return -1;
    mutexLock(&l->lock);
    int found = 0;
    for (int i = 0; i < l->nfds; i++) {
        if (l->fds[i].fd == fd) {
            l->fds[i] = l->fds[--l->nfds];
            found = 1;
            break;
        }
    }
    mutexUnlock(&l->lock);
    return found;
}

struct b_pollfd { int fd; short events; short revents; };
int b_poll(struct b_pollfd* fds, unsigned long nfds, int timeout_ms);

int b_ALooper_pollOnce(int timeout_ms, int* out_fd, int* out_events, void** out_data) {
    WATCH_WAIT("ALooper_pollOnce", timeout_ms, 0);
    ALooper* l = t_looper;
    if (!l)
        return ALOOPER_POLL_ERROR;
    mutexLock(&l->lock);
    const int n = l->nfds;
    LooperFd* snap = malloc((n ? n : 1) * sizeof(LooperFd));
    memcpy(snap, l->fds, n * sizeof(LooperFd));
    mutexUnlock(&l->lock);

    struct b_pollfd* p = malloc((n ? n : 1) * sizeof(*p));
    for (int i = 0; i < n; i++) {
        p[i].fd = snap[i].fd;
        p[i].events = (short)(((snap[i].events & ALOOPER_EVENT_INPUT) ? POLLIN : 0) |
                              ((snap[i].events & ALOOPER_EVENT_OUTPUT) ? POLLOUT : 0));
        p[i].revents = 0;
    }
    int rc;
    if (n == 0) {
        if (timeout_ms != 0)
            fd_internal_wait(fd_internal_generation(), timeout_ms < 0 ? -1 : (int64_t)timeout_ms * 1000000LL);
        rc = 0;
    } else {
        rc = b_poll(p, (unsigned long)n, timeout_ms);
    }
    int result = rc < 0 ? ALOOPER_POLL_ERROR : ALOOPER_POLL_TIMEOUT;
    if (rc > 0) {
        bool callbacks = false;
        for (int i = 0; i < n; i++) {
            if (!p[i].revents)
                continue;
            const int ev = ((p[i].revents & POLLIN) ? ALOOPER_EVENT_INPUT : 0) |
                           ((p[i].revents & POLLOUT) ? ALOOPER_EVENT_OUTPUT : 0) |
                           ((p[i].revents & POLLERR) ? ALOOPER_EVENT_ERROR : 0) |
                           ((p[i].revents & POLLHUP) ? ALOOPER_EVENT_HANGUP : 0);
            if (snap[i].callback) {
                callbacks = true;
                if (snap[i].callback(snap[i].fd, ev, snap[i].data) == 0)
                    b_ALooper_removeFd(l, snap[i].fd);
                continue;
            }
            if (out_fd) *out_fd = snap[i].fd;
            if (out_events) *out_events = ev;
            if (out_data) *out_data = snap[i].data;
            result = snap[i].ident;
            callbacks = false;
            break;
        }
        if (callbacks)
            result = ALOOPER_POLL_CALLBACK;
    }
    free(p);
    free(snap);
    return result;
}

/* ------------------------------------------------------------------ */
/* AAssetManager and AConfiguration                                    */
/* ------------------------------------------------------------------ */

typedef struct AAssetManager {
    uint32_t magic;
} AAssetManager;

static AAssetManager g_asset_manager = {0x41534D47u};

AAssetManager* b_AAssetManager_fromJava(JNIEnv* env, jobject obj) {
    (void)env;
    (void)obj;
    return &g_asset_manager;
}

typedef struct AConfiguration {
    char language[3];
    char country[3];
} AConfiguration;

static char g_language[3] = "en";
static char g_country[3] = "US";

/// Reads the console's system language ("en-US", "ja", "pt-BR", ...).
void ndk_load_language(void) {
    if (R_FAILED(setInitialize()))
        return;
    u64 code = 0;
    SetLanguage lang;
    if (R_SUCCEEDED(setGetSystemLanguage(&code)) && R_SUCCEEDED(setMakeLanguage(code, &lang))) {
        char tag[9];
        memcpy(tag, &code, 8);
        tag[8] = 0;
        if (tag[0] && tag[1]) {
            g_language[0] = tag[0];
            g_language[1] = tag[1];
            g_language[2] = 0;
            if (tag[2] == '-' && tag[3] && tag[4]) {
                g_country[0] = tag[3];
                g_country[1] = tag[4];
                g_country[2] = 0;
            } else {
                g_country[0] = 0;
            }
        }
        LOGI("system language: %s (%s-%s)", tag, g_language, g_country);
    }
    setExit();
}

const char* ndk_language(void) { return g_language; }
const char* ndk_country(void) { return g_country; }

AConfiguration* b_AConfiguration_new(void) {
    return calloc(1, sizeof(AConfiguration));
}

void b_AConfiguration_delete(AConfiguration* c) {
    free(c);
}

void b_AConfiguration_fromAssetManager(AConfiguration* c, AAssetManager* am) {
    (void)am;
    memcpy(c->language, g_language, 3);
    memcpy(c->country, g_country, 3);
}

void b_AConfiguration_getLanguage(AConfiguration* c, char* out) {
    out[0] = c->language[0];
    out[1] = c->language[1];
}

void b_AConfiguration_getCountry(AConfiguration* c, char* out) {
    out[0] = c->country[0];
    out[1] = c->country[1];
}

/* ------------------------------------------------------------------ */
/* ANativeWindow                                                       */
/* ------------------------------------------------------------------ */

#define WINDOW_MAGIC 0x414E5749u

typedef struct ANativeWindow {
    uint32_t magic;
    int refs;
} ANativeWindow;

static ANativeWindow g_window = {WINDOW_MAGIC, 1};

ANativeWindow* b_ANativeWindow_fromSurface(JNIEnv* env, jobject surface) {
    (void)env;
    if (!surface)
        return NULL;
    __atomic_add_fetch(&g_window.refs, 1, __ATOMIC_ACQ_REL);
    return &g_window;
}

void b_ANativeWindow_acquire(ANativeWindow* w) {
    if (w)
        __atomic_add_fetch(&w->refs, 1, __ATOMIC_ACQ_REL);
}

void b_ANativeWindow_release(ANativeWindow* w) {
    if (w)
        __atomic_sub_fetch(&w->refs, 1, __ATOMIC_ACQ_REL);
}

void ndk_window_size(int* w, int* h) {
    u32 ww = 0, hh = 0;
    if (R_SUCCEEDED(nwindowGetDimensions(nwindowGetDefault(), &ww, &hh)) && ww && hh) {
        *w = (int)ww;
        *h = (int)hh;
    } else {
        *w = 1920;
        *h = 1080;
    }
}

int32_t b_ANativeWindow_getWidth(ANativeWindow* w) {
    (void)w;
    int ww, hh;
    ndk_window_size(&ww, &hh);
    return ww;
}

int32_t b_ANativeWindow_getHeight(ANativeWindow* w) {
    (void)w;
    int ww, hh;
    ndk_window_size(&ww, &hh);
    return hh;
}

/* ------------------------------------------------------------------ */
/* EGL                                                                 */
/* ------------------------------------------------------------------ */

static void log_attribs(const char* what, const EGLint* a) {
    char buf[512];
    size_t p = 0;
    buf[0] = 0;
    for (int i = 0; a && a[i] != EGL_NONE && i < 64 && p < sizeof(buf) - 24; i += 2)
        p += (size_t)snprintf(buf + p, sizeof(buf) - p, " 0x%x=%d", a[i], a[i + 1]);
    LOGI("%s:%s", what, buf);
}

/* eglTerminate keeps the driver. The engine probes EGL on the UI thread
 * (surface, context, two frames), terminates the display, and initializes it
 * again on its render thread. In OunceVK the last eglTerminate destroys the
 * zink screen, the Vulkan device and the GPU platform, and eglInitialize
 * builds them again, so the game would start on a second GPU stack made a
 * moment after the first was torn down: a path no other OunceVK program takes.
 * Android's drivers make that round trip cheap; here the display stays
 * initialized for the life of the process, which EGL allows (handles from
 * before the terminate are not used again: the engine destroyed its surface
 * and context first). */
static bool g_egl_live;
static EGLint g_egl_major, g_egl_minor;

EGLBoolean b_eglInitialize(EGLDisplay dpy, EGLint* major, EGLint* minor) {
    if (!g_egl_live) {
        if (!eglInitialize(dpy, &g_egl_major, &g_egl_minor)) {
            LOGE("eglInitialize failed: EGL error 0x%x", eglGetError());
            return EGL_FALSE;
        }
        g_egl_live = true;
        LOGI("eglInitialize: EGL %d.%d", g_egl_major, g_egl_minor);
    } else {
        LOGI("eglInitialize: the display is still initialized (eglTerminate keeps it)");
    }
    if (major)
        *major = g_egl_major;
    if (minor)
        *minor = g_egl_minor;
    return EGL_TRUE;
}

EGLBoolean b_eglTerminate(EGLDisplay dpy) {
    (void)dpy;
    // What eglTerminate does to the calling thread, without the teardown.
    if (eglGetCurrentContext() != EGL_NO_CONTEXT)
        eglMakeCurrent(eglGetCurrentDisplay(), EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    LOGI("eglTerminate: kept the display initialized");
    return EGL_TRUE;
}

EGLSurface b_eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config, void* win, const EGLint* attribs) {
    NWindow* nw = nwindowGetDefault();
    if (win != &g_window)
        LOGW("eglCreateWindowSurface: window %p is not osrsnx's; using the console's window", win);
    log_attribs("eglCreateWindowSurface attributes", attribs);
    EGLSurface s = eglCreateWindowSurface(dpy, config, (EGLNativeWindowType)nw, attribs);
    if (s == EGL_NO_SURFACE)
        LOGE("eglCreateWindowSurface failed: EGL error 0x%x", eglGetError());
    else
        LOGI("eglCreateWindowSurface: %p", s);
    return s;
}

EGLBoolean b_eglChooseConfig(EGLDisplay dpy, const EGLint* attribs, EGLConfig* configs, EGLint size, EGLint* num) {
    static bool logged;
    if (!logged) {
        logged = true;
        log_attribs("eglChooseConfig attributes", attribs);
    }
    EGLBoolean r = eglChooseConfig(dpy, attribs, configs, size, num);
    if (!r || (num && *num == 0))
        LOGW("eglChooseConfig: %s, %d configs (EGL error 0x%x)", r ? "ok" : "failed", num ? *num : -1, eglGetError());
    return r;
}

EGLContext b_eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share, const EGLint* attribs) {
    log_attribs("eglCreateContext attributes", attribs);
    // Android's default API is OpenGL ES; make that explicit for Mesa.
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLContext c = eglCreateContext(dpy, config, share, attribs);
    if (c == EGL_NO_CONTEXT)
        LOGE("eglCreateContext failed: EGL error 0x%x", eglGetError());
    return c;
}

EGLBoolean b_eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    EGLBoolean r = eglMakeCurrent(dpy, draw, read, ctx);
    if (!r) {
        LOGE("eglMakeCurrent failed: EGL error 0x%x", eglGetError());
    } else if (ctx != EGL_NO_CONTEXT) {
        static bool logged;
        if (!logged) {
            logged = true;
            LOGI("GL_VENDOR: %s", (const char*)glGetString(GL_VENDOR));
            LOGI("GL_RENDERER: %s", (const char*)glGetString(GL_RENDERER));
            LOGI("GL_VERSION: %s", (const char*)glGetString(GL_VERSION));
            LOGI("GL_SHADING_LANGUAGE_VERSION: %s", (const char*)glGetString(GL_SHADING_LANGUAGE_VERSION));
            LOGI("GL_EXTENSIONS: %s", (const char*)glGetString(GL_EXTENSIONS));
        }
    }
    return r;
}

/* The engine compiles and links on four worker threads with shared
 * contexts. With g_gl_compile_serial those calls run one at a time. */
bool g_gl_compile_serial = true;
static Mutex g_gl_compile_lock;

#define GL_SERIAL(call)                          \
    do {                                         \
        if (g_gl_compile_serial) {               \
            mutexLock(&g_gl_compile_lock);       \
            call;                                \
            mutexUnlock(&g_gl_compile_lock);     \
        } else {                                 \
            call;                                \
        }                                        \
    } while (0)

void b_glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) {
    GL_SERIAL(glShaderSource(shader, count, string, length));
}
void b_glCompileShader(GLuint shader) { GL_SERIAL(glCompileShader(shader)); }
void b_glLinkProgram(GLuint program) { GL_SERIAL(glLinkProgram(program)); }
void b_glProgramBinary(GLuint program, GLenum format, const void* binary, GLsizei length) {
    GL_SERIAL(glProgramBinary(program, format, binary, length));
}

/* Frames per second, for comparing settings (mesa=serial / threaded): the
 * window surface's swaps, logged every 10 seconds with the slowest frame. */
EGLBoolean b_eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    static u64 window_start, last, worst;
    static u32 frames;
    const EGLBoolean r = eglSwapBuffers(dpy, surface);
    const u64 now = armTicksToNs(armGetSystemTick());
    if (!window_start)
        window_start = now;
    if (last && now - last > worst)
        worst = now - last;
    last = now;
    frames++;
    if (now - window_start >= 10000000000ULL) {
        const u64 span = now - window_start;
        LOGI("fps: %u.%u over the last %llu s (slowest frame %llu ms)", (unsigned)(frames * 10000000000ULL / span / 10),
             (unsigned)(frames * 10000000000ULL / span % 10), (unsigned long long)(span / 1000000000ULL),
             (unsigned long long)(worst / 1000000ULL));
        window_start = now;
        frames = 0;
        worst = 0;
    }
    return r;
}

/* Extension functions, resolved through EGL on first use. */
typedef void (*PFN_CopyImageSubData)(GLuint, GLenum, GLint, GLint, GLint, GLint, GLuint, GLenum, GLint, GLint,
                                     GLint, GLint, GLsizei, GLsizei, GLsizei);
typedef void* (*PFN_MapBuffer)(GLenum, GLenum);

void b_glCopyImageSubDataEXT(GLuint src, GLenum st, GLint sl, GLint sx, GLint sy, GLint sz, GLuint dst, GLenum dt,
                             GLint dl, GLint dx, GLint dy, GLint dz, GLsizei w, GLsizei h, GLsizei d) {
    static PFN_CopyImageSubData fn;
    if (!fn) {
        fn = (PFN_CopyImageSubData)eglGetProcAddress("glCopyImageSubDataEXT");
        if (!fn)
            fn = (PFN_CopyImageSubData)eglGetProcAddress("glCopyImageSubData");
        if (!fn)
            fatal("glCopyImageSubDataEXT is not available from the driver");
    }
    fn(src, st, sl, sx, sy, sz, dst, dt, dl, dx, dy, dz, w, h, d);
}

void* b_glMapBufferOES(GLenum target, GLenum access) {
    static PFN_MapBuffer fn;
    if (!fn) {
        fn = (PFN_MapBuffer)eglGetProcAddress("glMapBufferOES");
        if (!fn)
            fatal("glMapBufferOES is not available from the driver");
    }
    return fn(target, access);
}
