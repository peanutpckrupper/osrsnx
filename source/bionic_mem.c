/* SPDX-License-Identifier: MIT
 * osrsnx: memory mapping and malloc extras.
 *
 * A homebrew process cannot map memory at an address of its choice, so
 * mmap gives page-aligned heap memory: anonymous mappings are zeroed heap
 * pages; file mappings are private copies of the file's bytes. The engine
 * maps only anonymous read-write memory (MAP_PRIVATE|MAP_ANONYMOUS,
 * PROT_READ|PROT_WRITE).
 */
#include <errno.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

#define PAGE 0x1000UL

typedef struct Mapping {
    uintptr_t addr;
    size_t len;
    struct Mapping* next;
} Mapping;

static Mapping* g_maps;
static Mutex g_maps_lock;

static Mapping* map_find_locked(uintptr_t addr, Mapping*** link_out) {
    Mapping** link = &g_maps;
    for (Mapping* m = g_maps; m; link = &m->next, m = m->next) {
        if (m->addr == addr) {
            if (link_out)
                *link_out = link;
            return m;
        }
    }
    return NULL;
}

void* b_mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset) {
    if (len == 0) {
        errno = EINVAL;
        return B_MAP_FAILED;
    }
    if (flags & B_MAP_FIXED) {
        LOGE("mmap(%p, %zu, MAP_FIXED): fixed mappings are not supported", addr, len);
        errno = ENOMEM;
        return B_MAP_FAILED;
    }
    if (prot & B_PROT_EXEC) {
        LOGE("mmap(%zu, PROT_EXEC): executable mappings are not supported", len);
        errno = EACCES;
        return B_MAP_FAILED;
    }
    const size_t size = (len + PAGE - 1) & ~(PAGE - 1);
    void* mem = aligned_alloc(PAGE, size);
    if (!mem) {
        LOGE("mmap(%zu): out of memory", len);
        errno = ENOMEM;
        return B_MAP_FAILED;
    }
    memset(mem, 0, size);
    if (!(flags & B_MAP_ANONYMOUS)) {
        if ((flags & B_MAP_SHARED) && (prot & B_PROT_WRITE))
            LOGW("mmap(fd %d, MAP_SHARED, PROT_WRITE): writes will not reach the file", fd);
        extern off_t b_lseek(int, off_t, int);
        extern ssize_t b_read(int, void*, size_t);
        const off_t saved = b_lseek(fd, 0, SEEK_CUR);
        if (b_lseek(fd, offset, SEEK_SET) < 0) {
            free(mem);
            return B_MAP_FAILED;
        }
        size_t done = 0;
        while (done < len) {
            ssize_t n = b_read(fd, (uint8_t*)mem + done, len - done);
            if (n < 0) {
                free(mem);
                return B_MAP_FAILED;
            }
            if (n == 0)
                break;
            done += (size_t)n;
        }
        if (saved >= 0)
            b_lseek(fd, saved, SEEK_SET);
    }
    Mapping* m = malloc(sizeof(*m));
    m->addr = (uintptr_t)mem;
    m->len = size;
    mutexLock(&g_maps_lock);
    m->next = g_maps;
    g_maps = m;
    mutexUnlock(&g_maps_lock);
    return mem;
}

int b_munmap(void* addr, size_t len) {
    mutexLock(&g_maps_lock);
    Mapping** link;
    Mapping* m = map_find_locked((uintptr_t)addr, &link);
    if (!m) {
        mutexUnlock(&g_maps_lock);
        // A part of a mapping, or not one of ours: Linux would unmap the
        // pages; here they stay allocated until the whole mapping goes.
        LOGW("munmap(%p, %zu): not the start of a mapping; left in place", addr, len);
        return 0;
    }
    const size_t size = (len + PAGE - 1) & ~(PAGE - 1);
    if (size < m->len) {
        // The tail is released only with the rest of the mapping.
        mutexUnlock(&g_maps_lock);
        LOGW("munmap(%p, %zu): partial unmap of a %zu byte mapping; left in place", addr, len, m->len);
        return 0;
    }
    *link = m->next;
    mutexUnlock(&g_maps_lock);
    free((void*)m->addr);
    free(m);
    return 0;
}

