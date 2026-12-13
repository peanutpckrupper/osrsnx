/* SPDX-License-Identifier: MIT
 * osrsnx: pthreads, in bionic's object sizes, on libnx's kernel primitives.
 *
 * The engine allocates its mutexes, condition variables and so on with
 * bionic's sizes and initializes many statically (all zeros, or
 * PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP, 0x4000 in the first word), so
 * every object here fits bionic's size and works from those initial values.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

#define B_EBUSY 16
#define B_EDEADLK 35
#define B_ETIMEDOUT 110
#define B_EAGAIN 11
#define B_EINVAL 22
#define B_EPERM 1

/* ------------------------------------------------------------------ */
/* Threads                                                             */
/* ------------------------------------------------------------------ */

#define MAX_KEYS 256
// bionic's default is 1 MiB, sized for Android's GL drivers. Here the engine's
// threads run Mesa's shader compilers (glCompileShader, glLinkProgram), which
// are written for Linux's 8 MiB.
#define DEFAULT_STACK (8 * 1024 * 1024)

typedef struct PThread {
    Thread thread;           // libnx thread (unused for threads osrsnx did not create)
    void* (*start)(void*);
    void* arg;
    void* result;
    bool created;            // created by pthread_create
    bool detached;
    bool exited;
    void* keys[MAX_KEYS];
    struct PThread* next_zombie;
} PThread;

typedef struct {
    bool used;
    void (*dtor)(void*);
} Key;

static __thread PThread* t_self;
static PThread g_main_thread;
static Key g_keys[MAX_KEYS];
static Mutex g_keys_lock;
static Mutex g_zombie_lock;
static PThread* g_zombies;    // exited detached threads whose libnx thread is not yet closed

/// The record of the calling thread, made when a thread osrsnx did not
/// create (the main thread, a libnx thread) first needs one.
static PThread* self(void) {
    PThread* t = t_self;
    if (!t) {
        // Freed never: such threads are few (libnx threads of osrsnx itself).
        t = calloc(1, sizeof(*t));
        t_self = t;
    }
    return t;
}

typedef struct {
    void (*fn)(void*);
    void* obj;
    void* dso;
} ThreadAtExit;
static __thread ThreadAtExit* t_atexit;
static __thread size_t t_atexit_count;

int b___cxa_thread_atexit_impl(void (*fn)(void*), void* obj, void* dso) {
    ThreadAtExit* n = realloc(t_atexit, (t_atexit_count + 1) * sizeof(*n));
    if (!n)
        return -1;
    t_atexit = n;
    t_atexit[t_atexit_count++] = (ThreadAtExit){fn, obj, dso};
    return 0;
}

static void run_thread_exit(PThread* t) {
    // C++ thread_local destructors, in reverse order of registration.
    while (t_atexit_count) {
        ThreadAtExit e = t_atexit[--t_atexit_count];
        e.fn(e.obj);
    }
    free(t_atexit);
    t_atexit = NULL;
    // Key destructors, up to four rounds as POSIX requires at least.
    for (int round = 0; round < 4; round++) {
        bool any = false;
        for (int k = 0; k < MAX_KEYS; k++) {
            void* v = t->keys[k];
            if (!v || !g_keys[k].used || !g_keys[k].dtor)
                continue;
            t->keys[k] = NULL;
            g_keys[k].dtor(v);
            any = true;
        }
        if (!any)
            break;
    }
}

static void reap_zombies(void) {
    mutexLock(&g_zombie_lock);
    PThread* list = g_zombies;
    g_zombies = NULL;
    mutexUnlock(&g_zombie_lock);
    while (list) {
        PThread* next = list->next_zombie;
        threadWaitForExit(&list->thread);
        threadClose(&list->thread);
        free(list);
        list = next;
    }
}

