/* SPDX-License-Identifier: MIT
 * osrsnx: the engine's imports, and what each one is bound to.
 *
 * Generated from the engine library's dynamic symbol table (all 502 of its
 * undefined symbols). Names bound to b_ functions are osrsnx's shims, where
 * bionic and Horizon differ; the rest are the same functions in newlib,
 * zlib or OunceVK (EGL, OpenGL ES), with the same ABI.
 */
#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wchar.h>
#include <malloc.h>
#include <zlib.h>
#include <EGL/egl.h>
#include <GLES3/gl31.h>

#include "osrsnx.h"

void* imports_lookup(const char* name);
void* imports_resolve(const char* name, bool weak);

/* newlib declares these only for some feature-test settings. */
void* memrchr(const void*, int, size_t);
char* strtok_r(char*, const char*, char**);
size_t malloc_usable_size(void*);
int __cxa_atexit(void (*)(void*), void*, void*);
void __cxa_finalize(void*);
size_t mbsnrtowcs(wchar_t*, const char**, size_t, size_t, mbstate_t*);
size_t wcsnrtombs(char*, const wchar_t**, size_t, size_t, mbstate_t*);

/* The shims. Only their addresses are taken here. */
extern void b_strtold(void);
extern void b_wcstold(void);
extern char b___sF[];
extern const void* b_SL_IID_BUFFERQUEUE;
extern const void* b_SL_IID_ENGINE;
extern const void* b_SL_IID_PLAY;
extern const void* b_SL_IID_VOLUME;
extern void b_AAssetManager_fromJava(void);
extern void b_AConfiguration_delete(void);
extern void b_AConfiguration_fromAssetManager(void);
extern void b_AConfiguration_getCountry(void);
extern void b_AConfiguration_getLanguage(void);
extern void b_AConfiguration_new(void);
extern void b_ALooper_acquire(void);
extern void b_ALooper_addFd(void);
extern void b_ALooper_forThread(void);
extern void b_ALooper_pollOnce(void);
extern void b_ALooper_prepare(void);
extern void b_ALooper_release(void);
extern void b_ALooper_removeFd(void);
extern void b_ANativeWindow_acquire(void);
extern void b_ANativeWindow_fromSurface(void);
extern void b_ANativeWindow_getHeight(void);
extern void b_ANativeWindow_getWidth(void);
extern void b_ANativeWindow_release(void);
extern void b___FD_SET_chk(void);
extern void b___android_log_assert(void);
extern void b___android_log_print(void);
extern void b___ctype_get_mb_cur_max(void);
extern void b___cxa_thread_atexit_impl(void);
extern void b___errno(void);
extern void b___memcpy_chk(void);
extern void b___memmove_chk(void);
extern void b___memset_chk(void);
extern void b___read_chk(void);
extern void b___stack_chk_fail(void);
extern void b___strlen_chk(void);
extern void b___strncpy_chk2(void);
extern void b___system_property_get(void);
extern void b___vsnprintf_chk(void);
extern void b_abort(void);
extern void b_accept(void);
extern void b_access(void);
extern void b_android_set_abort_message(void);
extern void b_basename(void);
extern void b_bind(void);
extern void b_chmod(void);
extern void b_clock(void);
extern void b_clock_gettime(void);
extern void b_close(void);
extern void b_closedir(void);
extern void b_closelog(void);
extern void b_connect(void);
extern void b_dl_iterate_phdr(void);
extern void b_dladdr(void);
extern void b_dlclose(void);
extern void b_dlerror(void);
extern void b_dlopen(void);
extern void b_dlsym(void);
extern void b_dup2(void);
extern void b_eglChooseConfig(void);
extern void b_eglCreateContext(void);
extern void b_eglCreateWindowSurface(void);
extern void b_eglMakeCurrent(void);
extern void b_eglInitialize(void);
extern void b_eglSwapBuffers(void);
extern void b_glShaderSource(void);
extern void b_glCompileShader(void);
extern void b_glLinkProgram(void);
extern void b_glProgramBinary(void);
extern void b_eglTerminate(void);
extern void b_execl(void);
extern void b_execvp(void);
extern void b_exit(void);
extern void b_fchmod(void);
extern void b_fchown(void);
extern void b_fclose(void);
extern void b_fcntl(void);
extern void b_fdopen(void);
extern void b_feof(void);
extern void b_ferror(void);
extern void b_fflush(void);
extern void b_fgetc(void);
extern void b_fgets(void);
extern void b_fileno(void);
extern void b_fopen(void);
extern void b_fork(void);
extern void b_fprintf(void);
extern void b_fputc(void);
extern void b_fputs(void);
extern void b_fread(void);
extern void b_freeaddrinfo(void);
extern void b_freelocale(void);
extern void b_fseek(void);
extern void b_fseeko(void);
extern void b_fstat(void);
extern void b_fsync(void);
extern void b_ftell(void);
extern void b_ftello(void);
extern void b_ftruncate(void);
extern void b_fwrite(void);
extern void b_getaddrinfo(void);
extern void b_getauxval(void);
extern void b_getcwd(void);
extern void b_getegid(void);
extern void b_geteuid(void);
extern void b_getgid(void);
extern void b_gethostbyname(void);
extern void b_gethostname(void);
extern void b_getpeername(void);
extern void b_getpid(void);
extern void b_getpriority(void);
extern void b_getpwuid_r(void);
extern void b_getrusage(void);
extern void b_getservbyname(void);
extern void b_getsockname(void);
extern void b_getsockopt(void);
extern void b_gettid(void);
extern void b_gettimeofday(void);
extern void b_getuid(void);
extern void b_glCopyImageSubDataEXT(void);
extern void b_glMapBufferOES(void);
extern void b_gmtime(void);
extern void b_gmtime_r(void);
extern void b_if_nametoindex(void);
extern void b_inet_ntop(void);
extern void b_inet_pton(void);
extern void b_ioctl(void);
extern void b_iswalpha_l(void);
extern void b_iswblank_l(void);
extern void b_iswcntrl_l(void);
extern void b_iswdigit_l(void);
extern void b_iswlower_l(void);
extern void b_iswprint_l(void);
extern void b_iswpunct_l(void);
extern void b_iswspace_l(void);
extern void b_iswupper_l(void);
extern void b_iswxdigit_l(void);
extern void b_kill(void);
extern void b_listen(void);
extern void b_localeconv(void);
extern void b_localtime(void);
extern void b_localtime_r(void);
extern void b_lseek(void);
extern void b_lstat(void);
extern void b_mallinfo(void);
extern void b_memfd_create(void);
extern void b_mkdir(void);
extern void b_mktime(void);
extern void b_mmap(void);
extern void b_mremap(void);
extern void b_munmap(void);
extern void b_nanosleep(void);
extern void b_newlocale(void);
extern void b_open(void);
extern void b_opendir(void);
extern void b_openlog(void);
extern void b_pipe(void);
extern void b_poll(void);
extern void b_posix_memalign(void);
extern void b_malloc(void);
extern void b_memalign(void);
extern void b_realloc(void);
extern void b_printf(void);
extern void b_pthread_attr_init(void);
extern void b_pthread_attr_setdetachstate(void);
extern void b_pthread_cond_broadcast(void);
extern void b_pthread_cond_destroy(void);
extern void b_pthread_cond_init(void);
extern void b_pthread_cond_signal(void);
extern void b_pthread_cond_timedwait(void);
extern void b_pthread_cond_wait(void);
extern void b_pthread_create(void);
extern void b_pthread_detach(void);
extern void b_pthread_getspecific(void);
extern void b_pthread_join(void);
extern void b_pthread_key_create(void);
extern void b_pthread_key_delete(void);
extern void b_pthread_mutex_destroy(void);
extern void b_pthread_mutex_init(void);
extern void b_pthread_mutex_lock(void);
extern void b_pthread_mutex_trylock(void);
extern void b_pthread_mutex_unlock(void);
extern void b_pthread_mutexattr_destroy(void);
extern void b_pthread_mutexattr_init(void);
extern void b_pthread_mutexattr_settype(void);
extern void b_pthread_once(void);
extern void b_pthread_rwlock_rdlock(void);
extern void b_pthread_rwlock_unlock(void);
extern void b_pthread_rwlock_wrlock(void);
extern void b_pthread_self(void);
extern void b_pthread_setspecific(void);
extern void b_read(void);
extern void b_readdir(void);
extern void b_readlink(void);
extern void b_recv(void);
extern void b_recvfrom(void);
extern void b_remove(void);
extern void b_rmdir(void);
extern void b_sched_yield(void);
extern void b_select(void);
extern void b_send(void);
extern void b_sendto(void);
extern void b_setlocale(void);
extern void b_setpriority(void);
extern void b_setsockopt(void);
extern void b_setvbuf(void);
extern void b_shutdown(void);
extern void b_sigaction(void);
extern void b_sigaltstack(void);
extern void b_signal(void);
extern void b_sincos(void);
extern void b_sincosf(void);
extern void b_slCreateEngine(void);
extern void b_sleep(void);
extern void b_socket(void);
extern void b_socketpair(void);
extern void b_stat(void);
extern void b_strcoll_l(void);
extern void b_strerror(void);
extern void b_strerror_r(void);
extern void b_strftime(void);
extern void b_strftime_l(void);
extern void b_strtold_l(void);
extern void b_strtoll_l(void);
extern void b_strtoull_l(void);
extern void b_strxfrm_l(void);
extern void b_syscall(void);
extern void b_sysconf(void);
extern void b_sysinfo(void);
extern void b_syslog(void);
extern void b_tcgetattr(void);
extern void b_tcsetattr(void);
extern void b_timegm(void);
extern void b_towlower_l(void);
extern void b_towupper_l(void);
extern void b_unlink(void);
extern void b_uselocale(void);
extern void b_usleep(void);
extern void b_utimes(void);
extern void b_vfprintf(void);
extern void b_waitpid(void);
extern void b_wcscoll_l(void);
extern void b_wcsxfrm_l(void);
extern void b_write(void);

