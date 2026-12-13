/* osrsnx host harness: libnx/libounce/kaiHEN on aarch64 Linux. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "switch.h"
#include "kaihen.h"

static long futex(volatile u32* addr, int op, u32 val, const struct timespec* ts) {
    return syscall(SYS_futex, addr, op, val, ts, NULL, 0);
}

static u32 tid(void) {
    return (u32)syscall(SYS_gettid) & 0x3fffffff;
}

/* ---- Mutex: 0 free; owner tid; bit 30 = waiters ---- */
#define WAITERS 0x40000000u

void mutexInit(Mutex* m) { *m = 0; }

bool mutexTryLock(Mutex* m) {
    u32 z = 0;
    return __atomic_compare_exchange_n(m, &z, tid(), false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

void mutexLock(Mutex* m) {
    const u32 me = tid();
    u32 z = 0;
    if (__atomic_compare_exchange_n(m, &z, me, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return;
    for (;;) {
        u32 v = __atomic_load_n(m, __ATOMIC_RELAXED);
        if (v == 0) {
            if (__atomic_compare_exchange_n(m, &v, me | WAITERS, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                return;
            continue;
        }
        if (!(v & WAITERS) && !__atomic_compare_exchange_n(m, &v, v | WAITERS, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            continue;
        futex(m, FUTEX_WAIT_PRIVATE, v | WAITERS, NULL);
    }
}

void mutexUnlock(Mutex* m) {
    const u32 v = __atomic_exchange_n(m, 0, __ATOMIC_RELEASE);
    if (v & WAITERS)
        futex(m, FUTEX_WAKE_PRIVATE, 1, NULL);
}

bool mutexIsLockedByCurrentThread(const Mutex* m) {
    return (__atomic_load_n(m, __ATOMIC_RELAXED) & ~WAITERS) == tid();
}

/* ---- CondVar: a sequence number ---- */
void condvarInit(CondVar* c) { *c = 0; }

Result condvarWaitTimeout(CondVar* c, Mutex* m, u64 timeout_ns) {
    const u32 seq = __atomic_load_n(c, __ATOMIC_ACQUIRE);
    mutexUnlock(m);
    struct timespec ts = {(time_t)(timeout_ns / 1000000000ULL), (long)(timeout_ns % 1000000000ULL)};
    long r = futex(c, FUTEX_WAIT_PRIVATE, seq, timeout_ns == UINT64_MAX ? NULL : &ts);
    const int e = errno;
    mutexLock(m);
    if (r < 0 && e == ETIMEDOUT)
        return KERNELRESULT(TimedOut);
    return 0;
}

Result condvarWait(CondVar* c, Mutex* m) { return condvarWaitTimeout(c, m, UINT64_MAX); }

Result condvarWakeOne(CondVar* c) {
    __atomic_add_fetch(c, 1, __ATOMIC_RELEASE);
    futex(c, FUTEX_WAKE_PRIVATE, 1, NULL);
    return 0;
}

Result condvarWakeAll(CondVar* c) {
    __atomic_add_fetch(c, 1, __ATOMIC_RELEASE);
    futex(c, FUTEX_WAKE_PRIVATE, INT_MAX, NULL);
    return 0;
}

/* ---- threads ---- */
static void* thread_tramp(void* p) {
    Thread* t = p;
    __atomic_store_n(&t->handle, tid(), __ATOMIC_RELEASE);
    __atomic_store_n(&t->started, 1, __ATOMIC_RELEASE);
    t->entry(t->arg);
    return NULL;
}

Result threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem, size_t stack_sz, int prio, int cpuid) {
    (void)stack_mem; (void)prio; (void)cpuid;
    memset(t, 0, sizeof(*t));
    t->entry = entry;
    t->arg = arg;
    t->stack_sz = stack_sz < 0x40000 ? 0x40000 : stack_sz;
    return 0;
}

Result threadStart(Thread* t) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    const char* poison = getenv("OSRSNX_HOST_POISON");
    if (poison && *poison == '1') {
        // libnx takes thread stacks from the heap: recycled, not zeroed
        void* st = mmap(NULL, t->stack_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        memset(st, 0xA5, t->stack_sz);
        pthread_attr_setstack(&a, st, t->stack_sz);
    } else
        pthread_attr_setstacksize(&a, t->stack_sz);
    int r = pthread_create(&t->pt, &a, thread_tramp, t);
    pthread_attr_destroy(&a);
    if (r)
        return 1;
    while (!__atomic_load_n(&t->started, __ATOMIC_ACQUIRE))
        sched_yield();
    return 0;
}

Result threadWaitForExit(Thread* t) { return pthread_join(t->pt, NULL) ? 1 : 0; }
Result threadClose(Thread* t) { (void)t; return 0; }
Handle threadGetCurHandle(void) { return tid(); }

/* ---- svc ---- */
Result svcGetInfo(u64* out, u32 type, Handle h, u64 sub) {
    (void)h; (void)sub;
    switch (type) {
    case InfoType_CoreMask: *out = 0x3f; return 0;
    case InfoType_TotalMemorySize: *out = 8ULL << 30; return 0;
    case InfoType_UsedMemorySize: *out = 1ULL << 30; return 0;
    case InfoType_RandomEntropy: *out = ((u64)rand() << 32) ^ (u64)rand() ^ armGetSystemTick(); return 0;
    default: *out = 0; return 1;
    }
}

Result svcQueryMemory(MemoryInfo* mi, u32* pageinfo, u64 addr) {
    *pageinfo = 0;
    memset(mi, 0, sizeof(*mi));
    FILE* f = fopen("/proc/self/maps", "r");
    u64 prev_end = 0;
    char line[512];
    while (f && fgets(line, sizeof(line), f)) {
        unsigned long lo, hi;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) != 3)
            continue;
        if (addr >= lo && addr < hi) {
            mi->addr = lo;
            mi->size = hi - lo;
            mi->type = MemType_Normal;
            mi->perm = (perms[0] == 'r' ? Perm_R : 0) | (perms[1] == 'w' ? Perm_W : 0) | (perms[2] == 'x' ? Perm_X : 0);
            fclose(f);
            return 0;
        }
        if (addr < lo) {
            mi->addr = prev_end;
            mi->size = lo - prev_end;
            break;
        }
        prev_end = hi;
    }
    if (f)
        fclose(f);
    mi->type = MemType_Unmapped;
    return 0;
}

void svcSleepThread(s64 ns) {
    if (ns <= 0) {
        sched_yield();
        return;
    }
    struct timespec ts = {(time_t)(ns / 1000000000LL), (long)(ns % 1000000000LL)};
    while (nanosleep(&ts, &ts) && errno == EINTR) {
    }
}

void svcExitProcess(void) {
    fflush(NULL);
    _exit(0);
}

Result svcGetProcessId(u64* pid, Handle h) { (void)h; *pid = (u64)getpid(); return 0; }
Result svcSetThreadActivity(Handle h, ThreadActivity a) { (void)h; (void)a; return 1; }
Result svcGetThreadContext3(ThreadContext* ctx, Handle h) { (void)ctx; (void)h; return 1; }

/* ---- arm ---- */
u64 armGetSystemTick(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000000000ULL + (u64)ts.tv_nsec;
}
void armDCacheFlush(void* addr, size_t size) { (void)addr; (void)size; }
void armICacheInvalidate(void* addr, size_t size) { __builtin___clear_cache((char*)addr, (char*)addr + size); }

/* ---- memory ---- */
void virtmemLock(void) {}
void virtmemUnlock(void) {}

void* virtmemFindCodeMemory(size_t size, size_t guard) {
    void* p = mmap(NULL, size + 2 * guard, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    return p == MAP_FAILED ? NULL : (char*)p + guard;
}

Result kaihenMapJitImage(void* dest, void* src, size_t size, const KaihenJitImageRange* ranges, size_t count) {
    void* p = mmap(dest, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    if (p == MAP_FAILED)
        return 2;
    memcpy(dest, src, size);
    mprotect(dest, size, PROT_READ);   // the pages no range lists are R
    for (size_t i = 0; i < count; i++) {
        int prot = PROT_READ;
        if (ranges[i].permission & Perm_W) prot |= PROT_WRITE;
        if (ranges[i].permission & Perm_X) prot |= PROT_EXEC;
        mprotect((char*)dest + ranges[i].offset, ranges[i].size, prot);
    }
    __builtin___clear_cache((char*)dest, (char*)dest + size);
    return 0;
}

/* ---- env, heap, applet ---- */
bool envIsSyscallHinted(unsigned svc) { (void)svc; return false; }
u64 heapGetTotalSize(void) { return 8ULL << 30; }
u64 heapGetFreeSize(void) { return 7ULL << 30; }
AppletType appletGetAppletType(void) { return AppletType_Application; }
bool appletMainLoop(void) { return true; }
Result appletSetIdleTimeDetectionExtension(int ext) { (void)ext; return 0; }
struct in_addr __nxlink_host;

/* ---- input: + after OSRSNX_HOST_SECONDS (default 30) ---- */
void padConfigureInput(u32 max_players, u32 style_set) { (void)max_players; (void)style_set; }
void padInitializeDefault(PadState* pad) { memset(pad, 0, sizeof(*pad)); }
static u64 g_start;
void padUpdate(PadState* pad) {
    if (!g_start)
        g_start = armGetSystemTick();
    const char* s = getenv("OSRSNX_HOST_SECONDS");
    const u64 limit = (u64)(s ? atoi(s) : 30) * 1000000000ULL;
    pad->buttons_old = pad->buttons_cur;
    pad->buttons_cur = armGetSystemTick() - g_start > limit ? HidNpadButton_Plus : 0;
}
u64 padGetButtonsDown(const PadState* pad) { return pad->buttons_cur & ~pad->buttons_old; }
u64 padGetButtons(const PadState* pad) { return pad->buttons_cur; }

/* ---- console ---- */
void* consoleInit(void* c) { (void)c; return NULL; }
void consoleUpdate(void* c) { (void)c; }
void consoleExit(void* c) { (void)c; }

/* ---- services ---- */
Result socketInitializeDefault(void) { return 0; }
Result psmInitialize(void) { return 0; }
Result psmGetBatteryChargePercentage(u32* out) { *out = 100; return 0; }
Result psmGetChargerType(PsmChargerType* out) { *out = PsmChargerType_EnoughPower; return 0; }
Result setInitialize(void) { return 0; }
void setExit(void) {}
Result setGetSystemLanguage(u64* code) { *code = 0; memcpy(code, "en-US", 5); return 0; }
Result setMakeLanguage(u64 code, SetLanguage* out) { (void)code; *out = 1; return 0; }

Result timeToCalendarTimeWithMyRule(u64 timestamp, TimeCalendarTime* cal, TimeCalendarAdditionalInfo* info) {
    time_t t = (time_t)timestamp;
    struct tm tm;
    gmtime_r(&t, &tm);
    cal->year = (u16)(tm.tm_year + 1900);
    cal->month = (u8)(tm.tm_mon + 1);
    cal->day = (u8)tm.tm_mday;
    cal->hour = (u8)tm.tm_hour;
    cal->minute = (u8)tm.tm_min;
    cal->second = (u8)tm.tm_sec;
    memset(info, 0, sizeof(*info));
    info->wday = (u32)tm.tm_wday;
    info->yday = (u32)tm.tm_yday;
    memcpy(info->timezoneName, "UTC", 4);
    return 0;
}

Result audoutInitialize(void) { return 1; }
void audoutExit(void) {}
Result audoutStartAudioOut(void) { return 1; }
Result audoutStopAudioOut(void) { return 0; }
u32 audoutGetSampleRate(void) { return 48000; }
u32 audoutGetChannelCount(void) { return 2; }
PcmFormat audoutGetPcmFormat(void) { return PcmFormat_Int16; }
Result audoutAppendAudioOutBuffer(AudioOutBuffer* b) { (void)b; return 1; }
Result audoutWaitPlayFinish(AudioOutBuffer** released, u32* count, u64 timeout) {
    (void)timeout;
    *released = NULL;
    *count = 0;
    return 1;
}

static NWindow g_window = {0x4e57494e};
NWindow* nwindowGetDefault(void) { return &g_window; }
Result nwindowGetDimensions(NWindow* nw, u32* w, u32* h) { (void)nw; *w = 1280; *h = 720; return 0; }

/* ---- file system ---- */
static FsFileSystem g_sd;
FsFileSystem* fsdevGetDeviceFileSystem(const char* name) { (void)name; return &g_sd; }
Result fsFsDeleteFile(FsFileSystem* fs, const char* path) { (void)fs; return unlink(path) ? 1 : 0; }
Result fsFsCreateFile(FsFileSystem* fs, const char* path, s64 size, u32 option) {
    (void)fs; (void)option;
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0)
        return 1;
    if (size)
        ftruncate(fd, size);
    close(fd);
    return 0;
}
Result fsFsOpenFile(FsFileSystem* fs, const char* path, u32 mode, FsFile* out) {
    (void)fs;
    out->fd = open(path, (mode & FsOpenMode_Write) ? O_RDWR : O_RDONLY);
    return out->fd < 0 ? 1 : 0;
}
Result fsFileWrite(FsFile* f, s64 off, const void* buf, u64 size, u32 option) {
    (void)option;
    return pwrite(f->fd, buf, size, off) == (ssize_t)size ? 0 : 1;
}

/* ---- paths: osrsnx writes "sdmc:/..."; here the SD card is the root ---- */
static const char* sd(const char* p) { return p && strncmp(p, "sdmc:", 5) == 0 ? p + 5 : p; }
FILE* __real_fopen(const char*, const char*);
FILE* __wrap_fopen(const char* p, const char* m) { return __real_fopen(sd(p), m); }
int __real_open(const char*, int, ...);
int __wrap_open(const char* p, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    int mode = va_arg(ap, int);
    va_end(ap);
    return __real_open(sd(p), flags, mode);
}
int __real_mkdir(const char*, mode_t);
int __wrap_mkdir(const char* p, mode_t m) { return __real_mkdir(sd(p), m); }
int __real_stat(const char*, struct stat*);
int __wrap_stat(const char* p, struct stat* st) { return __real_stat(sd(p), st); }
int __real_unlink(const char*);
int __wrap_unlink(const char* p) { return __real_unlink(sd(p)); }
int __real_remove(const char*);
int __wrap_remove(const char* p) { return __real_remove(sd(p)); }
int __real_rename(const char*, const char*);
int __wrap_rename(const char* a, const char* b) { return __real_rename(sd(a), sd(b)); }

/* ---- recursive mutex, rwlock ---- */
void rmutexInit(RMutex* m) { memset(m, 0, sizeof(*m)); }
void rmutexLock(RMutex* m) {
    if (m->thread_tag != tid()) {
        mutexLock(&m->lock);
        m->thread_tag = tid();
    }
    m->counter++;
}
bool rmutexTryLock(RMutex* m) {
    if (m->thread_tag != tid()) {
        if (!mutexTryLock(&m->lock))
            return false;
        m->thread_tag = tid();
    }
    m->counter++;
    return true;
}
void rmutexUnlock(RMutex* m) {
    if (--m->counter == 0) {
        m->thread_tag = 0;
        mutexUnlock(&m->lock);
    }
}
void rwlockInit(RwLock* r) { memset(r, 0, sizeof(*r)); }
void rwlockReadLock(RwLock* r) {
    mutexLock(&r->m);
    if (r->writer != tid())
        while (r->writer)
            condvarWait(&r->c, &r->m);
    r->readers++;
    mutexUnlock(&r->m);
}
void rwlockReadUnlock(RwLock* r) {
    mutexLock(&r->m);
    if (--r->readers == 0)
        condvarWakeAll(&r->c);
    mutexUnlock(&r->m);
}
void rwlockWriteLock(RwLock* r) {
    mutexLock(&r->m);
    if (r->writer == tid()) {
        r->write_count++;
        mutexUnlock(&r->m);
        return;
    }
    while (r->writer || r->readers)
        condvarWait(&r->c, &r->m);
    r->writer = tid();
    r->write_count = 1;
    mutexUnlock(&r->m);
}
void rwlockWriteUnlock(RwLock* r) {
    mutexLock(&r->m);
    if (--r->write_count == 0) {
        r->writer = 0;
        condvarWakeAll(&r->c);
    }
    mutexUnlock(&r->m);
}
bool rwlockIsWriteLockHeldByCurrentThread(RwLock* r) { return __atomic_load_n(&r->writer, __ATOMIC_RELAXED) == tid(); }

#include <sys/random.h>
void randomGet(void* buf, size_t len) {
    if (getrandom(buf, len, 0) != (ssize_t)len)
        for (size_t i = 0; i < len; i++) ((u8*)buf)[i] = (u8)rand();
}
u64 randomGet64(void) { u64 v; randomGet(&v, sizeof(v)); return v; }

#include <assert.h>
void __assert_func(const char* file, int line, const char* func, const char* expr) {
    __assert_fail(expr, file, (unsigned)line, func);
}

#include <dirent.h>
DIR* __real_opendir(const char*);
DIR* __wrap_opendir(const char* p) { return __real_opendir(sd(p)); }
int __real_rmdir(const char*);
int __wrap_rmdir(const char* p) { return __real_rmdir(sd(p)); }
void svcBreak(u32 reason, uintptr_t address, uintptr_t size) { fprintf(stderr, "svcBreak %u %lx %lx\n", reason, address, size); abort(); }
void diagAbortWithResult(Result res) { fprintf(stderr, "diagAbortWithResult 0x%x\n", res); abort(); }

/* ---- touch: a scripted tap at 6 s and a two-finger drag at 7 s ---- */
void hidInitializeTouchScreen(void) {}
size_t hidGetTouchScreenStates(HidTouchScreenState* st, size_t count) {
    if (!count) return 0;
    memset(st, 0, sizeof(*st));
    if (!g_start) g_start = armGetSystemTick();
    const double t = (double)(armGetSystemTick() - g_start) / 1e9;
    if (t >= 6.0 && t < 6.2) {
        st->count = 1;
        st->touches[0] = (HidTouchState){.finger_id = 0, .x = 640, .y = 360, .diameter_x = 20, .diameter_y = 18};
    } else if (t >= 7.0 && t < 7.5) {
        st->count = 2;
        const u32 d = (u32)((t - 7.0) * 200);
        st->touches[0] = (HidTouchState){.finger_id = 3, .x = 400 + d, .y = 300};
        st->touches[1] = (HidTouchState){.finger_id = 4, .x = 900 - d, .y = 400};
    } else if (t >= 7.5 && t < 7.7) {
        st->count = 1;
        st->touches[0] = (HidTouchState){.finger_id = 4, .x = 800, .y = 400};
    }
    return 1;
}

Result sslInitialize(u32 n) { (void)n; return 1; }
Result sslCreateContext(SslContext* c, u32 v) { (void)c; (void)v; return 1; }
Result sslContextCreateConnection(SslContext* c, SslConnection* k) { (void)c; (void)k; return 1; }
int socketSslConnectionSetSocketDescriptor(SslConnection* c, int fd) { (void)c; (void)fd; return -1; }
Result sslConnectionSetHostName(SslConnection* c, const char* s, u32 n) { (void)c; (void)s; (void)n; return 1; }
Result sslConnectionSetVerifyOption(SslConnection* c, u32 v) { (void)c; (void)v; return 1; }
Result sslConnectionDoHandshake(SslConnection* c, u32* a, u32* b, void* d, u32 n) { (void)c; (void)a; (void)b; (void)d; (void)n; return 1; }
Result sslConnectionWrite(SslConnection* c, const void* b, u32 n, u32* o) { (void)c; (void)b; (void)n; (void)o; return 1; }
Result sslConnectionRead(SslConnection* c, void* b, u32 n, u32* o) { (void)c; (void)b; (void)n; (void)o; return 1; }
Result sslConnectionClose(SslConnection* c) { (void)c; return 0; }
Result webPageCreate(WebCommonConfig* c, const char* u) { (void)c; (void)u; return 1; }
Result webConfigSetCallbackUrl(WebCommonConfig* c, const char* u) { (void)c; (void)u; return 1; }
Result webConfigSetDisplayUrlKind(WebCommonConfig* c, bool k) { (void)c; (void)k; return 1; }
Result webConfigSetTouchEnabledOnContents(WebCommonConfig* c, bool k) { (void)c; (void)k; return 1; }
Result webConfigShow(WebCommonConfig* c, WebCommonReply* r) { (void)c; (void)r; return 1; }
Result webReplyGetExitReason(WebCommonReply* r, WebExitReason* w) { (void)r; *w = 0; return 1; }
Result webReplyGetLastUrl(WebCommonReply* r, char* o, size_t n, size_t* s) { (void)r; if (n) o[0] = 0; *s = 0; return 1; }
/* sha256 for PKCE: a small portable one */
#include "sha256_host.h"

Result swkbdCreate(SwkbdConfig* c, s32 n) { (void)n; memset(c, 0, sizeof(*c)); return 0; }
void swkbdClose(SwkbdConfig* c) { (void)c; }
void swkbdConfigMakePresetDefault(SwkbdConfig* c) { (void)c; }
void swkbdConfigMakePresetPassword(SwkbdConfig* c) { (void)c; }
void swkbdConfigSetInitialText(SwkbdConfig* c, const char* s) { snprintf(c->initial, sizeof(c->initial), "%s", s); }
Result swkbdShow(SwkbdConfig* c, char* out, size_t size) {
    const char* t = getenv("OSRSNX_HOST_KBD");
    fprintf(stderr, "host: swkbd shown (type %d, initial \"%s\") -> %s\n", c->type, c->initial, t ? t : "cancel");
    if (!t) return MAKERESULT(Module_Libnx, LibnxError_LibAppletBadExit);
    snprintf(out, size, "%s", t);
    return 0;
}