/* ---- bionic's thread pointer ----
 * The engine was built for bionic, whose TPIDR_EL0 points at a per-thread
 * TLS block. Every function with a stack buffer reads its stack canary
 * from TLS slot 5 (TPIDR_EL0 + 0x28) on entry and checks it on return: 873
 * such reads in the engine. Horizon leaves TPIDR_EL0 to the program, and
 * libounce does not set it, so each thread gets a block of its own here:
 * slot 0 points at the block (bionic's TLS_SLOT_SELF), slot 5 holds the
 * process's canary. osrsnx itself is built with -mtp=soft and does not use
 * the register. */
#define BIONIC_TLS_SLOTS 16
static uintptr_t g_canary;

#ifdef OSRSNX_HOST
int host_tls_check(void);
void bionic_tls_setup(const char* who) {
    if (!host_tls_check()) {
        LOGE("bionic TLS (host): tp+0x28 is not the reserved canary slot (%s)", who);
        abort();
    }
}
static void bionic_tls_setup_console(const char* who) {
#else
void bionic_tls_setup(const char* who) {
#endif
    uintptr_t old;
    __asm__ volatile("mrs %0, tpidr_el0" : "=r"(old));
    if (!g_canary) {
        u64 r = 0;
        svcGetInfo(&r, InfoType_RandomEntropy, INVALID_HANDLE, 0);
        g_canary = (uintptr_t)(r ^ armGetSystemTick()) & ~(uintptr_t)0xff;   // bionic keeps a zero low byte
    }
    uintptr_t* tls = calloc(BIONIC_TLS_SLOTS, sizeof(uintptr_t));
    if (!tls) {
        LOGE("bionic TLS: out of memory for %s", who);
        return;
    }
    tls[0] = (uintptr_t)tls;
    tls[5] = g_canary;
    __asm__ volatile("msr tpidr_el0, %0" : : "r"(tls));
    static int logged;
    if (logged < 8) {
        logged++;
        LOGI("bionic TLS: %s (thread %08x) had TPIDR_EL0 0x%lx; now a TLS block of its own", who,
             (unsigned)threadGetCurHandle(), (unsigned long)old);
    }
}

static void thread_entry(void* arg) {
    PThread* t = arg;
    t_self = t;
    bionic_tls_setup("engine thread");
    watch_thread_start((uintptr_t)t->start);
    t->result = t->start(t->arg);
    run_thread_exit(t);
    watch_thread_exit();
    t->exited = true;
    if (t->detached) {
        mutexLock(&g_zombie_lock);
        t->next_zombie = g_zombies;
        g_zombies = t;
        mutexUnlock(&g_zombie_lock);
    }
}

int b_pthread_attr_init(b_pthread_attr_t* a) {
    memset(a, 0, sizeof(*a));
    a->stack_size = DEFAULT_STACK;
    return 0;
}

int b_pthread_attr_setdetachstate(b_pthread_attr_t* a, int state) {
    if (state != B_PTHREAD_CREATE_JOINABLE && state != B_PTHREAD_CREATE_DETACHED)
        return B_EINVAL;
    a->flags = (a->flags & ~1u) | (state == B_PTHREAD_CREATE_DETACHED ? 1u : 0u);
    return 0;
}

/// The next core for a new thread: Horizon keeps a thread on the core it
/// was created for, so the engine's threads are spread over the cores the
/// process may use, in turn.
static int next_core(void) {
    static u64 mask;
    static uint32_t counter;
    if (!mask && (R_FAILED(svcGetInfo(&mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)) || !mask))
        return -2;
    const int n = __builtin_popcountll(mask);
    int pick = (int)(__atomic_fetch_add(&counter, 1, __ATOMIC_RELAXED) % (uint32_t)n);
    for (int core = 0; core < 64; core++) {
        if (!(mask & (1ULL << core)))
            continue;
        if (pick-- == 0)
            return core;
    }
    return -2;
}

int b_pthread_create(b_pthread_t* out, const b_pthread_attr_t* attr, void* (*start)(void*), void* arg) {
    reap_zombies();
    PThread* t = calloc(1, sizeof(*t));
    if (!t)
        return B_EAGAIN;
    t->start = start;
    t->arg = arg;
    t->created = true;
    t->detached = attr && (attr->flags & 1u);
    size_t stack = attr && attr->stack_size ? attr->stack_size : DEFAULT_STACK;
    if (stack < 0x10000)
        stack = 0x10000;
    stack = (stack + 0xFFF) & ~(size_t)0xFFF;
    char where[96];
    addr_describe(where, sizeof(where), (uintptr_t)start);
    LOGI("pthread_create: engine thread at %s, stack %zu KiB%s", where, stack >> 10,
         attr && attr->stack_size ? " (asked for)" : " (default)");
    // Priority 0x2C, as the main thread.
    const int core = next_core();
    Result rc = threadCreate(&t->thread, thread_entry, t, NULL, stack, 0x2C, core);
    if (R_FAILED(rc) && core != -2)
        rc = threadCreate(&t->thread, thread_entry, t, NULL, stack, 0x2C, -2);
    if (R_SUCCEEDED(rc))
        rc = threadStart(&t->thread);
    if (R_FAILED(rc)) {
        LOGE("pthread_create: threadCreate/threadStart failed: 0x%x (stack %zu)", rc, stack);
        threadClose(&t->thread);
        free(t);
        return B_EAGAIN;
    }
    *out = (b_pthread_t)(uintptr_t)t;
    return 0;
}

int b_pthread_join(b_pthread_t th, void** result) {
    PThread* t = (PThread*)(uintptr_t)th;
    if (!t || !t->created || t->detached)
        return B_EINVAL;
    if (t == t_self)
        return B_EDEADLK;
    WATCH_WAIT("pthread_join", t, t->thread.handle);
    threadWaitForExit(&t->thread);
    threadClose(&t->thread);
    if (result)
        *result = t->result;
    free(t);
    return 0;
}

int b_pthread_detach(b_pthread_t th) {
    PThread* t = (PThread*)(uintptr_t)th;
    if (!t || !t->created || t->detached)
        return B_EINVAL;
    mutexLock(&g_zombie_lock);
    t->detached = true;
    const bool exited = t->exited;
    if (exited) {
        t->next_zombie = g_zombies;
        g_zombies = t;
    }
    mutexUnlock(&g_zombie_lock);
    return 0;
}

b_pthread_t b_pthread_self(void) {
    return (b_pthread_t)(uintptr_t)self();
}

/* ---- keys ---- */

int b_pthread_key_create(b_pthread_key_t* key, void (*dtor)(void*)) {
    mutexLock(&g_keys_lock);
    for (int k = 0; k < MAX_KEYS; k++) {
        if (!g_keys[k].used) {
            g_keys[k].used = true;
            g_keys[k].dtor = dtor;
            mutexUnlock(&g_keys_lock);
            *key = k;
            return 0;
        }
    }
    mutexUnlock(&g_keys_lock);
    LOGE("pthread_key_create: all %d keys are in use", MAX_KEYS);
    return B_EAGAIN;
}

int b_pthread_key_delete(b_pthread_key_t key) {
    if (key < 0 || key >= MAX_KEYS)
        return B_EINVAL;
    mutexLock(&g_keys_lock);
    g_keys[key].used = false;
    g_keys[key].dtor = NULL;
    mutexUnlock(&g_keys_lock);
    return 0;
}

void* b_pthread_getspecific(b_pthread_key_t key) {
    if (key < 0 || key >= MAX_KEYS)
        return NULL;
    return self()->keys[key];
}

int b_pthread_setspecific(b_pthread_key_t key, const void* value) {
    if (key < 0 || key >= MAX_KEYS || !g_keys[key].used)
        return B_EINVAL;
    self()->keys[key] = (void*)value;
    return 0;
}

/* ---- once ---- */

static RMutex g_once_lock;

int b_pthread_once(b_pthread_once_t* once, void (*fn)(void)) {
    // 0: not run, 1: running, 2: done.
    if (__atomic_load_n(once, __ATOMIC_ACQUIRE) == 2)
        return 0;
    rmutexLock(&g_once_lock);
    if (*once == 0) {
        *once = 1;
        fn();
        __atomic_store_n(once, 2, __ATOMIC_RELEASE);
    }
    rmutexUnlock(&g_once_lock);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Mutexes                                                             */
/* ------------------------------------------------------------------ */

/* Layout inside bionic's 40 bytes. word0 keeps bionic's type bits (type in
 * bits 14-15), as the static initializers set them. */
typedef struct {
    int32_t bionic_state;
    Mutex lock;
    uint32_t owner;       // thread handle of the holder, 0 when free
    uint32_t count;       // recursion depth
} BMutex;
_Static_assert(sizeof(BMutex) <= sizeof(b_pthread_mutex_t), "mutex fits bionic's size");

static inline int mutex_type(const BMutex* m) {
    return (m->bionic_state >> 14) & 3;
}

int b_pthread_mutexattr_init(b_pthread_mutexattr_t* a) {
    *a = B_PTHREAD_MUTEX_NORMAL;
    return 0;
}

int b_pthread_mutexattr_destroy(b_pthread_mutexattr_t* a) {
    (void)a;
    return 0;
}

int b_pthread_mutexattr_settype(b_pthread_mutexattr_t* a, int type) {
    if (type < 0 || type > 2)
        return B_EINVAL;
    *a = type;
    return 0;
}

int b_pthread_mutex_init(b_pthread_mutex_t* bm, const b_pthread_mutexattr_t* attr) {
    memset(bm, 0, sizeof(*bm));
    BMutex* m = (BMutex*)bm;
    const int type = attr ? (int)(*attr & 3) : B_PTHREAD_MUTEX_NORMAL;
    m->bionic_state = (type & 3) << 14;
    return 0;
}

int b_pthread_mutex_destroy(b_pthread_mutex_t* bm) {
    BMutex* m = (BMutex*)bm;
    return m->owner ? B_EBUSY : 0;
}

int b_pthread_mutex_lock(b_pthread_mutex_t* bm) {
    BMutex* m = (BMutex*)bm;
    const uint32_t me = threadGetCurHandle();
    if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) == me) {
        const int type = mutex_type(m);
        if (type == B_PTHREAD_MUTEX_RECURSIVE) {
            m->count++;
            return 0;
        }
        if (type == B_PTHREAD_MUTEX_ERRORCHECK)
            return B_EDEADLK;
        fatal("pthread_mutex_lock: thread %08x relocked a normal mutex at %p it holds", me, (void*)bm);
    }
    if (!mutexTryLock(&m->lock)) {
        // Contended: detail is the handle of the thread that holds it.
        watch_wait_begin("pthread_mutex_lock", (uintptr_t)__builtin_return_address(0), (uintptr_t)bm,
                         __atomic_load_n(&m->owner, __ATOMIC_RELAXED));
        mutexLock(&m->lock);
        watch_wait_end();
    }
    __atomic_store_n(&m->owner, me, __ATOMIC_RELAXED);
    m->count = 1;
    return 0;
}

