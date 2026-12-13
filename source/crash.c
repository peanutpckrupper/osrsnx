/* SPDX-License-Identifier: MIT
 * osrsnx: crash reports. A CPU exception in any thread lands here (libnx's
 * user exception handler); the report names the engine function and offset
 * of the faulting PC and of each frame, so it can be looked up in the
 * library's disassembly.
 */
#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

alignas(16) u8 __nx_exception_stack[0x10000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
u32 __nx_exception_ignoredebug = 1;

extern char __start__[];
extern char __end__[];

static bool readable(uintptr_t addr, size_t size) {
    MemoryInfo mi;
    u32 pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, addr)))
        return false;
    if (!(mi.perm & Perm_R) || mi.type == MemType_Unmapped)
        return false;
    return addr + size <= mi.addr + mi.size;
}

void addr_describe(char* out, size_t n, uintptr_t addr) {
    if (so_contains(&g_engine, addr)) {
        uintptr_t sym = 0;
        const char* name = so_addr_to_sym(&g_engine, addr, &sym);
        if (name)
            snprintf(out, n, "engine+0x%lx (%s+0x%lx)", (unsigned long)(addr - g_engine.base), name,
                     (unsigned long)(addr - sym));
        else
            snprintf(out, n, "engine+0x%lx", (unsigned long)(addr - g_engine.base));
    } else if (addr >= (uintptr_t)__start__ && addr < (uintptr_t)__end__) {
        snprintf(out, n, "osrsnx+0x%lx", (unsigned long)(addr - (uintptr_t)__start__));
    } else {
        snprintf(out, n, "0x%lx", (unsigned long)addr);
    }
}

void crash_log_backtrace(uintptr_t fp, uintptr_t pc, uintptr_t lr) {
    char d[160];
    if (pc) {
        addr_describe(d, sizeof(d), pc);
        LOGE("  pc  %s", d);
    }
    if (lr) {
        addr_describe(d, sizeof(d), lr);
        LOGE("  lr  %s", d);
    }
    for (int i = 0; i < 48 && fp && !(fp & 0xF) && readable(fp, 16); i++) {
        const uintptr_t next = ((const uintptr_t*)fp)[0];
        const uintptr_t ret = ((const uintptr_t*)fp)[1];
        if (!ret)
            break;
        addr_describe(d, sizeof(d), ret);
        LOGE("  #%02d %s", i, d);
        if (next <= fp)
            break;
        fp = next;
    }
}

static const char* desc_name(u32 d) {
    switch (d) {
    case ThreadExceptionDesc_InstructionAbort: return "instruction abort";
    case ThreadExceptionDesc_MisalignedPC: return "misaligned PC";
    case ThreadExceptionDesc_MisalignedSP: return "misaligned SP";
    case ThreadExceptionDesc_SError: return "SError";
    case ThreadExceptionDesc_BadSVC: return "bad SVC";
    case ThreadExceptionDesc_Trap: return "trap";
    case ThreadExceptionDesc_Other: return "data abort or other";
    default: return "unknown";
    }
}

void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    char d[160];
    log_set_force();
    LOGE("==== CPU exception: %s (desc 0x%x, ESR 0x%x, FAR 0x%lx) in thread %08x ====", desc_name(ctx->error_desc),
         ctx->error_desc, ctx->esr, (unsigned long)ctx->far.x, (unsigned)threadGetCurHandle());
    addr_describe(d, sizeof(d), ctx->pc.x);
    LOGE("pc %s", d);
    addr_describe(d, sizeof(d), ctx->lr.x);
    LOGE("lr %s", d);
    LOGE("sp 0x%lx fp 0x%lx pstate 0x%x", (unsigned long)ctx->sp.x, (unsigned long)ctx->fp.x, ctx->pstate);
    for (int i = 0; i < 29; i += 4) {
        LOGE("x%-2d %016lx  x%-2d %016lx  x%-2d %016lx  x%-2d %016lx", i, (unsigned long)ctx->cpu_gprs[i].x, i + 1,
             (unsigned long)(i + 1 < 29 ? ctx->cpu_gprs[i + 1].x : 0), i + 2,
             (unsigned long)(i + 2 < 29 ? ctx->cpu_gprs[i + 2].x : 0), i + 3,
             (unsigned long)(i + 3 < 29 ? ctx->cpu_gprs[i + 3].x : 0));
    }
    if (g_engine.base)
        LOGE("engine mapped at 0x%lx", (unsigned long)g_engine.base);
    LOGE("backtrace:");
    crash_log_backtrace(ctx->fp.x, 0, 0);
    LOGE("ending the process after the CPU exception above");
    netlog_pump();
    // The program's own exit path (atexit, the engine's destructors) would
    // run on a broken state; the log is closed and the process ends here.
    log_close();
    svcExitProcess();
}

