/* SPDX-License-Identifier: MIT
 * osrsnx: the hang watchdog.
 *
 * Every shim that can block (pthread waits, mutexes, joins, poll, select,
 * reads of pipes, sleeps, the ALooper) marks the calling thread as waiting,
 * with the engine address that called it. A watchdog thread reports each
 * wait that lasts more than WAIT_REPORT_NS, and when the UI thread has been
 * stuck for STALL_REPORT_NS it writes every thread's state, so a black screen
 * leaves a log that names where each thread is. It also ends the program on
 * +, which still works while the UI thread is stuck inside the engine.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

#define MAX_SLOTS 192
#define TRACE_SLOTS 1024   // trace_tramp.S has as many trampolines
#define RING 32            // the last calls kept per thread
#define FLIGHT_PATH OSRSNX_DIR "/flight.txt"
#define WAIT_REPORT_NS  (3000000000ULL)
#define STALL_REPORT_NS (6000000000ULL)

typedef struct {
    u32 handle;
    u32 state;            // 1 running, 2 exited
    uintptr_t entry;      // the thread's start routine
    const char* wait;     // what it waits in, while since != 0
    uintptr_t caller;
    uintptr_t obj;
    uintptr_t detail;
    u64 since;
    int depth;
    u64 reported;         // the wait (since) already reported
    const char* jni_cls;
    const char* jni_name;
    u64 jni_time;
    u64 waits;            // waits begun, so a thread that loops shows progress
    // The flight recorder: the thread's last calls into osrsnx.
    struct {
        u32 idx;
        uintptr_t caller;
        u64 time;
    } ring[RING];
    u32 ring_pos;         // the next entry; entries before it are complete
    u64 calls;
    // The sampler: where the thread was when the watchdog last paused it.
    u64 smp_time;
    Result smp_rc;
    u64 smp_pc, smp_lr, smp_sp, smp_fp;
    uintptr_t smp_bt[12];
    u32 smp_nbt;
} Slot;

static Slot g_slots[MAX_SLOTS];
static int g_nslots;
static Mutex g_lock;
static __thread Slot* t_slot;
static Slot* g_main;
static Thread g_thread;
static volatile bool g_started;

static Slot* slot(void) {
    if (t_slot)
        return t_slot;
    mutexLock(&g_lock);
    Slot* s = NULL;
    if (g_nslots < MAX_SLOTS) {
        s = &g_slots[g_nslots];
        memset(s, 0, sizeof(*s));
        s->handle = threadGetCurHandle();
        s->state = 1;
        __atomic_store_n(&g_nslots, g_nslots + 1, __ATOMIC_RELEASE);
    }
    mutexUnlock(&g_lock);
    t_slot = s;
    return s;
}

void watch_wait_begin(const char* what, uintptr_t caller, uintptr_t obj, uintptr_t detail) {
    Slot* s = slot();
    if (!s || s->depth++)
        return;   // the outermost wait names the call the engine made
    s->wait = what;
    s->caller = caller;
    s->obj = obj;
    s->detail = detail;
    s->waits++;
    __atomic_store_n(&s->since, now_ns(), __ATOMIC_RELEASE);
}

void watch_wait_end(void) {
    Slot* s = t_slot;
    if (!s || !s->depth)
        return;
    if (--s->depth == 0)
        __atomic_store_n(&s->since, 0, __ATOMIC_RELEASE);
}

void watch_jni(const char* cls, const char* name) {
    Slot* s = slot();
    if (!s)
        return;
    s->jni_cls = cls;
    s->jni_name = name;
    s->jni_time = now_ns();
}

void watch_thread_start(uintptr_t entry) {
    Slot* s = slot();
    if (s)
        s->entry = entry;
}

void watch_thread_exit(void) {
    if (t_slot)
        t_slot->state = 2;
}

/* ---- the flight recorder ----
 * The kernel does not give this process its CPU exceptions on a retail
 * console: a crash ends it at once, and no handler runs. So every call from
 * the engine into osrsnx is recorded as it happens, and the watchdog writes
 * every thread's recent calls to flight.txt forty times a second. After a
 * crash, the file shows what each thread did last, to within 25 ms. */