int b_pthread_mutex_trylock(b_pthread_mutex_t* bm) {
    BMutex* m = (BMutex*)bm;
    const uint32_t me = threadGetCurHandle();
    if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) == me) {
        if (mutex_type(m) == B_PTHREAD_MUTEX_RECURSIVE) {
            m->count++;
            return 0;
        }
        return B_EBUSY;
    }
    if (!mutexTryLock(&m->lock))
        return B_EBUSY;
    __atomic_store_n(&m->owner, me, __ATOMIC_RELAXED);
    m->count = 1;
    return 0;
}

int b_pthread_mutex_unlock(b_pthread_mutex_t* bm) {
    BMutex* m = (BMutex*)bm;
    if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) != threadGetCurHandle())
        return B_EPERM;
    if (--m->count)
        return 0;
    __atomic_store_n(&m->owner, 0, __ATOMIC_RELAXED);
    mutexUnlock(&m->lock);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Condition variables                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
    CondVar cv;
} BCond;
_Static_assert(sizeof(BCond) <= sizeof(b_pthread_cond_t), "cond fits bionic's size");

int b_pthread_cond_init(b_pthread_cond_t* bc, const b_pthread_condattr_t* attr) {
    (void)attr;
    memset(bc, 0, sizeof(*bc));
    return 0;
}

