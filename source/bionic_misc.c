/* SPDX-License-Identifier: MIT
 * osrsnx: the rest of bionic: system queries, process and signal calls that
 * Horizon has no counterpart for, locales, dl*, and the fortify checks.
 */
#include <errno.h>
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <ctype.h>
#include <switch.h>
#include <EGL/egl.h>

#include "osrsnx.h"
#include "shim.h"

/* ------------------------------------------------------------------ */
/* System information                                                  */
/* ------------------------------------------------------------------ */

int cpu_core_count(void) {
    static int cached;
    if (!cached) {
        u64 mask = 0;
        if (R_SUCCEEDED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) && mask)
            cached = __builtin_popcountll(mask);
        else
            cached = 3;
    }
    return cached;
}

long b_sysconf(int name) {
    u64 total = 0, used = 0;
    switch (name) {
    case B_SC_CLK_TCK:
        return 100;
    case B_SC_OPEN_MAX:
        return FD_INTERNAL_BASE;
    case B_SC_PAGESIZE:
    case B_SC_PAGE_SIZE:
        return 4096;
    case B_SC_NPROCESSORS_CONF:
    case B_SC_NPROCESSORS_ONLN:
        return cpu_core_count();
    case B_SC_PHYS_PAGES:
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        return (long)(total / 4096);
    case B_SC_AVPHYS_PAGES:
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        return (long)((total - used) / 4096);
    case B_SC_LEVEL1_DCACHE_LINESIZE:
        return 64;
    default:
        LOGW("sysconf(0x%x): unknown (EINVAL)", name);
        errno = EINVAL;
        return -1;
    }
}

/* Linux arm64 HWCAP bits for the Cortex-A78C, without those (CPUID) that
 * would make the engine read ID registers, which Horizon does not emulate. */
#define HWCAP_FP       (1UL << 0)
#define HWCAP_ASIMD    (1UL << 1)
#define HWCAP_AES      (1UL << 3)
#define HWCAP_PMULL    (1UL << 4)
#define HWCAP_SHA1     (1UL << 5)
#define HWCAP_SHA2     (1UL << 6)
#define HWCAP_CRC32    (1UL << 7)
#define HWCAP_ATOMICS  (1UL << 8)
#define HWCAP_FPHP     (1UL << 9)
#define HWCAP_ASIMDHP  (1UL << 10)
#define HWCAP_ASIMDRDM (1UL << 12)
#define HWCAP_LRCPC    (1UL << 15)
#define HWCAP_DCPOP    (1UL << 16)
#define HWCAP_ASIMDDP  (1UL << 20)

unsigned long b_getauxval(unsigned long type) {
    switch (type) {
    case B_AT_HWCAP:
        return HWCAP_FP | HWCAP_ASIMD | HWCAP_AES | HWCAP_PMULL | HWCAP_SHA1 | HWCAP_SHA2 | HWCAP_CRC32 |
               HWCAP_ATOMICS | HWCAP_FPHP | HWCAP_ASIMDHP | HWCAP_ASIMDRDM | HWCAP_LRCPC | HWCAP_DCPOP |
               HWCAP_ASIMDDP;
    case B_AT_HWCAP2:
        return 0;
    case B_AT_PAGESZ:
        return 4096;
    default:
        errno = ENOENT;
        return 0;
    }
}

int b_sysinfo(struct b_sysinfo* si) {
    memset(si, 0, sizeof(*si));
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    si->uptime = (long)(now_ns() / 1000000000ULL);
    si->totalram = total;
    si->freeram = total - used;
    si->procs = 1;
    si->mem_unit = 1;
    return 0;
}

/* ---- system properties ---- */