extern char trace_tramps[];
static const char* g_trace_names[TRACE_SLOTS];
static void* g_trace_targets[TRACE_SLOTS];
static u32 g_trace_count;
static bool g_trace_off;
/// "debug" on the NetLoader command line: the flight recorder's trampolines
/// on every import and the 2 ms sampler. Both cost the game real time (the
/// trampolines alone were a large share of the render thread), so they are
/// off unless asked for.
bool g_watch_debug;

void* trace_wrap(const char* name, void* target) {
    if (!target || g_trace_off || g_trace_count >= TRACE_SLOTS)
        return target;
    // name points into the loader's heap copy of the image, which becomes
    // inaccessible once RO maps the image: keep a copy.
    const char* copy = strdup(name);
    if (!copy)
        return target;
    const u32 k = g_trace_count++;
    g_trace_names[k] = copy;
    g_trace_targets[k] = target;
    return trace_tramps + k * 8;   // each trampoline is two instructions
}

/// Called by every trampoline; returns the function to continue to.
void* trace_hit(u32 idx, uintptr_t caller) {
    Slot* s = t_slot ? t_slot : slot();
    if (s) {
        const u32 pos = s->ring_pos;
        s->ring[pos % RING].idx = idx;
        s->ring[pos % RING].caller = caller;
        s->ring[pos % RING].time = now_ns();
        __atomic_store_n(&s->ring_pos, pos + 1, __ATOMIC_RELEASE);
        s->calls++;
    }
    return g_trace_targets[idx];
}

void trace_init(void) {
    if (!g_watch_debug) {
        g_trace_off = true;
        LOGI("trace: the flight recorder is off (debug turns it on)");
        return;
    }
    FILE* f = fopen(OSRSNX_DIR "/notrace", "rb");
    if (f) {
        fclose(f);
        g_trace_off = true;
        LOGI("trace: " OSRSNX_DIR "/notrace is present; the flight recorder is off");
    }
}

/* ---- the sampler ----
 * The recorder sees only calls into osrsnx. To see where a thread is between
 * calls, the watchdog pauses each engine thread for a moment
 * (svcSetThreadActivity), reads its registers (svcGetThreadContext3) and the
 * chain of frame records on its stack, and lets it run again. The game's
 * syscall policy allows both (0x32 and 0x33); the loader's hints say so. */
static bool g_sampler;

static bool readable_u64x2(uintptr_t addr) {
    MemoryInfo mi;
    u32 pi;
    if (addr & 0xF || R_FAILED(svcQueryMemory(&mi, &pi, addr)))
        return false;
    return (mi.perm & Perm_R) && mi.type != MemType_Unmapped && addr + 16 <= mi.addr + mi.size;
}

static void sample_thread(Slot* s) {
    const Handle h = s->handle;
    Result rc = svcSetThreadActivity(h, ThreadActivity_Paused);
    if (R_SUCCEEDED(rc)) {
        ThreadContext ctx;
        rc = svcGetThreadContext3(&ctx, h);
        if (R_SUCCEEDED(rc)) {
            s->smp_pc = ctx.pc.x;
            s->smp_lr = ctx.lr;
            s->smp_sp = ctx.sp;
            s->smp_fp = ctx.fp;
            // Frame records: [fp] = caller's fp, [fp + 8] = return address.
            u32 n = 0;
            uintptr_t fp = ctx.fp;
            while (n < 12 && fp && readable_u64x2(fp)) {
                const uintptr_t next = ((const uintptr_t*)fp)[0];
                const uintptr_t ret = ((const uintptr_t*)fp)[1];
                if (!ret)
                    break;
                s->smp_bt[n++] = ret;
                if (next <= fp)
                    break;
                fp = next;
            }
            s->smp_nbt = n;
        }
        svcSetThreadActivity(h, ThreadActivity_Runnable);
    }
    s->smp_rc = rc;
    s->smp_time = now_ns();
}

/* The fast sampler: with the stream to the PC, every running engine thread
 * (one not parked in an osrsnx wait) is sampled every 2 ms and the sample is
 * sent at once, so the PC's last lines are within ~2 ms of a crash. A thread
 * is resumed before anything that could take a lock. */