int b_pthread_cond_destroy(b_pthread_cond_t* bc) {
    (void)bc;
    return 0;
}

int b_pthread_cond_signal(b_pthread_cond_t* bc) {
    condvarWakeOne(&((BCond*)bc)->cv);
    return 0;
}

int b_pthread_cond_broadcast(b_pthread_cond_t* bc) {
    condvarWakeAll(&((BCond*)bc)->cv);
    return 0;
}

/// Waits with the mutex released fully, whatever its recursion depth.
static int cond_wait(BCond* c, BMutex* m, int64_t timeout_ns) {
    const uint32_t me = threadGetCurHandle();
    if (m->owner != me)
        return B_EPERM;
    const uint32_t depth = m->count;
    m->owner = 0;
    m->count = 0;
    Result rc = timeout_ns < 0 ? condvarWait(&c->cv, &m->lock)
                               : condvarWaitTimeout(&c->cv, &m->lock, (u64)timeout_ns);
    // condvarWait returns with m->lock held, timed out or not.
    m->owner = me;
    m->count = depth;
    if (R_FAILED(rc))
        return rc == KERNELRESULT(TimedOut) ? B_ETIMEDOUT : B_EINVAL;
    return 0;
}

int b_pthread_cond_wait(b_pthread_cond_t* bc, b_pthread_mutex_t* bm) {
    WATCH_WAIT("pthread_cond_wait", bc, bm);
    return cond_wait((BCond*)bc, (BMutex*)bm, -1);
}