void* b_mremap(void* old_addr, size_t old_len, size_t new_len, int flags, ...) {
    mutexLock(&g_maps_lock);
    Mapping* m = map_find_locked((uintptr_t)old_addr, NULL);
    mutexUnlock(&g_maps_lock);
    if (!m) {
        errno = EFAULT;
        return B_MAP_FAILED;
    }
    const size_t new_size = (new_len + PAGE - 1) & ~(PAGE - 1);
    if (new_size <= m->len)
        return old_addr;   // shrinking keeps the pages, as munmap does
    if (!(flags & B_MREMAP_MAYMOVE)) {
        errno = ENOMEM;
        return B_MAP_FAILED;
    }
    void* mem = aligned_alloc(PAGE, new_size);
    if (!mem) {
        errno = ENOMEM;
        return B_MAP_FAILED;
    }
    memcpy(mem, old_addr, old_len < m->len ? old_len : m->len);
    memset((uint8_t*)mem + m->len, 0, new_size - m->len);
    mutexLock(&g_maps_lock);
    free((void*)m->addr);
    m->addr = (uintptr_t)mem;
    m->len = new_size;
    mutexUnlock(&g_maps_lock);
    return mem;
}

int b_memfd_create(const char* name, unsigned flags) {
    LOGW("memfd_create(%s, 0x%x): not supported (ENOSYS)", name ? name : "-", flags);
    errno = 38; // ENOSYS
    return -1;
}

/* ---- malloc extras ---- */

/* ---- large allocations come back zeroed, as on Android ----
 * bionic's allocators (jemalloc, scudo) serve large blocks from fresh mmap'd
 * pages, which the kernel zeroes, and the engine depends on it: its renderer
 * object (about 16 MiB) holds a spinlock that it never initializes, so on
 * newlib's recycled heap the lock starts as leftover bytes and the game
 * thread waits on it forever (engine+0x5bc138). Blocks of LARGE_ZERO bytes
 * or more are zeroed here. */
#define LARGE_ZERO (128 * 1024)

size_t malloc_usable_size(void*);   // newlib declares it only for some feature settings

#ifdef OSRSNX_HOST
/* Host harness: glibc hands out fresh zero pages early on, which hides what
 * the console's recycled heap exposes. OSRSNX_HOST_POISON=1 fills the blocks
 * the console leaves alone with junk, as a recycled heap would. */
static int host_poison(void) {
    static int v = -1;
    if (v < 0) {
        const char* e = getenv("OSRSNX_HOST_POISON");
        v = e && *e == '1';
    }
    return v;
}
#define FILL_SMALL(p, n) do { if (host_poison()) memset((p), 0xA5, (n)); } while (0)
#else
#define FILL_SMALL(p, n) do { } while (0)
#endif

void* b_malloc(size_t size) {
    void* p = malloc(size);
    if (p && size >= LARGE_ZERO)
        memset(p, 0, size);
    else if (p)
        FILL_SMALL(p, size);
    return p;
}

void* b_memalign(size_t alignment, size_t size) {
    void* p = memalign(alignment, size);
    if (p && size >= LARGE_ZERO)
        memset(p, 0, size);
    else if (p)
        FILL_SMALL(p, size);
    return p;
}

void* b_realloc(void* old, size_t size) {
    const size_t before = old ? malloc_usable_size(old) : 0;
    void* p = realloc(old, size);
    if (p && size >= LARGE_ZERO && size > before)
        memset((uint8_t*)p + before, 0, size - before);
    else if (p && size > before)
        FILL_SMALL((uint8_t*)p + before, size - before);
    return p;
}

int b_posix_memalign(void** out, size_t alignment, size_t size) {
    if (alignment < sizeof(void*) || (alignment & (alignment - 1)))
        return EINVAL;
    void* p = b_memalign(alignment, size ? size : 1);
    if (!p)
        return ENOMEM;
    *out = p;
    return 0;
}

struct b_mallinfo b_mallinfo(void) {
    struct b_mallinfo mi;
    memset(&mi, 0, sizeof(mi));
    const u64 total = heapGetTotalSize();
    const u64 free_ = heapGetFreeSize();
    mi.arena = total;
    mi.fordblks = free_;
    mi.uordblks = total - free_;
    return mi;
}

void mem_init(void) {
    mutexInit(&g_maps_lock);
}