static const struct {
    const char* name;
    const char* value;
} g_props[] = {
    {"ro.build.version.sdk", "34"},
    {"ro.build.version.release", "14"},
    {"ro.build.version.codename", "REL"},
    {"ro.build.id", "OSRSNX"},
    {"ro.build.type", "user"},
    {"ro.build.tags", "release-keys"},
    {"ro.product.model", "Nintendo Switch 2"},
    {"ro.product.manufacturer", "Nintendo"},
    {"ro.product.brand", "Nintendo"},
    {"ro.product.name", "osrsnx"},
    {"ro.product.device", "osrsnx"},
    {"ro.product.board", "t239"},
    {"ro.hardware", "t239"},
    {"ro.product.cpu.abi", "arm64-v8a"},
    {"ro.product.cpu.abilist", "arm64-v8a"},
    {"ro.product.cpu.abilist64", "arm64-v8a"},
    {"ro.debuggable", "0"},
    {"ro.secure", "1"},
    {"ro.kernel.qemu", ""},
    {"ro.boot.qemu", ""},
};

int b___system_property_get(const char* name, char* value) {
    for (size_t i = 0; i < sizeof(g_props) / sizeof(g_props[0]); i++) {
        if (strcmp(g_props[i].name, name) == 0) {
            strcpy(value, g_props[i].value);   // PROP_VALUE_MAX (92) holds them all
            return (int)strlen(value);
        }
    }
    LOGI("__system_property_get(%s): not set", name);
    value[0] = 0;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Processes, users and signals                                        */
/* ------------------------------------------------------------------ */

int b_getpid(void) {
    u64 pid = 0;
    svcGetProcessId(&pid, CUR_PROCESS_HANDLE);
    return (int)pid;
}

int b_gettid(void) {
    return (int)(threadGetCurHandle() & 0x7fffffff);
}

uint32_t b_getuid(void) { return 10000; }
uint32_t b_geteuid(void) { return 10000; }
uint32_t b_getgid(void) { return 10000; }
uint32_t b_getegid(void) { return 10000; }

int b_getpwuid_r(uint32_t uid, struct b_passwd* pw, char* buf, size_t buflen, struct b_passwd** result) {
    static const char name[] = "u0_a0", dir[] = "/", shell[] = "/system/bin/sh";
    if (buflen < sizeof(name) + sizeof(dir) + sizeof(shell)) {
        *result = NULL;
        return 34; // ERANGE
    }
    char* p = buf;
    memcpy(p, name, sizeof(name)); pw->pw_name = p; p += sizeof(name);
    memcpy(p, dir, sizeof(dir)); pw->pw_dir = p; p += sizeof(dir);
    memcpy(p, shell, sizeof(shell)); pw->pw_shell = p;
    pw->pw_passwd = NULL;
    pw->pw_gecos = NULL;
    pw->pw_uid = uid;
    pw->pw_gid = uid;
    *result = pw;
    return 0;
}

int b_getpriority(int which, int who) {
    (void)which;
    (void)who;
    errno = 0;
    return 0;
}

int b_setpriority(int which, int who, int prio) {
    // Thread priorities on Horizon are fixed when a thread is created.
    LOG_ONCE("setpriority(%d, %d, %d): thread priorities stay as created", which, who, prio);
    return 0;
}

long b_syscall(long number, ...) {
    switch (number) {
    case B_SYS_gettid:
        return b_gettid();
    case B_SYS_sched_setaffinity:
        LOG_ONCE("sched_setaffinity: threads keep the process's default core");
        return 0;
    case B_SYS_rt_sigprocmask:
        return 0;
    default:
        LOGW("syscall(%ld): not supported (ENOSYS)", number);
        errno = 38; // ENOSYS
        return -1;
    }
}

int b_fork(void) {
    LOGW("fork(): Horizon has no processes to fork (ENOSYS)");
    errno = 38;
    return -1;
}

int b_execl(const char* path, const char* arg, ...) {
    LOGW("execl(%s): not supported (ENOSYS)", path);
    (void)arg;
    errno = 38;
    return -1;
}

int b_execvp(const char* file, char* const argv[]) {
    LOGW("execvp(%s): not supported (ENOSYS)", file);
    (void)argv;
    errno = 38;
    return -1;
}

int b_waitpid(int pid, int* status, int options) {
    (void)pid;
    (void)status;
    (void)options;
    errno = 10; // ECHILD
    return -1;
}

int b_kill(int pid, int sig) {
    if (pid == b_getpid() || pid == 0) {
        LOGI("kill(self, %d): the engine ends itself", sig);
        log_flush();
        exit(128 + sig);
    }
    errno = 3; // ESRCH
    return -1;
}

/* Signals are never delivered on Horizon; the handlers are kept so that
 * sigaction can report the previous one, as the engine's crash handler
 * expects. */
#define B_NSIG 65
struct b_sigaction {
    void* handler;           // sa_handler or sa_sigaction
    unsigned long sa_mask;
    int sa_flags;
    void (*sa_restorer)(void);
};
static struct b_sigaction g_sigactions[B_NSIG];

int b_sigaction(int sig, const struct b_sigaction* act, struct b_sigaction* old) {
    if (sig <= 0 || sig >= B_NSIG) {
        errno = EINVAL;
        return -1;
    }
    if (old)
        *old = g_sigactions[sig];
    if (act)
        g_sigactions[sig] = *act;
    return 0;
}

void* b_signal(int sig, void* handler) {
    if (sig <= 0 || sig >= B_NSIG) {
        errno = EINVAL;
        return B_SIG_ERR;
    }
    void* old = g_sigactions[sig].handler;
    g_sigactions[sig].handler = handler;
    return old;
}

int b_sigaltstack(const void* ss, void* old) {
    (void)ss;
    if (old)
        memset(old, 0, 24);   // stack_t: void*, int, size_t
    return 0;
}

/* ---- termination ---- */

void crash_log_backtrace(uintptr_t fp, uintptr_t pc, uintptr_t lr);

void b_abort(void) {
    LOGE("abort() called");
    crash_log_backtrace((uintptr_t)__builtin_frame_address(0), (uintptr_t)__builtin_return_address(0), 0);
    log_flush();
    exit(134);
}

void b_android_set_abort_message(const char* msg) {
    LOGE("abort message: %s", msg ? msg : "(null)");
}

void b_exit(int status) {
    LOGI("exit(%d) called by the engine", status);
    log_flush();
    exit(status);
}

void b___stack_chk_fail(void) {
    fatal("stack corruption detected (__stack_chk_fail)");
}

/* ---- syslog ---- */

void b_openlog(const char* ident, int option, int facility) {
    (void)ident;
    (void)option;
    (void)facility;
}

void b_closelog(void) {}

void b_syslog(int prio, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char tag[16];
    snprintf(tag, sizeof(tag), "syslog:%d", prio & 7);
    log_vwrite(tag, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* Fortify checks                                                      */
/* ------------------------------------------------------------------ */

void* b___memcpy_chk(void* d, const void* s, size_t n, size_t dlen) {
    if (n > dlen)
        fatal("__memcpy_chk: %zu bytes into %zu", n, dlen);
    return memcpy(d, s, n);
}

void* b___memmove_chk(void* d, const void* s, size_t n, size_t dlen) {
    if (n > dlen)
        fatal("__memmove_chk: %zu bytes into %zu", n, dlen);
    return memmove(d, s, n);
}

void* b___memset_chk(void* d, int c, size_t n, size_t dlen) {
    if (n > dlen)
        fatal("__memset_chk: %zu bytes into %zu", n, dlen);
    return memset(d, c, n);
}

size_t b___strlen_chk(const char* s, size_t slen) {
    size_t n = strlen(s);
    if (n >= slen)
        fatal("__strlen_chk: string of %zu bytes in a %zu byte buffer", n, slen);
    return n;
}

char* b___strncpy_chk2(char* d, const char* s, size_t n, size_t dlen, size_t slen) {
    if (n > dlen)
        fatal("__strncpy_chk2: %zu bytes into %zu", n, dlen);
    (void)slen;
    return strncpy(d, s, n);
}

int b___vsnprintf_chk(char* buf, size_t n, int flags, size_t blen, const char* fmt, va_list ap) {
    (void)flags;
    if (n > blen)
        fatal("__vsnprintf_chk: %zu bytes into %zu", n, blen);
    return vsnprintf(buf, n, fmt, ap);
}

/* ------------------------------------------------------------------ */
/* Strings that differ                                                 */
/* ------------------------------------------------------------------ */

int bionic_errno_to_newlib(int e);

char* b_strerror(int e) {
    return strerror(bionic_errno_to_newlib(e));
}

int b_strerror_r(int e, char* buf, size_t len) {
    // bionic's strerror_r is the POSIX one, returning an int.
    const char* s = strerror(bionic_errno_to_newlib(e));
    size_t n = strlen(s);
    if (len == 0)
        return 34;
    if (n >= len) {
        memcpy(buf, s, len - 1);
        buf[len - 1] = 0;
        return 34; // ERANGE
    }
    memcpy(buf, s, n + 1);
    return 0;
}

char* b_basename(const char* path) {
    // bionic's basename does not modify its argument.
    static __thread char buf[512];
    if (!path || !*path)
        return strcpy(buf, ".");
    size_t end = strlen(path);
    while (end > 1 && path[end - 1] == '/')
        end--;
    size_t start = end;
    while (start > 0 && path[start - 1] != '/')
        start--;
    size_t n = end - start;
    if (n >= sizeof(buf)) {
        errno = 36; // ENAMETOOLONG
        return NULL;
    }
    memcpy(buf, path + start, n);
    buf[n] = 0;
    return buf;
}

void b_sincos(double x, double* s, double* c) {
    *s = sin(x);
    *c = cos(x);
}

void b_sincosf(float x, float* s, float* c) {
    *s = sinf(x);
    *c = cosf(x);
}

/* ------------------------------------------------------------------ */
/* Locales                                                             */
/*                                                                     */
/* bionic supports "C" and "C.UTF-8", and its multibyte functions are  */
/* UTF-8 in both; only MB_CUR_MAX tells them apart. newlib runs in     */
/* C.UTF-8 (set at startup) so its multibyte functions match. The      */
/* *_l functions ignore their locale, as they may for "C".             */
/* ------------------------------------------------------------------ */

typedef struct BLocale {
    bool utf8;
} BLocale;

static BLocale g_locale_c = {false};
static BLocale g_locale_utf8 = {true};
static bool g_global_utf8;
static __thread BLocale* t_locale;   // NULL: the global locale

static bool name_is_utf8(const char* name) {
    return name && (strstr(name, "UTF-8") || strstr(name, "utf8") || strstr(name, "UTF8"));
}

static bool name_is_supported(const char* name) {
    return !name || !*name || strcmp(name, "C") == 0 || strcmp(name, "POSIX") == 0 || name_is_utf8(name);
}

char* b_setlocale(int category, const char* name) {
    (void)category;
    if (name) {
        if (!name_is_supported(name)) {
            LOGI("setlocale(%d, %s): not supported", category, name);
            return NULL;
        }
        g_global_utf8 = name_is_utf8(name) || !*name;
    }
    return g_global_utf8 ? "C.UTF-8" : "C";
}

void* b_newlocale(int mask, const char* name, void* base) {
    (void)mask;
    (void)base;
    if (!name_is_supported(name)) {
        errno = ENOENT;
        return NULL;
    }
    return name_is_utf8(name) ? &g_locale_utf8 : &g_locale_c;
}

void b_freelocale(void* loc) {
    (void)loc;
}

void* b_uselocale(void* loc) {
    void* old = t_locale ? (void*)t_locale : (void*)-1L;   // LC_GLOBAL_LOCALE
    if (loc)
        t_locale = loc == (void*)-1L ? NULL : loc;
    return old;
}

size_t b___ctype_get_mb_cur_max(void) {
    const bool utf8 = t_locale ? t_locale->utf8 : g_global_utf8;
    return utf8 ? 4 : 1;
}

struct b_lconv {
    char* decimal_point;
    char* thousands_sep;
    char* grouping;
    char* int_curr_symbol;
    char* currency_symbol;
    char* mon_decimal_point;
    char* mon_thousands_sep;
    char* mon_grouping;
    char* positive_sign;
    char* negative_sign;
    char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space,
        p_sign_posn, n_sign_posn, int_p_cs_precedes, int_p_sep_by_space, int_n_cs_precedes,
        int_n_sep_by_space, int_p_sign_posn, int_n_sign_posn;
};

struct b_lconv* b_localeconv(void) {
    static struct b_lconv c = {
        ".", "", "", "", "", "", "", "", "", "",
        127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127, 127,
    };
    return &c;
}

int b_strcoll_l(const char* a, const char* b, void* l) { (void)l; return strcmp(a, b); }
size_t b_strxfrm_l(char* d, const char* s, size_t n, void* l) {
    (void)l;
    size_t len = strlen(s);
    if (n) {
        size_t c = len < n - 1 ? len : n - 1;
        memcpy(d, s, c);
        d[c] = 0;
    }
    return len;
}
int b_wcscoll_l(const wchar_t* a, const wchar_t* b, void* l) { (void)l; return wcscmp(a, b); }
size_t b_wcsxfrm_l(wchar_t* d, const wchar_t* s, size_t n, void* l) {
    (void)l;
    size_t len = wcslen(s);
    if (n) {
        size_t c = len < n - 1 ? len : n - 1;
        wmemcpy(d, s, c);
        d[c] = 0;
    }
    return len;
}
long long b_strtoll_l(const char* s, char** e, int base, void* l) { (void)l; return strtoll(s, e, base); }
unsigned long long b_strtoull_l(const char* s, char** e, int base, void* l) { (void)l; return strtoull(s, e, base); }
/* newlib has no long double conversions on this target; double's precision
 * is all the engine's text ever carries. */
long double b_strtold(const char* s, char** e) { return (long double)strtod(s, e); }
long double b_wcstold(const wchar_t* s, wchar_t** e) { return (long double)wcstod(s, e); }
long double b_strtold_l(const char* s, char** e, void* l) { (void)l; return b_strtold(s, e); }
int b_iswalpha_l(wint_t c, void* l) { (void)l; return iswalpha(c); }
int b_iswblank_l(wint_t c, void* l) { (void)l; return iswblank(c); }
int b_iswcntrl_l(wint_t c, void* l) { (void)l; return iswcntrl(c); }
int b_iswdigit_l(wint_t c, void* l) { (void)l; return iswdigit(c); }
int b_iswlower_l(wint_t c, void* l) { (void)l; return iswlower(c); }
int b_iswprint_l(wint_t c, void* l) { (void)l; return iswprint(c); }
int b_iswpunct_l(wint_t c, void* l) { (void)l; return iswpunct(c); }
int b_iswspace_l(wint_t c, void* l) { (void)l; return iswspace(c); }
int b_iswupper_l(wint_t c, void* l) { (void)l; return iswupper(c); }
int b_iswxdigit_l(wint_t c, void* l) { (void)l; return iswxdigit(c); }
wint_t b_towlower_l(wint_t c, void* l) { (void)l; return towlower(c); }
wint_t b_towupper_l(wint_t c, void* l) { (void)l; return towupper(c); }

/* ------------------------------------------------------------------ */
/* Dynamic linking                                                     */
/* ------------------------------------------------------------------ */

typedef struct DlHandle {
    const char* name;
    bool is_engine;
} DlHandle;

static const char* const g_system_libs[] = {
    "libc.so", "libm.so", "libdl.so", "liblog.so", "libz.so", "libandroid.so",
    "libEGL.so", "libGLESv1_CM.so", "libGLESv2.so", "libGLESv3.so", "libOpenSLES.so",
};
static DlHandle g_system_handles[sizeof(g_system_libs) / sizeof(g_system_libs[0])];
static DlHandle g_engine_handle = {ENGINE_LIB_NAME, true};
static __thread const char* t_dlerror;
static __thread char t_dlerror_buf[256];

static const char* base_name(const char* p) {
    const char* s = strrchr(p, '/');
    return s ? s + 1 : p;
}

void* b_dlopen(const char* filename, int flags) {
    (void)flags;
    if (!filename)
        return &g_engine_handle;
    const char* name = base_name(filename);
    if (strcmp(name, ENGINE_LIB_NAME) == 0)
        return &g_engine_handle;
    for (size_t i = 0; i < sizeof(g_system_libs) / sizeof(g_system_libs[0]); i++) {
        if (strcmp(name, g_system_libs[i]) == 0) {
            g_system_handles[i].name = g_system_libs[i];
            LOGI("dlopen(%s): system library", filename);
            return &g_system_handles[i];
        }
    }
    LOGI("dlopen(%s): not available", filename);
    snprintf(t_dlerror_buf, sizeof(t_dlerror_buf), "dlopen failed: library \"%s\" not found", filename);
    t_dlerror = t_dlerror_buf;
    return NULL;
}

int b_dlclose(void* handle) {
    (void)handle;
    return 0;
}

char* b_dlerror(void) {
    const char* e = t_dlerror;
    t_dlerror = NULL;
    return (char*)e;
}

void* b_dlsym(void* handle, const char* sym) {
    void* p = NULL;
    if (handle == &g_engine_handle) {
        p = so_sym(&g_engine, sym);
    } else if (handle == B_RTLD_DEFAULT || handle == B_RTLD_NEXT) {
        p = imports_lookup(sym);
        if (!p && handle == B_RTLD_DEFAULT)
            p = so_sym(&g_engine, sym);
    } else {
        p = imports_lookup(sym);
        const DlHandle* h = handle;
        if (!p && h && (strncmp(h->name, "libGL", 5) == 0 || strncmp(h->name, "libEGL", 6) == 0))
            p = (void*)eglGetProcAddress(sym);
    }
    if (!p) {
        LOGI("dlsym(%s, %s): not found", handle == B_RTLD_DEFAULT ? "RTLD_DEFAULT" :
                                         handle == B_RTLD_NEXT ? "RTLD_NEXT" : ((const DlHandle*)handle)->name, sym);
        snprintf(t_dlerror_buf, sizeof(t_dlerror_buf), "undefined symbol: %s", sym);
        t_dlerror = t_dlerror_buf;
    }
    return p;
}

int b_dladdr(const void* addr, b_Dl_info* info) {
    if (!so_contains(&g_engine, (uintptr_t)addr))
        return 0;
    uintptr_t sym = 0;
    const char* name = so_addr_to_sym(&g_engine, (uintptr_t)addr, &sym);
    info->dli_fname = "/data/app/" PACKAGE_NAME "/lib/arm64/" ENGINE_LIB_NAME;
    info->dli_fbase = (void*)g_engine.base;
    info->dli_sname = name;
    info->dli_saddr = (void*)sym;
    return 1;
}

int b_dl_iterate_phdr(int (*cb)(struct b_dl_phdr_info*, size_t, void*), void* data) {
    if (!g_engine.base)
        return 0;
    struct b_dl_phdr_info info;
    memset(&info, 0, sizeof(info));
    info.dlpi_addr = g_engine.base;
    info.dlpi_name = "/data/app/" PACKAGE_NAME "/lib/arm64/" ENGINE_LIB_NAME;
    info.dlpi_phdr = g_engine.phdr;
    info.dlpi_phnum = g_engine.phnum;
    info.dlpi_adds = 1;
    return cb(&info, sizeof(info), data);
}

int b_sched_yield(void) {
    svcSleepThread(YieldType_WithoutCoreMigration);
    return 0;
}