/* ---- exits that do not go through the engine's shims ----
 * The Makefile links with --wrap for these, so every call from osrsnx and
 * the static libraries (libounce, Mesa in libouncevk-gl) is reported with
 * the caller and a backtrace before the program ends. */

void __real_abort(void) __attribute__((noreturn));
void __real_exit(int) __attribute__((noreturn));
void __real__exit(int) __attribute__((noreturn));
void __real___assert_func(const char*, int, const char*, const char*) __attribute__((noreturn));

static void report_exit(const char* what, int code, uintptr_t fp, uintptr_t ret) {
    log_set_force();
    char d[160];
    addr_describe(d, sizeof(d), ret);
    LOGE("==== %s(%d) from %s in thread %08x ====", what, code, d, (unsigned)threadGetCurHandle());
    crash_log_backtrace(fp, 0, 0);
    log_flush();
    netlog_pump();
}

void __attribute__((noreturn)) __wrap_abort(void) {
    of_flush_all(false);
    report_exit("abort", 0, (uintptr_t)__builtin_frame_address(0), (uintptr_t)__builtin_return_address(0));
    log_close();
    // abort ends the program at once. newlib's abort goes through exit(),
    // whose atexit handlers and static destructors deadlock against the
    // engine's other threads, leaving the last frame on screen.
    __real__exit(134);
}

void __attribute__((noreturn)) __wrap_exit(int code) {
    // The file cache holds the engine's last writes (bionic_file.c).
    of_flush_all(code == 0);
    // A normal end (+, the engine's finish()) is already in the log; report
    // the rest, which a library ended the program with.
    if (code != 0)
        report_exit("exit", code, (uintptr_t)__builtin_frame_address(0), (uintptr_t)__builtin_return_address(0));
    __real_exit(code);
}

void __attribute__((noreturn)) __wrap__exit(int code) {
    of_flush_all(false);
    report_exit("_exit", code, (uintptr_t)__builtin_frame_address(0), (uintptr_t)__builtin_return_address(0));
    log_close();
    __real__exit(code);
}

void __attribute__((noreturn)) __wrap___assert_func(const char* file, int line, const char* func, const char* expr) {
    log_set_force();
    LOGE("==== assertion failed: %s, %s:%d (%s) ====", expr ? expr : "?", file ? file : "?", line, func ? func : "?");
    report_exit("assert", line, (uintptr_t)__builtin_frame_address(0), (uintptr_t)__builtin_return_address(0));
    log_close();
    __real___assert_func(file, line, func, expr);
}

/* ---- libnx's silent ends ----
 * Neither svcBreak nor diagAbortWithResult raises a CPU exception: the kernel
 * ends the process at once and nothing else gets to run. libounce's mutexLock
 * calls svcBreak when svcArbitrateLock refuses the lock word, which happens
 * when the word holds no live thread handle (a freed or overwritten mutex, or
 * one whose owner has exited). Report the caller, the lock and its owner. */
void __real_svcBreak(u32 reason, uintptr_t address, uintptr_t size) __attribute__((noreturn));
void __real_diagAbortWithResult(Result res) __attribute__((noreturn));
void mutexLock(Mutex* m);

void __attribute__((noreturn)) __wrap_svcBreak(u32 reason, uintptr_t address, uintptr_t size) {
    log_set_force();
    const uintptr_t ret = (uintptr_t)__builtin_return_address(0);
    const uintptr_t* fp = (const uintptr_t*)__builtin_frame_address(0);
    char d[160];
    addr_describe(d, sizeof(d), ret);
    LOGE("==== svcBreak(0x%x, 0x%lx, 0x%lx) from %s in thread %08x ====", reason, (unsigned long)address,
         (unsigned long)size, d, (unsigned)threadGetCurHandle());
    // From mutexLock: its frame (one up) keeps the lock's address at +16 and
    // this thread's tag at +24.
    const uintptr_t ml = (uintptr_t)&mutexLock;
    if (ret > ml && ret < ml + 0xc4 && fp && readable((uintptr_t)fp, 16)) {
        const uintptr_t* caller = (const uintptr_t*)fp[0];
        if (caller && readable((uintptr_t)caller, 32)) {
            const uintptr_t lock = caller[2];
            const u32 tag = (u32)caller[3];
            const u32 word = readable(lock, 4) ? *(volatile const u32*)lock : 0xdeadbeefu;
            char ld[160];
            addr_describe(ld, sizeof(ld), lock);
            LOGE("mutexLock: svcArbitrateLock refused lock %s: word 0x%08x (owner handle %08x%s), this thread %08x", ld,
                 word, word & ~0x40000000u, (word & 0x40000000u) ? ", waiters" : "", tag);
            watch_describe_handle(word & ~0x40000000u);
        }
    }
    crash_log_backtrace((uintptr_t)fp, 0, 0);
    watch_dump_threads("svcBreak");
    log_flush();
    netlog_pump();
    log_close();
    __real_svcBreak(reason, address, size);
}