static Thread g_fast;
static void fast_describe(char* out, size_t n, uintptr_t addr);
static bool peek64(uintptr_t addr, u64* out);

/* The watched lock: the renderer's "setup busy" spinlock that the game thread
 * waits on at engine+0x5bc138. Its address, from the spin loop:
 * *(engine+0x113e468) + 0x1f0 + 0xf07140. Every change is logged with a
 * sample of every running engine thread at that moment. */
static volatile uintptr_t g_lock_addr;   // from the spinning thread's x23 + 0x4a0

static u32 lock_read(bool* ok) {
    u64 w = 0;
    *ok = false;
    const uintptr_t a = g_lock_addr;
    if (!a)
        return 0;
    if (!peek64(a & ~7ull, &w))
        return 0;
    *ok = true;
    return (u32)(w >> ((a & 7) * 8));
}

static void fast_sample(Slot* s, u64 t0) {
    ThreadContext ctx;
    uintptr_t bt[6];
    u32 n = 0;
    if (R_FAILED(svcSetThreadActivity(s->handle, ThreadActivity_Paused)))
        return;
    Result rc = svcGetThreadContext3(&ctx, s->handle);
    if (R_SUCCEEDED(rc)) {
        MemoryInfo mi;
        u32 pi;
        uintptr_t fp = ctx.fp;
        if (fp && !(fp & 0xF) && R_SUCCEEDED(svcQueryMemory(&mi, &pi, fp)) && (mi.perm & Perm_R)) {
            const uintptr_t lo = mi.addr, hi = mi.addr + mi.size;
            while (n < 6 && fp >= lo && fp + 16 <= hi && !(fp & 0xF)) {
                const uintptr_t next = ((const uintptr_t*)fp)[0];
                bt[n++] = ((const uintptr_t*)fp)[1];
                if (next <= fp)
                    break;
                fp = next;
            }
        }
    }
    svcSetThreadActivity(s->handle, ThreadActivity_Runnable);
    if (R_FAILED(rc))
        return;
    if (g_engine.base && !g_lock_addr && ctx.pc.x >= g_engine.base + 0x5bc138 && ctx.pc.x <= g_engine.base + 0x5bc158) {
        const uintptr_t lock = ctx.cpu_gprs[23].x + 0x4a0;
        u64 w = 0;
        const bool ok = peek64(lock & ~7ull, &w);
        u64 p = 0;
        peek64(g_engine.base + 0x113e468, &p);
        log_write("lock", "game thread spins at engine+0x%lx: lock @0x%lx = %s0x%x, object x19 0x%lx, x0-chain P 0x%llx "
                          "(P+0x1f0 = 0x%llx)",
                  (unsigned long)(ctx.pc.x - g_engine.base), (unsigned long)lock, ok ? "" : "unreadable ",
                  ok ? (u32)(w >> ((lock & 7) * 8)) : 0, (unsigned long)ctx.cpu_gprs[19].x, (unsigned long long)p,
                  (unsigned long long)(p + 0x1f0));
        g_lock_addr = lock;
    }
    char line[512], a[48], b[48];
    fast_describe(a, sizeof(a), ctx.pc.x);
    fast_describe(b, sizeof(b), ctx.lr);
    const u64 us = (t0 - log_start_ns()) / 1000ULL;
    int k = snprintf(line, sizeof(line), "S %llu.%06llu %08x pc=%s lr=%s sp=%lx bt=",
                     (unsigned long long)(us / 1000000), (unsigned long long)(us % 1000000), s->handle, a, b,
                     (unsigned long)ctx.sp);
    for (u32 i = 0; i < n && k < (int)sizeof(line) - 50; i++) {
        fast_describe(a, sizeof(a), bt[i]);
        k += snprintf(line + k, sizeof(line) - k, "%s%s", i ? "," : "", a);
    }
    if (k > (int)sizeof(line) - 2)
        k = sizeof(line) - 2;
    line[k++] = '\n';
    netlog_push(line, (size_t)k);
}

