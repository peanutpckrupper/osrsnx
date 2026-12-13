/* SPDX-License-Identifier: MIT
 * osrsnx: files on the SD card with POSIX open semantics.
 *
 * Linux lets a file be opened any number of times, each open with its own
 * offset and access mode. Horizon does not: while one handle may write a
 * file, opening it again fails (newlib reports EIO), and the engine opens its
 * cache files (main_file_cache.dat2, .idxN) for writing and then again for
 * reading. So every open of one path shares one Horizon handle, a backing,
 * opened for writing as soon as any open needs it; each open keeps its own
 * offset, access mode and flags, as an open file description does.
 *
 * Each backing also has a page cache, as Linux does. The engine writes its
 * game cache in 520-byte sectors; unbuffered, each was a Horizon IPC (and,
 * past the end of the file, a SetSize as well), and the first load crawled.
 * Reads and writes go to 64 KiB pages; dirty pages reach the SD card, sorted
 * and merged, on fsync, on the last close, when a file has too many, and from
 * a flusher thread every two seconds.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

#define PAGE_SHIFT 16
#define PAGE_SIZE ((int64_t)1 << PAGE_SHIFT)
#define MAX_PAGES 160        // per file: 10 MiB
#define DIRTY_FLUSH 96       // dirty pages that make a write flush
#define FLUSH_INTERVAL_NS 2000000000ULL

typedef struct Page {
    int64_t index;
    uint8_t* data;
    bool dirty;
    uint64_t used;           // LRU tick
} Page;

typedef struct Backing {
    struct Backing* next;
    char* path;
    int nfd;                 // the newlib descriptor
    bool writable;
    int refs;                // OpenFiles on it
    Mutex io;                // guards everything below and nfd's position
    int64_t size;            // the file's size as the engine sees it
    int64_t disk_size;       // its size on the SD card
    Page* pages[MAX_PAGES];  // sorted by index
    int npages;
    int ndirty;
    uint64_t tick;
} Backing;

struct OpenFile {
    Backing* b;
    int64_t pos;
    int flags;        // bionic access mode, O_APPEND, O_NONBLOCK
    int refs;         // descriptors sharing this open (dup)
};

static Backing* g_backings;
static Mutex g_backings_lock;

/// "a//b/./c" -> "a/b/c", so two spellings of one file share a backing.
static void normalize(const char* in, char* out, size_t n) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 1 < n; i++) {
        if (in[i] == '/' && o > 0 && out[o - 1] == '/')
            continue;
        if (in[i] == '.' && o > 0 && out[o - 1] == '/' && (in[i + 1] == '/' || in[i + 1] == 0)) {
            if (in[i + 1] == '/')
                i++;
            continue;
        }
        out[o++] = in[i];
    }
    out[o] = 0;
}

/* ---- the page cache; every function here runs under b->io ---- */

static bool disk_pwrite(Backing* b, const void* buf, size_t len, int64_t off) {
    if (lseek(b->nfd, (off_t)off, SEEK_SET) < 0)
        return false;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(b->nfd, (const uint8_t*)buf + done, len - done);
        if (n <= 0)
            return false;
        done += (size_t)n;
    }
    return true;
}