void __attribute__((noreturn)) __wrap_diagAbortWithResult(Result res) {
    log_set_force();
    LOGE("==== diagAbortWithResult(0x%x: module %u, description %u) ====", res, res & 0x1ff, (res >> 9) & 0x1fff);
    report_exit("diagAbortWithResult", (int)res, (uintptr_t)__builtin_frame_address(0),
                (uintptr_t)__builtin_return_address(0));
    log_close();
    __real_diagAbortWithResult(res);
}

/* ---- a self-test of the crash report ----
 * With sdmc:/switch/osrsnx/crashtest present, a thread faults 0.3 s after the
 * engine starts: the log must then end with a CPU exception report. */
static Thread g_crash_thread;

static void crash_thread(void* arg) {
    (void)arg;
    svcSleepThread(300000000ULL);   // before the engine gets far
    LOGW("crashtest: writing to address 0 now");
    *(volatile int*)0 = 1;
}

bool g_crashtest_arg;   // "crashtest" on the command line (deploy.sh <IP> crashtest)

void crash_selftest_start(void) {
    FILE* f = fopen(OSRSNX_DIR "/crashtest", "rb");
    if (!f && !g_crashtest_arg)
        return;
    if (f)
        fclose(f);
    LOGW("crashtest: " OSRSNX_DIR "/crashtest is present; a deliberate crash follows in 0.3 s");
    if (R_SUCCEEDED(threadCreate(&g_crash_thread, crash_thread, NULL, NULL, 0x10000, 0x2C, -2)))
        threadStart(&g_crash_thread);
}

/* ---- library threads get the stacks they were written for ----
 * Mesa creates its threads (zink's shader and pipeline compile queue, its
 * flush and cache threads) with pthread_create(..., NULL, ...), expecting
 * Linux's 8 MiB default stack. libounce's default is 128 KiB, which the
 * shader compilers (GLSL, NIR, NVK's NAK) overrun: the process is killed
 * with no report. The Makefile wraps pthread_create for the static
 * libraries; a thread without its own stack gets at least 8 MiB. */
#include <pthread.h>

#define LIB_THREAD_STACK (8u << 20)

int __real_pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);

typedef struct {
    void* (*start)(void*);
    void* arg;
} LibThread;

static void* lib_thread_entry(void* p) {
    LibThread lt = *(LibThread*)p;
    free(p);
    watch_thread_start((uintptr_t)lt.start);
    void* r = lt.start(lt.arg);
    watch_thread_exit();
    return r;
}

int __wrap_pthread_create(pthread_t* thread, const pthread_attr_t* attr, void* (*start)(void*), void* arg) {
    pthread_attr_t a;
    if (attr)
        a = *attr;
    else
        pthread_attr_init(&a);
    size_t size = 0;
    pthread_attr_getstacksize(&a, &size);
#ifdef OSRSNX_HOST
    void* own_stack = NULL;
    size_t own_size = 0;
    pthread_attr_getstack(&a, &own_stack, &own_size);
#else
    void* own_stack = a.stackaddr;
#endif
    if (!own_stack && size < LIB_THREAD_STACK) {
        pthread_attr_setstacksize(&a, LIB_THREAD_STACK);
        LOG_ONCE("pthread_create: library threads get %u MiB stacks (asked for %zu KiB)", LIB_THREAD_STACK >> 20,
                 size >> 10);
    }
    // Through an entry that registers the thread with the watchdog, so the
    // sampler and the flight recorder see Mesa's threads too.
    LibThread* lt = malloc(sizeof(*lt));
    int rc;
    if (lt) {
        lt->start = start;
        lt->arg = arg;
        rc = __real_pthread_create(thread, &a, lib_thread_entry, lt);
        if (rc)
            free(lt);
    } else {
        rc = __real_pthread_create(thread, &a, start, arg);
    }
    if (!attr)
        pthread_attr_destroy(&a);
    return rc;
}