static void fast_sampler(void* arg) {
    (void)arg;
    bool have_lock = false;
    u32 lock_last = 0;
    while (netlog_active()) {
        const u64 t0 = now_ns();
        const int n = __atomic_load_n(&g_nslots, __ATOMIC_ACQUIRE);
        bool ok;
        const u32 lv = lock_read(&ok);
        const bool changed = ok && (!have_lock || lv != lock_last);
        if (changed) {
            char line[128];
            const u64 us = (t0 - log_start_ns()) / 1000ULL;
            int k = snprintf(line, sizeof(line), "L %llu.%06llu lock %u -> %u\n", (unsigned long long)(us / 1000000),
                             (unsigned long long)(us % 1000000), have_lock ? lock_last : 0xffffffffu, lv);
            netlog_push(line, (size_t)k);
            log_write("lock", "renderer setup lock %u -> %u", have_lock ? lock_last : 0xffffffffu, lv);
            have_lock = true;
            lock_last = lv;
        }
        for (int i = 0; i < n; i++) {
            Slot* s = &g_slots[i];
            // On a lock change, every live thread, waiting or not.
            if (s->state == 1 && (changed || !__atomic_load_n(&s->since, __ATOMIC_ACQUIRE)))
                fast_sample(s, t0);
        }
        svcSleepThread(2000000ULL);
    }
}

static void sample_all(void) {
    const int n = __atomic_load_n(&g_nslots, __ATOMIC_ACQUIRE);
    for (int i = 0; i < n; i++)
        if (g_slots[i].state == 1)
            sample_thread(&g_slots[i]);
}

#define FLIGHT_BYTES (96 * 1024)
static char g_flight[FLIGHT_BYTES];
static FsFile g_flight_file;
static bool g_flight_open;
static size_t g_flight_last;   // bytes the previous snapshot wrote
static Mutex g_flight_lock;

/// "engine+0x1234" or "osrsnx+0x1234" by arithmetic alone: the recorder
/// reads nothing but its own slots.
extern char __start__[];
extern char __end__[];
static void fast_describe(char* out, size_t n, uintptr_t addr) {
    if (g_engine.base && addr >= g_engine.base && addr < g_engine.base + g_engine.size)
        snprintf(out, n, "engine+0x%lx", (unsigned long)(addr - g_engine.base));
    else if (addr >= (uintptr_t)__start__ && addr < (uintptr_t)__end__)
        snprintf(out, n, "osrsnx+0x%lx", (unsigned long)(addr - (uintptr_t)__start__));
    else
        snprintf(out, n, "0x%lx", (unsigned long)addr);
}

/// "1.234" for a duration in ns, without floating point.
static void fmt_secs(char* out, size_t n, u64 ns) {
    if (ns > (1ULL << 62))   // an event stamped after the snapshot began
        ns = 0;
    const u64 ms = ns / 1000000ULL;
    snprintf(out, n, "%llu.%03llu", (unsigned long long)(ms / 1000), (unsigned long long)(ms % 1000));
}

/// Opens flight.txt once (FS directly, no stdio); later snapshots overwrite it in place.
static bool flight_open(void) {
    if (g_flight_open)
        return true;
    FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc");
    if (!fs) {
        LOGE("flight: no sdmc filesystem");
        return false;
    }
    const char* path = FLIGHT_PATH + 5;   // without "sdmc:"
    fsFsDeleteFile(fs, path);
    Result rc = fsFsCreateFile(fs, path, 0, 0);
    if (R_SUCCEEDED(rc))
        rc = fsFsOpenFile(fs, path, FsOpenMode_Write | FsOpenMode_Append, &g_flight_file);
    if (R_FAILED(rc)) {
        LOGE("flight: cannot open %s: 0x%x", FLIGHT_PATH, rc);
        return false;
    }
    g_flight_open = true;
    return true;
}