typedef struct {
    const char* name;
    void* addr;
} Import;

static const Import g_imports[] = {
    {"AAssetManager_fromJava", (void*)&b_AAssetManager_fromJava},
    {"AConfiguration_delete", (void*)&b_AConfiguration_delete},
    {"AConfiguration_fromAssetManager", (void*)&b_AConfiguration_fromAssetManager},
    {"AConfiguration_getCountry", (void*)&b_AConfiguration_getCountry},
    {"AConfiguration_getLanguage", (void*)&b_AConfiguration_getLanguage},
    {"AConfiguration_new", (void*)&b_AConfiguration_new},
    {"ALooper_acquire", (void*)&b_ALooper_acquire},
    {"ALooper_addFd", (void*)&b_ALooper_addFd},
    {"ALooper_forThread", (void*)&b_ALooper_forThread},
    {"ALooper_pollOnce", (void*)&b_ALooper_pollOnce},
    {"ALooper_prepare", (void*)&b_ALooper_prepare},
    {"ALooper_release", (void*)&b_ALooper_release},
    {"ALooper_removeFd", (void*)&b_ALooper_removeFd},
    {"ANativeWindow_acquire", (void*)&b_ANativeWindow_acquire},
    {"ANativeWindow_fromSurface", (void*)&b_ANativeWindow_fromSurface},
    {"ANativeWindow_getHeight", (void*)&b_ANativeWindow_getHeight},
    {"ANativeWindow_getWidth", (void*)&b_ANativeWindow_getWidth},
    {"ANativeWindow_release", (void*)&b_ANativeWindow_release},
    {"SL_IID_BUFFERQUEUE", (void*)&b_SL_IID_BUFFERQUEUE},
    {"SL_IID_ENGINE", (void*)&b_SL_IID_ENGINE},
    {"SL_IID_PLAY", (void*)&b_SL_IID_PLAY},
    {"SL_IID_VOLUME", (void*)&b_SL_IID_VOLUME},
    {"__FD_SET_chk", (void*)&b___FD_SET_chk},
    {"__android_log_assert", (void*)&b___android_log_assert},
    {"__android_log_print", (void*)&b___android_log_print},
    {"__ctype_get_mb_cur_max", (void*)&b___ctype_get_mb_cur_max},
    {"__cxa_atexit", (void*)&__cxa_atexit},
    {"__cxa_finalize", (void*)&__cxa_finalize},
    {"__cxa_thread_atexit_impl", (void*)&b___cxa_thread_atexit_impl},
    {"__errno", (void*)&b___errno},
    {"__memcpy_chk", (void*)&b___memcpy_chk},
    {"__memmove_chk", (void*)&b___memmove_chk},
    {"__memset_chk", (void*)&b___memset_chk},
    {"__read_chk", (void*)&b___read_chk},
    {"__sF", (void*)&b___sF},
    {"__stack_chk_fail", (void*)&b___stack_chk_fail},
    {"__strlen_chk", (void*)&b___strlen_chk},
    {"__strncpy_chk2", (void*)&b___strncpy_chk2},
    {"__system_property_get", (void*)&b___system_property_get},
    {"__vsnprintf_chk", (void*)&b___vsnprintf_chk},
    {"abort", (void*)&b_abort},
    {"accept", (void*)&b_accept},
    {"access", (void*)&b_access},
    {"acosf", (void*)&acosf},
    {"adler32", (void*)&adler32},
    {"android_set_abort_message", (void*)&b_android_set_abort_message},
    {"asinf", (void*)&asinf},
    {"atan2", (void*)&atan2},
    {"atan2f", (void*)&atan2f},
    {"atof", (void*)&atof},
    {"atoi", (void*)&atoi},
    {"atoll", (void*)&atoll},
    {"basename", (void*)&b_basename},
    {"bind", (void*)&b_bind},
    {"btowc", (void*)&btowc},
    {"calloc", (void*)&calloc},
    {"cbrt", (void*)&cbrt},
    {"chmod", (void*)&b_chmod},
    {"clock", (void*)&b_clock},
    {"clock_gettime", (void*)&b_clock_gettime},
    {"close", (void*)&b_close},
    {"closedir", (void*)&b_closedir},
    {"closelog", (void*)&b_closelog},
    {"compress", (void*)&compress},
    {"compressBound", (void*)&compressBound},
    {"connect", (void*)&b_connect},
    {"cos", (void*)&cos},
    {"cosf", (void*)&cosf},
    {"crc32", (void*)&crc32},
    {"deflate", (void*)&deflate},
    {"deflateEnd", (void*)&deflateEnd},
    {"deflateInit2_", (void*)&deflateInit2_},
    {"deflateReset", (void*)&deflateReset},
    {"dl_iterate_phdr", (void*)&b_dl_iterate_phdr},
    {"dladdr", (void*)&b_dladdr},
    {"dlclose", (void*)&b_dlclose},
    {"dlerror", (void*)&b_dlerror},
    {"dlopen", (void*)&b_dlopen},
    {"dlsym", (void*)&b_dlsym},
    {"dup2", (void*)&b_dup2},
    {"eglChooseConfig", (void*)&b_eglChooseConfig},
    {"eglCreateContext", (void*)&b_eglCreateContext},
    {"eglCreatePbufferSurface", (void*)&eglCreatePbufferSurface},
    {"eglCreateWindowSurface", (void*)&b_eglCreateWindowSurface},
    {"eglDestroyContext", (void*)&eglDestroyContext},
    {"eglDestroySurface", (void*)&eglDestroySurface},
    {"eglGetConfigs", (void*)&eglGetConfigs},
    {"eglGetDisplay", (void*)&eglGetDisplay},
    {"eglGetError", (void*)&eglGetError},
    {"eglGetProcAddress", (void*)&eglGetProcAddress},
    {"eglInitialize", (void*)&b_eglInitialize},
    {"eglMakeCurrent", (void*)&b_eglMakeCurrent},
    {"eglQueryString", (void*)&eglQueryString},
    {"eglQuerySurface", (void*)&eglQuerySurface},
    {"eglSwapBuffers", (void*)&b_eglSwapBuffers},
    {"eglSwapInterval", (void*)&eglSwapInterval},
    {"eglTerminate", (void*)&b_eglTerminate},
    {"execl", (void*)&b_execl},
    {"execvp", (void*)&b_execvp},
    {"exit", (void*)&b_exit},
    {"exp2", (void*)&exp2},
    {"exp2f", (void*)&exp2f},
    {"expf", (void*)&expf},
    {"fchmod", (void*)&b_fchmod},
    {"fchown", (void*)&b_fchown},
    {"fclose", (void*)&b_fclose},
    {"fcntl", (void*)&b_fcntl},
    {"fdopen", (void*)&b_fdopen},
    {"feof", (void*)&b_feof},
    {"ferror", (void*)&b_ferror},
    {"fflush", (void*)&b_fflush},
    {"fgetc", (void*)&b_fgetc},
    {"fgets", (void*)&b_fgets},
    {"fileno", (void*)&b_fileno},
    {"fmodf", (void*)&fmodf},
    {"fopen", (void*)&b_fopen},
    {"fork", (void*)&b_fork},
    {"fprintf", (void*)&b_fprintf},
    {"fputc", (void*)&b_fputc},
    {"fputs", (void*)&b_fputs},
    {"fread", (void*)&b_fread},
    {"free", (void*)&free},
    {"freeaddrinfo", (void*)&b_freeaddrinfo},
    {"freelocale", (void*)&b_freelocale},
    {"fseek", (void*)&b_fseek},
    {"fseeko", (void*)&b_fseeko},
    {"fstat", (void*)&b_fstat},
    {"fsync", (void*)&b_fsync},
    {"ftell", (void*)&b_ftell},
    {"ftello", (void*)&b_ftello},
    {"ftruncate", (void*)&b_ftruncate},
    {"fwrite", (void*)&b_fwrite},
    {"getaddrinfo", (void*)&b_getaddrinfo},
    {"getauxval", (void*)&b_getauxval},
    {"getcwd", (void*)&b_getcwd},
    {"getegid", (void*)&b_getegid},
    {"getenv", (void*)&getenv},
    {"geteuid", (void*)&b_geteuid},
    {"getgid", (void*)&b_getgid},
    {"gethostbyname", (void*)&b_gethostbyname},
    {"gethostname", (void*)&b_gethostname},
    {"getpeername", (void*)&b_getpeername},
    {"getpid", (void*)&b_getpid},
    {"getpriority", (void*)&b_getpriority},
    {"getpwuid_r", (void*)&b_getpwuid_r},
    {"getrusage", (void*)&b_getrusage},
    {"getservbyname", (void*)&b_getservbyname},
    {"getsockname", (void*)&b_getsockname},
    {"getsockopt", (void*)&b_getsockopt},
    {"gettid", (void*)&b_gettid},
    {"gettimeofday", (void*)&b_gettimeofday},
    {"getuid", (void*)&b_getuid},
    {"glActiveTexture", (void*)&glActiveTexture},
    {"glAttachShader", (void*)&glAttachShader},
    {"glBeginQuery", (void*)&glBeginQuery},
    {"glBindAttribLocation", (void*)&glBindAttribLocation},
    {"glBindBuffer", (void*)&glBindBuffer},
    {"glBindBufferBase", (void*)&glBindBufferBase},
    {"glBindFramebuffer", (void*)&glBindFramebuffer},
    {"glBindImageTexture", (void*)&glBindImageTexture},
    {"glBindRenderbuffer", (void*)&glBindRenderbuffer},
    {"glBindTexture", (void*)&glBindTexture},
    {"glBindVertexArray", (void*)&glBindVertexArray},
    {"glBlendEquationSeparate", (void*)&glBlendEquationSeparate},
    {"glBlendFuncSeparate", (void*)&glBlendFuncSeparate},
    {"glBlitFramebuffer", (void*)&glBlitFramebuffer},
    {"glBufferData", (void*)&glBufferData},
    {"glBufferSubData", (void*)&glBufferSubData},
    {"glCheckFramebufferStatus", (void*)&glCheckFramebufferStatus},
    {"glClear", (void*)&glClear},
    {"glClearBufferfv", (void*)&glClearBufferfv},
    {"glClearColor", (void*)&glClearColor},
    {"glClearDepthf", (void*)&glClearDepthf},
    {"glClearStencil", (void*)&glClearStencil},
    {"glColorMask", (void*)&glColorMask},
    {"glCompileShader", (void*)&b_glCompileShader},
    {"glCompressedTexImage2D", (void*)&glCompressedTexImage2D},
    {"glCompressedTexImage3D", (void*)&glCompressedTexImage3D},
    {"glCompressedTexSubImage2D", (void*)&glCompressedTexSubImage2D},
    {"glCompressedTexSubImage3D", (void*)&glCompressedTexSubImage3D},
    {"glCopyImageSubDataEXT", (void*)&b_glCopyImageSubDataEXT},
    {"glCreateProgram", (void*)&glCreateProgram},
    {"glCreateShader", (void*)&glCreateShader},
    {"glCullFace", (void*)&glCullFace},
    {"glDeleteBuffers", (void*)&glDeleteBuffers},
    {"glDeleteFramebuffers", (void*)&glDeleteFramebuffers},
    {"glDeleteProgram", (void*)&glDeleteProgram},
    {"glDeleteQueries", (void*)&glDeleteQueries},
    {"glDeleteRenderbuffers", (void*)&glDeleteRenderbuffers},
    {"glDeleteShader", (void*)&glDeleteShader},
    {"glDeleteSync", (void*)&glDeleteSync},
    {"glDeleteTextures", (void*)&glDeleteTextures},
    {"glDeleteVertexArrays", (void*)&glDeleteVertexArrays},
    {"glDepthFunc", (void*)&glDepthFunc},
    {"glDepthMask", (void*)&glDepthMask},
    {"glDepthRangef", (void*)&glDepthRangef},
    {"glDisable", (void*)&glDisable},
    {"glDisableVertexAttribArray", (void*)&glDisableVertexAttribArray},
    {"glDispatchCompute", (void*)&glDispatchCompute},
    {"glDrawArrays", (void*)&glDrawArrays},
    {"glDrawBuffers", (void*)&glDrawBuffers},
    {"glDrawElements", (void*)&glDrawElements},
    {"glEnable", (void*)&glEnable},
    {"glEnableVertexAttribArray", (void*)&glEnableVertexAttribArray},
    {"glEndQuery", (void*)&glEndQuery},
    {"glFenceSync", (void*)&glFenceSync},
    {"glFinish", (void*)&glFinish},
    {"glFlush", (void*)&glFlush},
    {"glFlushMappedBufferRange", (void*)&glFlushMappedBufferRange},
    {"glFramebufferRenderbuffer", (void*)&glFramebufferRenderbuffer},
    {"glFramebufferTexture2D", (void*)&glFramebufferTexture2D},
    {"glFramebufferTextureLayer", (void*)&glFramebufferTextureLayer},
    {"glGenBuffers", (void*)&glGenBuffers},
    {"glGenFramebuffers", (void*)&glGenFramebuffers},
    {"glGenQueries", (void*)&glGenQueries},
    {"glGenRenderbuffers", (void*)&glGenRenderbuffers},
    {"glGenTextures", (void*)&glGenTextures},
    {"glGenVertexArrays", (void*)&glGenVertexArrays},
    {"glGenerateMipmap", (void*)&glGenerateMipmap},
    {"glGetActiveUniformBlockiv", (void*)&glGetActiveUniformBlockiv},
    {"glGetBufferParameteriv", (void*)&glGetBufferParameteriv},
    {"glGetError", (void*)&glGetError},
    {"glGetFloatv", (void*)&glGetFloatv},
    {"glGetFramebufferAttachmentParameteriv", (void*)&glGetFramebufferAttachmentParameteriv},
    {"glGetIntegeri_v", (void*)&glGetIntegeri_v},
    {"glGetIntegerv", (void*)&glGetIntegerv},
    {"glGetProgramInfoLog", (void*)&glGetProgramInfoLog},
    {"glGetProgramResourceIndex", (void*)&glGetProgramResourceIndex},
    {"glGetProgramiv", (void*)&glGetProgramiv},
    {"glGetQueryObjectuiv", (void*)&glGetQueryObjectuiv},
    {"glGetRenderbufferParameteriv", (void*)&glGetRenderbufferParameteriv},
    {"glGetShaderInfoLog", (void*)&glGetShaderInfoLog},
    {"glGetShaderiv", (void*)&glGetShaderiv},
    {"glGetString", (void*)&glGetString},
    {"glGetSynciv", (void*)&glGetSynciv},
    {"glGetUniformBlockIndex", (void*)&glGetUniformBlockIndex},
    {"glGetUniformLocation", (void*)&glGetUniformLocation},
    {"glHint", (void*)&glHint},
    {"glInvalidateFramebuffer", (void*)&glInvalidateFramebuffer},
    {"glIsBuffer", (void*)&glIsBuffer},
    {"glIsFramebuffer", (void*)&glIsFramebuffer},
    {"glIsProgram", (void*)&glIsProgram},
    {"glIsRenderbuffer", (void*)&glIsRenderbuffer},
    {"glIsShader", (void*)&glIsShader},
    {"glIsSync", (void*)&glIsSync},
    {"glIsTexture", (void*)&glIsTexture},
    {"glIsVertexArray", (void*)&glIsVertexArray},
    {"glLineWidth", (void*)&glLineWidth},
    {"glLinkProgram", (void*)&b_glLinkProgram},
    {"glMapBufferOES", (void*)&b_glMapBufferOES},
    {"glMapBufferRange", (void*)&glMapBufferRange},
    {"glMemoryBarrier", (void*)&glMemoryBarrier},
    {"glPixelStorei", (void*)&glPixelStorei},
    {"glPolygonOffset", (void*)&glPolygonOffset},
    {"glProgramBinary", (void*)&b_glProgramBinary},
    {"glProgramParameteri", (void*)&glProgramParameteri},
    {"glReadBuffer", (void*)&glReadBuffer},
    {"glReadPixels", (void*)&glReadPixels},
    {"glRenderbufferStorage", (void*)&glRenderbufferStorage},
    {"glRenderbufferStorageMultisample", (void*)&glRenderbufferStorageMultisample},
    {"glScissor", (void*)&glScissor},
    {"glShaderSource", (void*)&b_glShaderSource},
    {"glStencilFuncSeparate", (void*)&glStencilFuncSeparate},
    {"glStencilMask", (void*)&glStencilMask},
    {"glStencilOpSeparate", (void*)&glStencilOpSeparate},
    {"glTexImage2D", (void*)&glTexImage2D},
    {"glTexImage3D", (void*)&glTexImage3D},
    {"glTexParameterf", (void*)&glTexParameterf},
    {"glTexParameteri", (void*)&glTexParameteri},
    {"glTexStorage2D", (void*)&glTexStorage2D},
    {"glTexStorage2DMultisample", (void*)&glTexStorage2DMultisample},
    {"glTexSubImage2D", (void*)&glTexSubImage2D},
    {"glTexSubImage3D", (void*)&glTexSubImage3D},
    {"glUniform1f", (void*)&glUniform1f},
    {"glUniform1i", (void*)&glUniform1i},
    {"glUniform2f", (void*)&glUniform2f},
    {"glUniform2fv", (void*)&glUniform2fv},
    {"glUniform2uiv", (void*)&glUniform2uiv},
    {"glUniform3fv", (void*)&glUniform3fv},
    {"glUniform4f", (void*)&glUniform4f},
    {"glUniform4fv", (void*)&glUniform4fv},
    {"glUniform4i", (void*)&glUniform4i},
    {"glUniform4uiv", (void*)&glUniform4uiv},
    {"glUniformBlockBinding", (void*)&glUniformBlockBinding},
    {"glUniformMatrix2fv", (void*)&glUniformMatrix2fv},
    {"glUniformMatrix4fv", (void*)&glUniformMatrix4fv},
    {"glUnmapBuffer", (void*)&glUnmapBuffer},
    {"glUseProgram", (void*)&glUseProgram},
    {"glVertexAttribPointer", (void*)&glVertexAttribPointer},
    {"glViewport", (void*)&glViewport},
    {"glWaitSync", (void*)&glWaitSync},
    {"gmtime", (void*)&b_gmtime},
    {"gmtime_r", (void*)&b_gmtime_r},
    {"hypot", (void*)&hypot},
    {"if_nametoindex", (void*)&b_if_nametoindex},
    {"inet_ntop", (void*)&b_inet_ntop},
    {"inet_pton", (void*)&b_inet_pton},
    {"inflate", (void*)&inflate},
    {"inflateEnd", (void*)&inflateEnd},
    {"inflateInit2_", (void*)&inflateInit2_},
    {"inflateInit_", (void*)&inflateInit_},
    {"inflateReset", (void*)&inflateReset},
    {"inflateReset2", (void*)&inflateReset2},
    {"ioctl", (void*)&b_ioctl},
    {"isalnum", (void*)&isalnum},
    {"isspace", (void*)&isspace},
    {"isupper", (void*)&isupper},
    {"iswalpha_l", (void*)&b_iswalpha_l},
    {"iswblank_l", (void*)&b_iswblank_l},
    {"iswcntrl_l", (void*)&b_iswcntrl_l},
    {"iswdigit_l", (void*)&b_iswdigit_l},
    {"iswlower_l", (void*)&b_iswlower_l},
    {"iswprint_l", (void*)&b_iswprint_l},
    {"iswpunct_l", (void*)&b_iswpunct_l},
    {"iswspace_l", (void*)&b_iswspace_l},
    {"iswupper_l", (void*)&b_iswupper_l},
    {"iswxdigit_l", (void*)&b_iswxdigit_l},
    {"isxdigit", (void*)&isxdigit},
    {"kill", (void*)&b_kill},
    {"ldexp", (void*)&ldexp},
    {"ldexpf", (void*)&ldexpf},
    {"listen", (void*)&b_listen},
    {"localeconv", (void*)&b_localeconv},
    {"localtime", (void*)&b_localtime},
    {"localtime_r", (void*)&b_localtime_r},
    {"log", (void*)&log},
    {"log2", (void*)&log2},
    {"logf", (void*)&logf},
    {"longjmp", (void*)&longjmp},
    {"lseek", (void*)&b_lseek},
    {"lseek64", (void*)&b_lseek},
    {"lstat", (void*)&b_lstat},
    {"mallinfo", (void*)&b_mallinfo},
    {"malloc", (void*)&b_malloc},
    {"malloc_usable_size", (void*)&malloc_usable_size},
    {"mbrlen", (void*)&mbrlen},
    {"mbrtowc", (void*)&mbrtowc},
    {"mbsnrtowcs", (void*)&mbsnrtowcs},
    {"mbsrtowcs", (void*)&mbsrtowcs},
    {"mbtowc", (void*)&mbtowc},
    {"memalign", (void*)&b_memalign},
    {"memchr", (void*)&memchr},
    {"memcmp", (void*)&memcmp},
    {"memcpy", (void*)&memcpy},
    {"memfd_create", (void*)&b_memfd_create},
    {"memmove", (void*)&memmove},
    {"memrchr", (void*)&memrchr},
    {"memset", (void*)&memset},
    {"mkdir", (void*)&b_mkdir},
    {"mktime", (void*)&b_mktime},
    {"mmap", (void*)&b_mmap},
    {"modf", (void*)&modf},
    {"mremap", (void*)&b_mremap},
    {"munmap", (void*)&b_munmap},
    {"nanosleep", (void*)&b_nanosleep},
    {"newlocale", (void*)&b_newlocale},
    {"nextafterf", (void*)&nextafterf},
    {"open", (void*)&b_open},
    {"opendir", (void*)&b_opendir},
    {"openlog", (void*)&b_openlog},
    {"pipe", (void*)&b_pipe},
    {"poll", (void*)&b_poll},
    {"posix_memalign", (void*)&b_posix_memalign},
    {"pow", (void*)&pow},
    {"powf", (void*)&powf},
    {"printf", (void*)&b_printf},
    {"pthread_attr_init", (void*)&b_pthread_attr_init},
    {"pthread_attr_setdetachstate", (void*)&b_pthread_attr_setdetachstate},
    {"pthread_cond_broadcast", (void*)&b_pthread_cond_broadcast},
    {"pthread_cond_destroy", (void*)&b_pthread_cond_destroy},
    {"pthread_cond_init", (void*)&b_pthread_cond_init},
    {"pthread_cond_signal", (void*)&b_pthread_cond_signal},
    {"pthread_cond_timedwait", (void*)&b_pthread_cond_timedwait},
    {"pthread_cond_wait", (void*)&b_pthread_cond_wait},
    {"pthread_create", (void*)&b_pthread_create},
    {"pthread_detach", (void*)&b_pthread_detach},
    {"pthread_getspecific", (void*)&b_pthread_getspecific},
    {"pthread_join", (void*)&b_pthread_join},
    {"pthread_key_create", (void*)&b_pthread_key_create},
    {"pthread_key_delete", (void*)&b_pthread_key_delete},
    {"pthread_mutex_destroy", (void*)&b_pthread_mutex_destroy},
    {"pthread_mutex_init", (void*)&b_pthread_mutex_init},
    {"pthread_mutex_lock", (void*)&b_pthread_mutex_lock},
    {"pthread_mutex_trylock", (void*)&b_pthread_mutex_trylock},
    {"pthread_mutex_unlock", (void*)&b_pthread_mutex_unlock},
    {"pthread_mutexattr_destroy", (void*)&b_pthread_mutexattr_destroy},
    {"pthread_mutexattr_init", (void*)&b_pthread_mutexattr_init},
    {"pthread_mutexattr_settype", (void*)&b_pthread_mutexattr_settype},
    {"pthread_once", (void*)&b_pthread_once},
    {"pthread_rwlock_rdlock", (void*)&b_pthread_rwlock_rdlock},
    {"pthread_rwlock_unlock", (void*)&b_pthread_rwlock_unlock},
    {"pthread_rwlock_wrlock", (void*)&b_pthread_rwlock_wrlock},
    {"pthread_self", (void*)&b_pthread_self},
    {"pthread_setspecific", (void*)&b_pthread_setspecific},
    {"qsort", (void*)&qsort},
    {"rand", (void*)&rand},
    {"read", (void*)&b_read},
    {"readdir", (void*)&b_readdir},
    {"readlink", (void*)&b_readlink},
    {"realloc", (void*)&b_realloc},
    {"recv", (void*)&b_recv},
    {"recvfrom", (void*)&b_recvfrom},
    {"remove", (void*)&b_remove},
    {"rmdir", (void*)&b_rmdir},
    {"sched_yield", (void*)&b_sched_yield},
    {"select", (void*)&b_select},
    {"send", (void*)&b_send},
    {"sendto", (void*)&b_sendto},
    {"setjmp", (void*)&setjmp},
    {"setlocale", (void*)&b_setlocale},
    {"setpriority", (void*)&b_setpriority},
    {"setsockopt", (void*)&b_setsockopt},
    {"setvbuf", (void*)&b_setvbuf},
    {"shutdown", (void*)&b_shutdown},
    {"sigaction", (void*)&b_sigaction},
    {"sigaltstack", (void*)&b_sigaltstack},
    {"signal", (void*)&b_signal},
    {"sin", (void*)&sin},
    {"sincos", (void*)&b_sincos},
    {"sincosf", (void*)&b_sincosf},
    {"sinf", (void*)&sinf},
    {"slCreateEngine", (void*)&b_slCreateEngine},
    {"sleep", (void*)&b_sleep},
    {"snprintf", (void*)&snprintf},
    {"socket", (void*)&b_socket},
    {"socketpair", (void*)&b_socketpair},
    {"sprintf", (void*)&sprintf},
    {"srand", (void*)&srand},
    {"sscanf", (void*)&sscanf},
    {"stat", (void*)&b_stat},
    {"strcat", (void*)&strcat},
    {"strchr", (void*)&strchr},
    {"strcmp", (void*)&strcmp},
    {"strcoll_l", (void*)&b_strcoll_l},
    {"strcpy", (void*)&strcpy},
    {"strcspn", (void*)&strcspn},
    {"strdup", (void*)&strdup},
    {"strerror", (void*)&b_strerror},
    {"strerror_r", (void*)&b_strerror_r},
    {"strftime", (void*)&b_strftime},
    {"strftime_l", (void*)&b_strftime_l},
    {"strlen", (void*)&strlen},
    {"strncasecmp", (void*)&strncasecmp},
    {"strncmp", (void*)&strncmp},
    {"strncpy", (void*)&strncpy},
    {"strpbrk", (void*)&strpbrk},
    {"strrchr", (void*)&strrchr},
    {"strstr", (void*)&strstr},
    {"strtod", (void*)&strtod},
    {"strtof", (void*)&strtof},
    {"strtok_r", (void*)&strtok_r},
    {"strtol", (void*)&strtol},
    {"strtold", (void*)&b_strtold},
    {"strtold_l", (void*)&b_strtold_l},
    {"strtoll", (void*)&strtoll},
    {"strtoll_l", (void*)&b_strtoll_l},
    {"strtoul", (void*)&strtoul},
    {"strtoull", (void*)&strtoull},
    {"strtoull_l", (void*)&b_strtoull_l},
    {"strxfrm_l", (void*)&b_strxfrm_l},
    {"swprintf", (void*)&swprintf},
    {"syscall", (void*)&b_syscall},
    {"sysconf", (void*)&b_sysconf},
    {"sysinfo", (void*)&b_sysinfo},
    {"syslog", (void*)&b_syslog},
    {"tan", (void*)&tan},
    {"tanf", (void*)&tanf},
    {"tcgetattr", (void*)&b_tcgetattr},
    {"tcsetattr", (void*)&b_tcsetattr},
    {"time", (void*)&time},
    {"timegm", (void*)&b_timegm},
    {"tolower", (void*)&tolower},
    {"towlower_l", (void*)&b_towlower_l},
    {"towupper_l", (void*)&b_towupper_l},
    {"uncompress", (void*)&uncompress},
    {"unlink", (void*)&b_unlink},
    {"uselocale", (void*)&b_uselocale},
    {"usleep", (void*)&b_usleep},
    {"utimes", (void*)&b_utimes},
    {"vasprintf", (void*)&vasprintf},
    {"vfprintf", (void*)&b_vfprintf},
    {"vsnprintf", (void*)&vsnprintf},
    {"vsscanf", (void*)&vsscanf},
    {"waitpid", (void*)&b_waitpid},
    {"wcrtomb", (void*)&wcrtomb},
    {"wcscoll_l", (void*)&b_wcscoll_l},
    {"wcslen", (void*)&wcslen},
    {"wcsnrtombs", (void*)&wcsnrtombs},
    {"wcstod", (void*)&wcstod},
    {"wcstof", (void*)&wcstof},
    {"wcstol", (void*)&wcstol},
    {"wcstold", (void*)&b_wcstold},
    {"wcstoll", (void*)&wcstoll},
    {"wcstoul", (void*)&wcstoul},
    {"wcstoull", (void*)&wcstoull},
    {"wcsxfrm_l", (void*)&b_wcsxfrm_l},
    {"wctob", (void*)&wctob},
    {"wmemchr", (void*)&wmemchr},
    {"wmemcmp", (void*)&wmemcmp},
    {"write", (void*)&b_write},
    {"zlibVersion", (void*)&zlibVersion},
};

void* imports_lookup(const char* name) {
    for (size_t i = 0; i < sizeof(g_imports) / sizeof(g_imports[0]); i++)
        if (strcmp(g_imports[i].name, name) == 0)
            return g_imports[i].addr;
    return NULL;
}

void* imports_resolve(const char* name, bool weak) {
    void* p = imports_lookup(name);
    if (!p && !weak)
        LOGE("import %s has no binding", name);
    return p;
}