static ssize_t disk_pread(Backing* b, void* buf, size_t len, int64_t off) {
    if (lseek(b->nfd, (off_t)off, SEEK_SET) < 0)
        return -1;
    size_t done = 0;
    while (done < len) {
        ssize_t n = read(b->nfd, (uint8_t*)buf + done, len - done);
        if (n < 0)
            return -1;
        if (n == 0)
            break;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

/// One SetSize for everything written past the end, instead of one per write.
static int sync_size_locked(Backing* b) {
    if (b->size == b->disk_size)
        return 0;
    if (ftruncate(b->nfd, (off_t)b->size) != 0)
        return errno ? errno : EIO;
    b->disk_size = b->size;
    return 0;
}

#define RUN_PAGES 16         // pages merged into one write: 1 MiB
static uint8_t* g_run_buf;   // under g_run_lock
static Mutex g_run_lock;

/// Writes pages [i, j] (consecutive indices), clipped to the file's size.
static int write_run(Backing* b, int i, int j) {
    const int64_t off = b->pages[i]->index * PAGE_SIZE;
    if (off >= b->size)
        return 0;
    int64_t len = (int64_t)(j - i + 1) * PAGE_SIZE;
    if (off + len > b->size)
        len = b->size - off;
    bool ok;
    if (i == j) {
        ok = disk_pwrite(b, b->pages[i]->data, (size_t)len, off);
    } else {
        mutexLock(&g_run_lock);
        if (!g_run_buf)
            g_run_buf = malloc((size_t)(RUN_PAGES * PAGE_SIZE));
        if (!g_run_buf) {
            mutexUnlock(&g_run_lock);
            for (int k = i; k <= j; k++) {
                const int e = write_run(b, k, k);
                if (e)
                    return e;
            }
            return 0;
        }
        for (int k = i; k <= j; k++)
            memcpy(g_run_buf + (int64_t)(k - i) * PAGE_SIZE, b->pages[k]->data, (size_t)PAGE_SIZE);
        ok = disk_pwrite(b, g_run_buf, (size_t)len, off);
        mutexUnlock(&g_run_lock);
    }
    return ok ? 0 : (errno ? errno : EIO);
}

/// Writes every dirty page, sorted and merged into runs. 0, or an errno.
static int flush_locked(Backing* b) {
    if (!b->writable)
        return 0;
    int err = sync_size_locked(b);
    if (err)
        return err;
    for (int i = 0; i < b->npages;) {
        if (!b->pages[i]->dirty) {
            i++;
            continue;
        }
        int j = i;
        while (j + 1 < b->npages && j + 1 - i < RUN_PAGES && b->pages[j + 1]->dirty &&
               b->pages[j + 1]->index == b->pages[j]->index + 1)
            j++;
        err = write_run(b, i, j);
        if (err)
            return err;
        for (int k = i; k <= j; k++)
            b->pages[k]->dirty = false;
        b->ndirty -= j - i + 1;
        i = j + 1;
    }
    return 0;
}

static int find_slot(const Backing* b, int64_t index, bool* found) {
    int lo = 0, hi = b->npages;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (b->pages[mid]->index < index)
            lo = mid + 1;
        else
            hi = mid;
    }
    *found = lo < b->npages && b->pages[lo]->index == index;
    return lo;
}

static void drop_page(Backing* b, int slot) {
    Page* p = b->pages[slot];
    if (p->dirty)
        b->ndirty--;
    free(p->data);
    free(p);
    memmove(&b->pages[slot], &b->pages[slot + 1], (size_t)(b->npages - slot - 1) * sizeof(Page*));
    b->npages--;
}

/// The page holding index, loaded from the card unless whole says the caller
/// overwrites all of it. NULL with errno on failure.
static Page* get_page(Backing* b, int64_t index, bool whole) {
    bool found;
    int slot = find_slot(b, index, &found);
    if (found) {
        b->pages[slot]->used = ++b->tick;
        return b->pages[slot];
    }
    if (b->npages == MAX_PAGES) {
        // Evict the least recently used page; a dirty one needs a flush first.
        int victim = 0;
        for (int i = 1; i < b->npages; i++)
            if (b->pages[i]->used < b->pages[victim]->used)
                victim = i;
        if (b->pages[victim]->dirty) {
            // Only the victim goes to the card now; the rest wait for a flush.
            int e = sync_size_locked(b);
            if (!e)
                e = write_run(b, victim, victim);
            if (e) {
                errno = e;
                return NULL;
            }
            b->pages[victim]->dirty = false;
            b->ndirty--;
        }
        drop_page(b, victim);
        slot = find_slot(b, index, &found);
    }
    Page* p = calloc(1, sizeof(*p));
    uint8_t* data = p ? malloc((size_t)PAGE_SIZE) : NULL;
    if (!data) {
        free(p);
        errno = ENOMEM;
        return NULL;
    }
    p->data = data;
    p->index = index;
    const int64_t off = index * PAGE_SIZE;
    int64_t have = 0;
    if (!whole && off < b->disk_size) {
        const int64_t want = b->disk_size - off < PAGE_SIZE ? b->disk_size - off : PAGE_SIZE;
        const ssize_t n = disk_pread(b, data, (size_t)want, off);
        if (n < 0) {
            const int e = errno;
            free(data);
            free(p);
            errno = e;
            return NULL;
        }
        have = n;
    }
    memset(data + have, 0, (size_t)(PAGE_SIZE - have));
    memmove(&b->pages[slot + 1], &b->pages[slot], (size_t)(b->npages - slot) * sizeof(Page*));
    b->pages[slot] = p;
    b->npages++;
    p->used = ++b->tick;
    return p;
}

static ssize_t cache_read(Backing* b, void* buf, size_t count, int64_t off) {
    if (off >= b->size)
        return 0;
    if ((int64_t)count > b->size - off)
        count = (size_t)(b->size - off);
    size_t done = 0;
    while (done < count) {
        const int64_t at = off + (int64_t)done;
        Page* p = get_page(b, at >> PAGE_SHIFT, false);
        if (!p)
            return done ? (ssize_t)done : -1;
        const size_t in = (size_t)(at & (PAGE_SIZE - 1));
        size_t n = (size_t)PAGE_SIZE - in;
        if (n > count - done)
            n = count - done;
        memcpy((uint8_t*)buf + done, p->data + in, n);
        done += n;
    }
    return (ssize_t)done;
}

static ssize_t cache_write(Backing* b, const void* buf, size_t count, int64_t off) {
    size_t done = 0;
    while (done < count) {
        const int64_t at = off + (int64_t)done;
        const size_t in = (size_t)(at & (PAGE_SIZE - 1));
        size_t n = (size_t)PAGE_SIZE - in;
        if (n > count - done)
            n = count - done;
        // A page written whole, or lying past the end on the card, needs no read.
        const int64_t page_off = at - (int64_t)in;
        const bool whole = (in == 0 && n == (size_t)PAGE_SIZE) || page_off >= b->disk_size;
        Page* p = get_page(b, at >> PAGE_SHIFT, whole);
        if (!p)
            return done ? (ssize_t)done : -1;
        memcpy(p->data + in, (const uint8_t*)buf + done, n);
        if (!p->dirty) {
            p->dirty = true;
            b->ndirty++;
        }
        done += n;
        if (at + (int64_t)n > b->size)
            b->size = at + (int64_t)n;
    }
    if (b->ndirty >= DIRTY_FLUSH) {
        const int e = flush_locked(b);
        if (e)
            LOGW("file %s: write-back failed: errno %d", b->path, e);
    }
    return (ssize_t)done;
}

static void cache_truncate(Backing* b, int64_t length) {
    // Pages past the new end go; the one holding it is zeroed past it.
    for (int i = b->npages - 1; i >= 0; i--) {
        Page* p = b->pages[i];
        const int64_t off = p->index * PAGE_SIZE;
        if (off >= length) {
            drop_page(b, i);
        } else if (off + PAGE_SIZE > length) {
            memset(p->data + (length - off), 0, (size_t)(off + PAGE_SIZE - length));
            if (!p->dirty) {
                p->dirty = true;
                b->ndirty++;
            }
        }
    }
    b->size = length;
    // Shrink the card's copy now: a page loaded later must not bring back
    // what lay past the cut (rare; growing stays lazy).
    if (length < b->disk_size) {
        if (ftruncate(b->nfd, (off_t)length) == 0)
            b->disk_size = length;
        else
            LOGW("file %s: truncate to %lld failed: errno %d", b->path, (long long)length, errno);
    }
}

/* ---- opens ---- */

static int newlib_access(bool write) { return write ? O_RDWR : O_RDONLY; }

OpenFile* of_open(const char* path, int bflags, int mode, int* err) {
    char npath[512];
    normalize(path, npath, sizeof(npath));
    const bool want_write = (bflags & B_O_ACCMODE) != B_O_RDONLY;
    mutexLock(&g_backings_lock);
    Backing* b = g_backings;
    while (b && strcmp(b->path, npath) != 0)
        b = b->next;
    if (b) {
        if ((bflags & B_O_CREAT) && (bflags & B_O_EXCL)) {
            mutexUnlock(&g_backings_lock);
            *err = EEXIST;
            return NULL;
        }
        mutexLock(&b->io);
        if (want_write && !b->writable) {
            // Reopen the shared handle for writing; pages and offsets stay.
            close(b->nfd);
            int nfd = open(npath, O_RDWR);
            if (nfd < 0) {
                const int e = errno;
                b->nfd = open(npath, O_RDONLY);
                mutexUnlock(&b->io);
                mutexUnlock(&g_backings_lock);
                LOGW("open(%s): cannot reopen for writing: errno %d", npath, e);
                *err = e;
                return NULL;
            }
            b->nfd = nfd;
            b->writable = true;
        }
        if ((bflags & B_O_TRUNC) && want_write)
            cache_truncate(b, 0);
        mutexUnlock(&b->io);
    } else {
        int nflags = newlib_access(want_write);
        if (bflags & B_O_CREAT) nflags |= O_CREAT;
        if (bflags & B_O_EXCL)  nflags |= O_EXCL;
        if ((bflags & B_O_TRUNC) && want_write) nflags |= O_TRUNC;
        const int nfd = open(npath, nflags, mode);
        if (nfd < 0) {
            *err = errno;
            mutexUnlock(&g_backings_lock);
            return NULL;
        }
        struct stat st;
        if (fstat(nfd, &st) != 0)
            st.st_size = 0;
        b = calloc(1, sizeof(*b));
        b->path = strdup(npath);
        b->nfd = nfd;
        b->writable = want_write;
        b->size = b->disk_size = st.st_size;
        mutexInit(&b->io);
        b->next = g_backings;
        g_backings = b;
    }
    b->refs++;
    mutexUnlock(&g_backings_lock);
    OpenFile* of = calloc(1, sizeof(*of));
    of->b = b;
    of->flags = bflags & (B_O_ACCMODE | B_O_APPEND | B_O_NONBLOCK);
    of->refs = 1;
    return of;
}

void of_retain(OpenFile* of) { __atomic_add_fetch(&of->refs, 1, __ATOMIC_RELAXED); }

void of_release(OpenFile* of) {
    if (__atomic_sub_fetch(&of->refs, 1, __ATOMIC_ACQ_REL) != 0)
        return;
    Backing* b = of->b;
    free(of);
    mutexLock(&g_backings_lock);
    if (--b->refs == 0) {
        for (Backing** pp = &g_backings; *pp; pp = &(*pp)->next)
            if (*pp == b) {
                *pp = b->next;
                break;
            }
        mutexLock(&b->io);
        const int e = flush_locked(b);
        if (e)
            LOGW("file %s: write-back on close failed: errno %d", b->path, e);
        while (b->npages)
            drop_page(b, b->npages - 1);
        mutexUnlock(&b->io);
        close(b->nfd);
        free(b->path);
        free(b);
    }
    mutexUnlock(&g_backings_lock);
}

int of_flags(const OpenFile* of) { return of->flags; }
void of_set_flags(OpenFile* of, int flags) {
    of->flags = (of->flags & B_O_ACCMODE) | (flags & (B_O_APPEND | B_O_NONBLOCK));
}

ssize_t of_read(OpenFile* of, void* buf, size_t count) {
    if ((of->flags & B_O_ACCMODE) == B_O_WRONLY) {
        errno = EBADF;
        return -1;
    }
    Backing* b = of->b;
    mutexLock(&b->io);
    const ssize_t n = cache_read(b, buf, count, of->pos);
    const int e = errno;
    if (n > 0)
        of->pos += n;
    mutexUnlock(&b->io);
    errno = e;
    return n;
}

ssize_t of_pread(OpenFile* of, void* buf, size_t count, int64_t offset) {
    Backing* b = of->b;
    mutexLock(&b->io);
    const ssize_t n = cache_read(b, buf, count, offset);
    const int e = errno;
    mutexUnlock(&b->io);
    errno = e;
    return n;
}

ssize_t of_write(OpenFile* of, const void* buf, size_t count) {
    if ((of->flags & B_O_ACCMODE) == B_O_RDONLY) {
        errno = EBADF;
        return -1;
    }
    Backing* b = of->b;
    mutexLock(&b->io);
    const int64_t at = (of->flags & B_O_APPEND) ? b->size : of->pos;
    const ssize_t n = cache_write(b, buf, count, at);
    const int e = errno;
    if (n > 0)
        of->pos = at + n;
    mutexUnlock(&b->io);
    errno = e;
    return n;
}

int64_t of_seek(OpenFile* of, int64_t offset, int whence) {
    Backing* b = of->b;
    mutexLock(&b->io);
    int64_t base;
    if (whence == SEEK_SET)
        base = 0;
    else if (whence == SEEK_CUR)
        base = of->pos;
    else if (whence == SEEK_END)
        base = b->size;
    else {
        mutexUnlock(&b->io);
        errno = EINVAL;
        return -1;
    }
    const int64_t pos = base + offset;
    if (pos < 0) {
        mutexUnlock(&b->io);
        errno = EINVAL;
        return -1;
    }
    of->pos = pos;
    mutexUnlock(&b->io);
    return pos;
}

int of_fstat(OpenFile* of, struct stat* st) {
    Backing* b = of->b;
    mutexLock(&b->io);
    const int rc = fstat(b->nfd, st);
    const int e = errno;
    if (rc == 0)
        st->st_size = b->size;   // with what is still in the cache
    mutexUnlock(&b->io);
    errno = e;
    return rc;
}

int of_truncate(OpenFile* of, int64_t length) {
    if ((of->flags & B_O_ACCMODE) == B_O_RDONLY || length < 0) {
        errno = EINVAL;
        return -1;
    }
    mutexLock(&of->b->io);
    cache_truncate(of->b, length);
    mutexUnlock(&of->b->io);
    return 0;
}

int of_sync(OpenFile* of) {
    Backing* b = of->b;
    mutexLock(&b->io);
    int e = flush_locked(b);
    if (!e && b->writable && fsync(b->nfd) != 0)
        e = errno;
    mutexUnlock(&b->io);
    if (e) {
        errno = e;
        return -1;
    }
    return 0;
}

/// Whether some descriptor has this path open (Horizon cannot delete or
/// rename an open file).
bool of_path_is_open(const char* path) {
    char npath[512];
    normalize(path, npath, sizeof(npath));
    mutexLock(&g_backings_lock);
    Backing* b = g_backings;
    while (b && strcmp(b->path, npath) != 0)
        b = b->next;
    mutexUnlock(&g_backings_lock);
    return b != NULL;
}

/// Writes every file's dirty pages. With wait false, a file whose lock is
/// held is skipped (a dying thread may hold it).
void of_flush_all(bool wait) {
    if (wait)
        mutexLock(&g_backings_lock);
    else if (!mutexTryLock(&g_backings_lock))
        return;
    for (Backing* b = g_backings; b; b = b->next) {
        if (wait)
            mutexLock(&b->io);
        else if (!mutexTryLock(&b->io))
            continue;
        if (b->ndirty || b->size != b->disk_size) {
            const int e = flush_locked(b);
            if (e)
                LOGW("file %s: write-back failed: errno %d", b->path, e);
        }
        mutexUnlock(&b->io);
    }
    mutexUnlock(&g_backings_lock);
}

static Thread g_flusher;

static void flusher(void* arg) {
    (void)arg;
    for (;;) {
        svcSleepThread((s64)FLUSH_INTERVAL_NS);
        of_flush_all(true);
    }
}

void of_init(void) {
    mutexInit(&g_backings_lock);
    mutexInit(&g_run_lock);
    if (R_SUCCEEDED(threadCreate(&g_flusher, flusher, NULL, NULL, 0x8000, 0x2C, -2)))
        threadStart(&g_flusher);
}