static void flight_write(u64 seq) {
    const bool crumbs = seq == 1;   // the watchdog's first: every step in the log
#define CRUMB(...) do { if (crumbs) LOGI("flight: " __VA_ARGS__); } while (0)
    CRUMB("watchdog snapshot: start");
    mutexLock(&g_flight_lock);
    if (!flight_open()) {
        g_trace_off = true;
        mutexUnlock(&g_flight_lock);
        return;
    }
    const u64 now = now_ns();
    size_t n = 0;
    char t[32], d[160], entry[160];
#define OUT(...) do { if (n < FLIGHT_BYTES) n += snprintf(g_flight + n, FLIGHT_BYTES - n, __VA_ARGS__); } while (0)
    fmt_secs(t, sizeof(t), now - log_start_ns());
    OUT("osrsnx flight recorder, snapshot %llu at %s s (the log's clock); %u engine imports traced\n\n",
        (unsigned long long)seq, t, g_trace_count);
    const int ns = __atomic_load_n(&g_nslots, __ATOMIC_ACQUIRE);
    for (int i = 0; i < ns && n < FLIGHT_BYTES; i++) {
        const Slot* s = &g_slots[i];
        CRUMB("thread %d of %d: %08x", i + 1, ns, s->handle);
        strcpy(entry, "main");
        if (s->entry)
            fast_describe(entry, sizeof(entry), s->entry);
        OUT("thread %08x (%s)%s, %llu calls\n", s->handle, entry, s->state == 2 ? " exited" : "",
            (unsigned long long)s->calls);
        const u64 since = __atomic_load_n(&s->since, __ATOMIC_ACQUIRE);
        if (since) {
            fast_describe(d, sizeof(d), s->caller);
            fmt_secs(t, sizeof(t), now - since);
            OUT("  waiting %s s in %s(0x%lx, 0x%lx) from %s\n", t, s->wait, (unsigned long)s->obj,
                (unsigned long)s->detail, d);
        }
        if (s->smp_time) {
            char pc[64], lr[64];
            fast_describe(pc, sizeof(pc), s->smp_pc);
            fast_describe(lr, sizeof(lr), s->smp_lr);
            fmt_secs(t, sizeof(t), now - s->smp_time);
            if (R_FAILED(s->smp_rc))
                OUT("  sample %s s ago failed: 0x%x\n", t, s->smp_rc);
            else {
                OUT("  sample %s s ago: pc %s  lr %s  sp 0x%lx\n", t, pc, lr, (unsigned long)s->smp_sp);
                for (u32 k = 0; k < s->smp_nbt; k++) {
                    fast_describe(d, sizeof(d), s->smp_bt[k]);
                    OUT("    #%02u %s\n", k, d);
                }
            }
        }
        if (s->jni_name) {
            CRUMB("  jni %p %p", (void*)s->jni_cls, (void*)s->jni_name);
            fmt_secs(t, sizeof(t), now - s->jni_time);
            OUT("  last JNI %s.%s %s s ago\n", s->jni_cls, s->jni_name, t);
        }
        const u32 pos = __atomic_load_n(&s->ring_pos, __ATOMIC_ACQUIRE);
        for (u32 j = 0; j < RING && j < pos; j++) {
            const u32 e = (pos - 1 - j) % RING;
            const u32 idx = s->ring[e].idx;
            CRUMB("  call %u: import %u from 0x%lx", j, idx, (unsigned long)s->ring[e].caller);
            fast_describe(d, sizeof(d), s->ring[e].caller);
            fmt_secs(t, sizeof(t), now - s->ring[e].time);
            const char* nm = idx < g_trace_count && g_trace_names[idx] ? g_trace_names[idx] : "?";
            OUT("  %8s s ago  %-28s from %s\n", t, nm, d);
        }
    }
#undef OUT
    if (n > FLIGHT_BYTES)
        n = FLIGHT_BYTES;
    // Blank out what is left of a longer previous snapshot.
    size_t len = n;
    if (g_flight_last > len) {
        memset(g_flight + len, ' ', g_flight_last - len);
        len = g_flight_last;
    }
    CRUMB("writing %zu bytes", len);
    Result rc = fsFileWrite(&g_flight_file, 0, g_flight, len, FsWriteOption_Flush);
    if (R_FAILED(rc)) {
        LOGE("flight: write failed: 0x%x; the recorder stops", rc);
        g_trace_off = true;
    }
    g_flight_last = n;
    if (netlog_active() && seq % 4 == 0) {
        static const char begin[] = "\x1e" "FLIGHT-BEGIN\n", end[] = "\n\x1e" "FLIGHT-END\n";
        netlog_push(begin, sizeof(begin) - 1);
        netlog_push(g_flight, n);
        netlog_push(end, sizeof(end) - 1);
    }
    mutexUnlock(&g_flight_lock);
    CRUMB("watchdog snapshot: done");
#undef CRUMB
}