int b_pthread_cond_timedwait(b_pthread_cond_t* bc, b_pthread_mutex_t* bm, const struct timespec* abstime) {
    WATCH_WAIT("pthread_cond_timedwait", bc, bm);
    // bionic's default clock for condition variables is CLOCK_REALTIME.
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    int64_t ns = (int64_t)(abstime->tv_sec - now.tv_sec) * 1000000000LL + (abstime->tv_nsec - now.tv_nsec);
    if (ns <= 0)
        ns = 0;
    int rc = cond_wait((BCond*)bc, (BMutex*)bm, ns);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Read-write locks                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    RwLock rw;
} BRwLock;
_Static_assert(sizeof(BRwLock) <= sizeof(b_pthread_rwlock_t), "rwlock fits bionic's size");

int b_pthread_rwlock_rdlock(b_pthread_rwlock_t* r) {
    rwlockReadLock(&((BRwLock*)r)->rw);
    return 0;
}

int b_pthread_rwlock_wrlock(b_pthread_rwlock_t* r) {
    rwlockWriteLock(&((BRwLock*)r)->rw);
    return 0;
}

int b_pthread_rwlock_unlock(b_pthread_rwlock_t* r) {
    RwLock* rw = &((BRwLock*)r)->rw;
    if (rwlockIsWriteLockHeldByCurrentThread(rw))
        rwlockWriteUnlock(rw);
    else
        rwlockReadUnlock(rw);
    return 0;
}

/* ------------------------------------------------------------------ */

void pthread_shim_init(void) {
    mutexInit(&g_keys_lock);
    mutexInit(&g_zombie_lock);
    rmutexInit(&g_once_lock);
    t_self = &g_main_thread;
}

/// The calling thread's libnx Thread, if osrsnx created it.
bool pthread_shim_is_engine_thread(void) {
    return t_self && t_self->created;
}