/// The first snapshot, on the calling thread, with each step in the log.
void flight_first(void) {
    if (g_trace_off)
        return;
    LOGI("flight: writing the first snapshot to " FLIGHT_PATH);
    flight_write(0);
    LOGI("flight: first snapshot written (%zu bytes)%s", g_flight_last, g_trace_off ? "; the recorder is off" : "");
}

static void report(const Slot* s, u64 now, const char* why) {
    char entry[160] = "main", caller[160], jni[256] = "none";
    if (s->entry)
        addr_describe(entry, sizeof(entry), s->entry);
    if (s->jni_name)
    {
        char t[32];
        fmt_secs(t, sizeof(t), now - s->jni_time);
        snprintf(jni, sizeof(jni), "%s.%s %s s ago", s->jni_cls, s->jni_name, t);
    }
    const u64 since = __atomic_load_n(&s->since, __ATOMIC_ACQUIRE);
    if (s->state == 2) {
        log_write("watch", "%s thread %08x (%s): exited", why, s->handle, entry);
    } else if (since) {
        addr_describe(caller, sizeof(caller), s->caller);
        char t[32];
        fmt_secs(t, sizeof(t), now - since);
        log_write("watch", "%s thread %08x (%s): blocked %s s in %s(0x%lx, 0x%lx) called from %s; last JNI %s", why,
                  s->handle, entry, t, s->wait, (unsigned long)s->obj,
                  (unsigned long)s->detail, caller, jni);
    } else {
        log_write("watch", "%s thread %08x (%s): running (%llu waits so far); last JNI %s", why, s->handle, entry,
                  (unsigned long long)s->waits, jni);
    }
}

/* ---- engine state probe ----
 * Reads chosen engine globals when the UI thread is reported stuck, every
 * read checked first. Offsets are from the engine's disassembly:
 *   *(engine+0xa9ee58) -> G; *G -> O; O+0x1b0 -> the GL command pool
 *   pool+0x23 multithreaded flag, pool+0xa8 owner thread id,
 *   pool+0x1080 work source, pool+0x1098/0x10a0 queued commands (0xc0 each)
 *   *(engine+0xaa2d40) -> the "main thread" id that engine+0xa56828 checks */
static bool peek64(uintptr_t addr, u64* out) {
    MemoryInfo mi;
    u32 pi;
    if (!addr || (addr & 7) || R_FAILED(svcQueryMemory(&mi, &pi, addr)) || !(mi.perm & Perm_R) ||
        addr + 8 > mi.addr + mi.size)
        return false;
    *out = *(const volatile u64*)addr;
    return true;
}

static void probe_engine(void) {
    if (!g_engine.base)
        return;
    const uintptr_t b = g_engine.base;
    u64 g = 0, o = 0, pool = 0, v = 0;
    if (!peek64(b + 0xa9ee58, &g) || !peek64(g, &o) || !peek64(o + 0x1b0, &pool) || !pool) {
        log_write("probe", "GL pool not reachable (G 0x%llx O 0x%llx pool 0x%llx)", (unsigned long long)g,
                  (unsigned long long)o, (unsigned long long)pool);
        return;
    }
    u64 w20 = 0, owner = 0, src = 0, ptl = 0, qb = 0, qe = 0, mainref = 0, mainid = 0;
    peek64(pool + 0x20, &w20);
    peek64(pool + 0xa8, &owner);
    peek64(pool + 0x1080, &src);
    peek64(pool + 0x1088, &ptl);
    peek64(pool + 0x1098, &qb);
    peek64(pool + 0x10a0, &qe);
    if (peek64(b + 0xaa2d40, &mainref))
        peek64(mainref, &mainid);
    log_write("probe", "GL pool 0x%llx: flags@0x20 %016llx (byte 0x23 = %u), owner tid 0x%llx, work source 0x%llx, "
                       "per-thread list 0x%llx, queued commands %lld, 'main' tid 0x%llx",
              (unsigned long long)pool, (unsigned long long)w20, (unsigned)((w20 >> 24) & 0xff),
              (unsigned long long)owner, (unsigned long long)src, (unsigned long long)ptl,
              qe >= qb ? (long long)((qe - qb) / 0xc0) : -1LL, (unsigned long long)mainid);
    (void)v;
}

static void __attribute__((noreturn)) quit_now(void) {
    LOGI("watch: + pressed, exiting");
    log_close();
    svcExitProcess();
    __builtin_unreachable();
}

static void watchdog(void* arg) {
    (void)arg;
    PadState pad;
    padInitializeDefault(&pad);
    u64 stall_reported = 0;
    LOGI("watch: watchdog thread running");
    for (int tick = 0;; tick++) {
        // 25 ms: the snapshot after a crash is at most that old.
        svcSleepThread(25000000ULL);
        if (tick == 0)
            LOGI("watch: first tick");
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus)
            quit_now();
        if (g_sampler)
            sample_all();
        if (!g_trace_off)
            flight_write((u64)tick + 1);
        if (tick % 40)
            continue;
        const u64 now = now_ns();
        if (tick == 40 * 5 || tick == 40 * 15)
            probe_engine();
        const int n = __atomic_load_n(&g_nslots, __ATOMIC_ACQUIRE);
        for (int i = 0; i < n; i++) {
            Slot* s = &g_slots[i];
            const u64 since = __atomic_load_n(&s->since, __ATOMIC_ACQUIRE);
            if (since && now - since > WAIT_REPORT_NS && s->reported != since) {
                s->reported = since;
                report(s, now, "long wait:");
            }
        }
        const u64 main_since = g_main ? __atomic_load_n(&g_main->since, __ATOMIC_ACQUIRE) : 0;
        if (main_since && now - main_since > STALL_REPORT_NS && stall_reported != main_since) {
            stall_reported = main_since;
            log_write("watch", "the UI thread is stuck; every thread:");
            probe_engine();
            for (int i = 0; i < n; i++)
                report(&g_slots[i], now, " ");
            log_flush();
        }
    }
}

/// Names the thread a handle belongs to, for a crash report.
void watch_describe_handle(u32 handle) {
    const int n = __atomic_load_n(&g_nslots, __ATOMIC_ACQUIRE);
    const u64 now = now_ns();
    for (int i = 0; i < n; i++)
        if (g_slots[i].handle == handle) {
            report(&g_slots[i], now, "lock owner:");
            return;
        }
    log_write("watch", "lock owner: handle %08x is no thread osrsnx knows (not created through it, or overwritten)",
              handle);
}

/// Every known thread's state, from a dying thread.
void watch_dump_threads(const char* why) {
    const int n = __atomic_load_n(&g_nslots, __ATOMIC_ACQUIRE);
    const u64 now = now_ns();
    log_write("watch", "%s: every thread:", why);
    for (int i = 0; i < n; i++)
        report(&g_slots[i], now, " ");
}

void watch_init(void) {
    mutexInit(&g_lock);
    mutexInit(&g_flight_lock);
    g_main = slot();
}

void watch_start(void) {
    if (g_started)
        return;
    g_sampler = envIsSyscallHinted(0x32) && envIsSyscallHinted(0x33);
    LOGI("watch: thread sampler %s", g_sampler ? "on (svcSetThreadActivity, svcGetThreadContext3)"
                                               : "off: the loader does not hint syscalls 0x32/0x33");
    // Above the engine's threads (0x2C), so it runs even if they spin.
    flight_first();
    if (g_sampler && netlog_active() && g_watch_debug) {
        if (R_SUCCEEDED(threadCreate(&g_fast, fast_sampler, NULL, NULL, 0x10000, 0x2B, -2)) &&
            R_SUCCEEDED(threadStart(&g_fast)))
            LOGI("watch: fast sampler on: running threads every 2 ms, streamed to the PC");
    }
    Result rc = threadCreate(&g_thread, watchdog, NULL, NULL, 0x40000, 0x2B, -2);
    if (R_SUCCEEDED(rc))
        rc = threadStart(&g_thread);
    if (R_FAILED(rc))
        LOGE("watch: cannot start the watchdog: 0x%x", rc);
    else
        g_started = true;
}
