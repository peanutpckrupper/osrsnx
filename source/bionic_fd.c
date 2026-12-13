/* SPDX-License-Identifier: MIT
 * osrsnx: file descriptors.
 *
 * The engine's descriptors are of four sorts:
 * - files on the SD card: internal descriptors on a shared Horizon handle
 *   (bionic_file.c), since Horizon refuses a second open of a file that is
 *   open for writing;
 * - sockets: newlib descriptors that libnx's socket device serves;
 * - pipes and socket pairs: Horizon has neither, so they are internal
 *   descriptors, ring buffers in this process (GameActivity and the engine
 *   use them to wake their loopers);
 * - virtual files (/proc, /sys, /dev/urandom, /dev/null): internal
 *   descriptors whose contents osrsnx generates.
 * poll() and select() take any mix of them.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

/* ------------------------------------------------------------------ */
/* Internal descriptors                                                */
/* ------------------------------------------------------------------ */

#define PIPE_CAPACITY (64 * 1024)
#define IFD_COUNT (FD_INTERNAL_END - FD_INTERNAL_BASE)

typedef struct Pipe {
    uint8_t* buf;
    size_t head;   // index of the first unread byte
    size_t len;    // unread bytes
    int readers;   // descriptors open for reading
    int writers;   // descriptors open for writing
} Pipe;

enum IfdKind { IFD_FREE = 0, IFD_PIPE_R, IFD_PIPE_W, IFD_SOCKPAIR, IFD_MEMFILE, IFD_URANDOM, IFD_NULL, IFD_FILE };

typedef struct Ifd {
    int kind;
    int status_flags;   // bionic O_NONBLOCK etc.
    int fd_flags;       // FD_CLOEXEC
    Pipe* in;           // read side (PIPE_R, SOCKPAIR)
    Pipe* out;          // write side (PIPE_W, SOCKPAIR)
    char* mem;          // MEMFILE contents, shared by dups
    int* mem_refs;
    size_t mem_size;
    size_t mem_pos;
    OpenFile* of;       // FILE: the open file description, shared by dups
} Ifd;

static Ifd g_ifd[IFD_COUNT];
static Mutex g_ifd_lock;      // guards g_ifd and every Pipe
static CondVar g_ifd_cv;      // signalled on any change of internal state
static uint64_t g_ifd_gen;    // counts those changes, so a waiter never misses one
static uint8_t g_real_socket[FD_INTERNAL_BASE];   // newlib descriptors that are sockets
static int g_real_status_flags[FD_INTERNAL_BASE]; // bionic status flags of newlib file descriptors
static int g_real_fd_flags[FD_INTERNAL_BASE];

bool fd_is_internal(int fd) {
    return fd >= FD_INTERNAL_BASE && fd < FD_INTERNAL_END;
}

static void ifd_signal_locked(void) {
    g_ifd_gen++;
    condvarWakeAll(&g_ifd_cv);
}

static Ifd* ifd_get_locked(int fd) {
    if (!fd_is_internal(fd))
        return NULL;
    Ifd* f = &g_ifd[fd - FD_INTERNAL_BASE];
    return f->kind == IFD_FREE ? NULL : f;
}

static int ifd_alloc_locked(void) {
    for (int i = 0; i < IFD_COUNT; i++)
        if (g_ifd[i].kind == IFD_FREE)
            return FD_INTERNAL_BASE + i;
    return -1;
}

/// The open file behind a FILE descriptor, retained; NULL for any other.
static OpenFile* ifd_file(int fd) {
    if (!fd_is_internal(fd))
        return NULL;
    mutexLock(&g_ifd_lock);
    Ifd* f = ifd_get_locked(fd);
    OpenFile* of = f && f->kind == IFD_FILE ? f->of : NULL;
    if (of)
        of_retain(of);
    mutexUnlock(&g_ifd_lock);
    return of;
}

static int ifd_open_file(OpenFile* of, int bflags) {
    mutexLock(&g_ifd_lock);
    int fd = ifd_alloc_locked();
    if (fd < 0) {
        mutexUnlock(&g_ifd_lock);
        of_release(of);
        errno = EMFILE;
        return -1;
    }
    Ifd* f = &g_ifd[fd - FD_INTERNAL_BASE];
    memset(f, 0, sizeof(*f));
    f->kind = IFD_FILE;
    f->of = of;
    f->fd_flags = (bflags & B_O_CLOEXEC) ? 1 : 0;
    mutexUnlock(&g_ifd_lock);
    return fd;
}

void fd_mark_socket(int fd, bool is_socket) {
    if (fd >= 0 && fd < FD_INTERNAL_BASE)
        g_real_socket[fd] = is_socket;
}

bool fd_is_socket(int fd) {
    return fd >= 0 && fd < FD_INTERNAL_BASE && g_real_socket[fd];
}

void fd_notify_all(void) {
    mutexLock(&g_ifd_lock);
    ifd_signal_locked();
    mutexUnlock(&g_ifd_lock);
}

uint64_t fd_internal_generation(void) {
    mutexLock(&g_ifd_lock);
    const uint64_t g = g_ifd_gen;
    mutexUnlock(&g_ifd_lock);
    return g;
}

void fd_internal_wait(uint64_t seen_generation, int64_t timeout_ns) {
    mutexLock(&g_ifd_lock);
    if (g_ifd_gen == seen_generation) {
        if (timeout_ns < 0)
            condvarWait(&g_ifd_cv, &g_ifd_lock);
        else if (timeout_ns > 0)
            condvarWaitTimeout(&g_ifd_cv, &g_ifd_lock, (u64)timeout_ns);
    }
    mutexUnlock(&g_ifd_lock);
}

static Pipe* pipe_new(void) {
    Pipe* p = calloc(1, sizeof(*p));
    if (p)
        p->buf = malloc(PIPE_CAPACITY);
    if (!p || !p->buf) {
        free(p);
        return NULL;
    }
    return p;
}

static void pipe_maybe_free(Pipe* p) {
    if (p && p->readers == 0 && p->writers == 0) {
        free(p->buf);
        free(p);
    }
}

/// Retains the resources of an internal descriptor for a copy of it.
static void ifd_retain_locked(Ifd* f) {
    if (f->in)
        f->in->readers++;
    if (f->out)
        f->out->writers++;
    if (f->mem_refs)
        (*f->mem_refs)++;
    if (f->of)
        of_retain(f->of);
}

static void ifd_release_locked(Ifd* f) {
    if (f->in) {
        f->in->readers--;
        pipe_maybe_free(f->in);
    }
    if (f->out) {
        f->out->writers--;
        pipe_maybe_free(f->out);
    }
    if (f->mem_refs && --(*f->mem_refs) == 0) {
        free(f->mem);
        free(f->mem_refs);
    }
    if (f->of)
        of_release(f->of);
    memset(f, 0, sizeof(*f));
    ifd_signal_locked();
}

static int ifd_revents_locked(const Ifd* f, int events) {
    int rev = 0;
    switch (f->kind) {
    case IFD_PIPE_R:
    case IFD_SOCKPAIR:
        if (f->in->len > 0)
            rev |= POLLIN;
        if (f->in->writers == 0)
            rev |= POLLIN | POLLHUP;
        if (f->kind == IFD_PIPE_R)
            break;
        /* fallthrough: a socket pair also writes */
    case IFD_PIPE_W:
        if (f->out->readers == 0)
            rev |= POLLOUT | POLLERR;
        else if (f->out->len < PIPE_CAPACITY)
            rev |= POLLOUT;
        break;
    default:
        rev |= POLLIN | POLLOUT;
        break;
    }
    return rev & (events | POLLHUP | POLLERR | POLLNVAL);
}

int fd_internal_revents(int fd, int events) {
    mutexLock(&g_ifd_lock);
    const Ifd* f = ifd_get_locked(fd);
    const int rev = f ? ifd_revents_locked(f, events) : POLLNVAL;
    mutexUnlock(&g_ifd_lock);
    return rev;
}

static ssize_t ifd_read(int fd, void* buf, size_t count) {
    mutexLock(&g_ifd_lock);
    Ifd* f = ifd_get_locked(fd);
    ssize_t ret = -1;
    if (!f) {
        errno = EBADF;
        goto out;
    }
    switch (f->kind) {
    case IFD_PIPE_R:
    case IFD_SOCKPAIR: {
        Pipe* p = f->in;
        while (p->len == 0) {
            if (p->writers == 0) {
                ret = 0;
                goto out;
            }
            if (f->status_flags & B_O_NONBLOCK) {
                errno = EAGAIN;
                goto out;
            }
            condvarWait(&g_ifd_cv, &g_ifd_lock);
            f = ifd_get_locked(fd);   // another thread may have closed it
            if (!f) {
                errno = EBADF;
                goto out;
            }
            p = f->in;
        }
        size_t n = count < p->len ? count : p->len;
        for (size_t i = 0; i < n; i++)
            ((uint8_t*)buf)[i] = p->buf[(p->head + i) % PIPE_CAPACITY];
        p->head = (p->head + n) % PIPE_CAPACITY;
        p->len -= n;
        ret = (ssize_t)n;
        ifd_signal_locked();
        break;
    }
    case IFD_PIPE_W:
        errno = EBADF;
        break;
    case IFD_MEMFILE: {
        size_t avail = f->mem_size - f->mem_pos;
        size_t n = count < avail ? count : avail;
        memcpy(buf, f->mem + f->mem_pos, n);
        f->mem_pos += n;
        ret = (ssize_t)n;
        break;
    }
    case IFD_URANDOM:
        randomGet(buf, count);
        ret = (ssize_t)count;
        break;
    case IFD_NULL:
        ret = 0;
        break;
    }
out:
    mutexUnlock(&g_ifd_lock);
    return ret;
}

static ssize_t ifd_write(int fd, const void* buf, size_t count) {
    mutexLock(&g_ifd_lock);
    Ifd* f = ifd_get_locked(fd);
    ssize_t ret = -1;
    if (!f) {
        errno = EBADF;
        goto out;
    }
    switch (f->kind) {
    case IFD_PIPE_W:
    case IFD_SOCKPAIR: {
        size_t done = 0;
        while (done < count) {
            Pipe* p = f->out;
            if (p->readers == 0) {
                errno = EPIPE;   // SIGPIPE is never raised: the engine ignores it anyway
                ret = done ? (ssize_t)done : -1;
                goto out;
            }
            size_t space = PIPE_CAPACITY - p->len;
            if (space == 0) {
                if (f->status_flags & B_O_NONBLOCK) {
                    if (!done)
                        errno = EAGAIN;
                    ret = done ? (ssize_t)done : -1;
                    goto out;
                }
                condvarWait(&g_ifd_cv, &g_ifd_lock);
                f = ifd_get_locked(fd);
                if (!f) {
                    errno = EBADF;
                    ret = done ? (ssize_t)done : -1;
                    goto out;
                }
                continue;
            }
            size_t n = count - done < space ? count - done : space;
            for (size_t i = 0; i < n; i++)
                p->buf[(p->head + p->len + i) % PIPE_CAPACITY] = ((const uint8_t*)buf)[done + i];
            p->len += n;
            done += n;
            ifd_signal_locked();
        }
        ret = (ssize_t)done;
        break;
    }
    case IFD_NULL:
    case IFD_URANDOM:
        ret = (ssize_t)count;
        break;
    default:
        errno = EBADF;
        break;
    }
out:
    mutexUnlock(&g_ifd_lock);
    return ret;
}

static int ifd_close(int fd) {
    mutexLock(&g_ifd_lock);
    Ifd* f = ifd_get_locked(fd);
    if (!f) {
        mutexUnlock(&g_ifd_lock);
        errno = EBADF;
        return -1;
    }
    ifd_release_locked(f);
    mutexUnlock(&g_ifd_lock);
    return 0;
}

static int ifd_open_memfile(char* data, size_t size, int kind) {
    mutexLock(&g_ifd_lock);
    int fd = ifd_alloc_locked();
    if (fd < 0) {
        mutexUnlock(&g_ifd_lock);
        free(data);
        errno = EMFILE;
        return -1;
    }
    Ifd* f = &g_ifd[fd - FD_INTERNAL_BASE];
    memset(f, 0, sizeof(*f));
    f->kind = kind;
    if (kind == IFD_MEMFILE) {
        f->mem = data;
        f->mem_size = size;
        f->mem_refs = malloc(sizeof(int));
        *f->mem_refs = 1;
    }
    mutexUnlock(&g_ifd_lock);
    return fd;
}

/* ------------------------------------------------------------------ */
/* Paths and virtual files                                             */
/* ------------------------------------------------------------------ */

const char* path_from_bionic(const char* path, char* out) {
    // Absolute paths resolve on the current device, sdmc:, which is what the
    // engine is given for its directories. Nothing else needs rewriting.
    (void)out;
    return path;
}

static char* vfs_printf(size_t* out_size, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char* s = NULL;
    int n = vasprintf(&s, fmt, ap);
    va_end(ap);
    if (n < 0)
        return NULL;
    *out_size = (size_t)n;
    return s;
}

static bool path_is_self(const char* path, const char* rest) {
    char buf[64];
    if (strncmp(path, "/proc/self/", 11) == 0)
        return strcmp(path + 11, rest) == 0;
    snprintf(buf, sizeof(buf), "/proc/%d/%s", 1, rest);
    return strcmp(path, buf) == 0;
}

char* vfs_generate(const char* path, size_t* out_size) {
    const int cores = cpu_core_count();
    if (strcmp(path, "/proc/cpuinfo") == 0) {
        char* s = NULL;
        size_t len = 0;
        FILE* m = open_memstream(&s, &len);
        for (int i = 0; i < cores; i++)
            fprintf(m,
                    "processor\t: %d\n"
                    "BogoMIPS\t: 62.50\n"
                    "Features\t: fp asimd aes pmull sha1 sha2 crc32 atomics fphp asimdhp asimdrdm lrcpc dcpop asimddp\n"
                    "CPU implementer\t: 0x41\nCPU architecture: 8\nCPU variant\t: 0x1\nCPU part\t: 0xd4b\nCPU revision\t: 0\n\n",
                    i);
        fprintf(m, "Hardware\t: Nintendo Switch 2 (osrsnx)\n");
        fclose(m);
        *out_size = len;
        return s;
    }
    if (strcmp(path, "/proc/meminfo") == 0) {
        u64 total = 0, used = 0;
        svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
        svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        const u64 free_kb = (total - used) / 1024;
        return vfs_printf(out_size, "MemTotal:       %llu kB\nMemFree:        %llu kB\nMemAvailable:   %llu kB\n"
                                    "Buffers:        0 kB\nCached:         0 kB\nSwapTotal:      0 kB\nSwapFree:       0 kB\n",
                          (unsigned long long)(total / 1024), (unsigned long long)free_kb, (unsigned long long)free_kb);
    }
    if (strcmp(path, "/sys/devices/system/cpu/possible") == 0 ||
        strcmp(path, "/sys/devices/system/cpu/present") == 0 ||
        strcmp(path, "/sys/devices/system/cpu/online") == 0)
        return vfs_printf(out_size, "0-%d\n", cores - 1);
    // Per-core clocks, which the engine reads to group the cores into
    // clusters before it pins its worker threads. The Switch 2's cores are
    // one cluster: one figure for all (kHz).
    int cpu = -1;
    char leaf[32];
    if (sscanf(path, "/sys/devices/system/cpu/cpu%d/cpufreq/%31s", &cpu, leaf) == 2 && cpu >= 0 && cpu < cores) {
        if (strcmp(leaf, "cpuinfo_max_freq") == 0 || strcmp(leaf, "scaling_max_freq") == 0 ||
            strcmp(leaf, "scaling_cur_freq") == 0 || strcmp(leaf, "cpuinfo_cur_freq") == 0)
            return vfs_printf(out_size, "%d\n", 1971200);
        if (strcmp(leaf, "cpuinfo_min_freq") == 0 || strcmp(leaf, "scaling_min_freq") == 0)
            return vfs_printf(out_size, "%d\n", 1036800);
    }
    if (path_is_self(path, "status"))
        return vfs_printf(out_size, "Name:\tosrsnx\nState:\tR (running)\nTgid:\t1\nPid:\t1\nPPid:\t0\nTracerPid:\t0\n"
                                    "Uid:\t10000\t10000\t10000\t10000\nGid:\t10000\t10000\t10000\t10000\nThreads:\t1\n");
    if (path_is_self(path, "maps")) {
        const SoModule* m = &g_engine;
        if (!m->base)
            return vfs_printf(out_size, "%s", "");
        return vfs_printf(out_size,
                          "%012lx-%012lx r-xp 00000000 00:00 0 /data/app/" PACKAGE_NAME "/lib/arm64/" ENGINE_LIB_NAME "\n"
                          "%012lx-%012lx rw-p 00000000 00:00 0 /data/app/" PACKAGE_NAME "/lib/arm64/" ENGINE_LIB_NAME "\n",
                          (unsigned long)m->text_start, (unsigned long)m->text_end,
                          (unsigned long)m->text_end, (unsigned long)(m->base + m->size));
    }
    if (path_is_self(path, "cmdline"))
        return vfs_printf(out_size, "%s", PACKAGE_NAME);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* open / close / read / write                                         */
/* ------------------------------------------------------------------ */

int open_flags_from_bionic(int flags) {
    int out = 0;
    switch (flags & B_O_ACCMODE) {
    case B_O_RDONLY: out = O_RDONLY; break;
    case B_O_WRONLY: out = O_WRONLY; break;
    default:         out = O_RDWR; break;
    }
    if (flags & B_O_CREAT)  out |= O_CREAT;
    if (flags & B_O_EXCL)   out |= O_EXCL;
    if (flags & B_O_TRUNC)  out |= O_TRUNC;
    if (flags & B_O_APPEND) out |= O_APPEND;
    if (flags & B_O_NONBLOCK) out |= O_NONBLOCK;
    return out;
}

int b_open(const char* path, int flags, ...) {
    int mode = 0;
    if (flags & B_O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    if (!path) {
        errno = EFAULT;
        return -1;
    }
    if (strcmp(path, "/dev/urandom") == 0 || strcmp(path, "/dev/random") == 0)
        return ifd_open_memfile(NULL, 0, IFD_URANDOM);
    if (strcmp(path, "/dev/null") == 0)
        return ifd_open_memfile(NULL, 0, IFD_NULL);
    if (strncmp(path, "/proc/", 6) == 0 || strncmp(path, "/sys/", 5) == 0) {
        size_t size;
        char* data = vfs_generate(path, &size);
        if (!data) {
            LOGI("open(%s): no such virtual file", path);
            errno = ENOENT;
            return -1;
        }
        return ifd_open_memfile(data, size, IFD_MEMFILE);
    }
    char buf[512];
    const char* p = path_from_bionic(path, buf);
    if (flags & B_O_DIRECTORY) {
        struct stat st;
        if (stat(p, &st) != 0) {
            bionic_set_errno_from_newlib();
            return -1;
        }
        if (!S_ISDIR(st.st_mode)) {
            errno = 20; // ENOTDIR
            return -1;
        }
        // Horizon cannot open a directory as a descriptor; the engine only
        // uses this to check the directory exists.
        return ifd_open_memfile(NULL, 0, IFD_NULL);
    }
    int e = 0;
    OpenFile* of = of_open(p, flags, mode, &e);
    if (!of) {
        LOGI("open(%s, 0%o) failed: errno %d", path, flags, e);
        errno = bionic_errno_from_newlib(e);
        return -1;
    }
    const int fd = ifd_open_file(of, flags);
    if (fd >= 0 && (flags & (B_O_CREAT | B_O_ACCMODE)))
        LOGI("open(%s, 0%o) = %d", path, flags, fd);
    return fd;
}

int b_close(int fd) {
    if (fd_is_internal(fd))
        return ifd_close(fd);
    if (fd >= 0 && fd < FD_INTERNAL_BASE) {
        g_real_socket[fd] = 0;
        g_real_status_flags[fd] = 0;
        g_real_fd_flags[fd] = 0;
    }
    int rc = close(fd);
    if (rc != 0)
        bionic_set_errno_from_newlib();
    return rc;
}

ssize_t b_read(int fd, void* buf, size_t count) {
    WATCH_WAIT("read", fd, count);
    OpenFile* of = ifd_file(fd);
    if (of) {
        ssize_t n = of_read(of, buf, count);
        const int e = errno;
        of_release(of);
        if (n < 0)
            errno = bionic_errno_from_newlib(e);
        return n;
    }
    if (fd_is_internal(fd))
        return ifd_read(fd, buf, count);
    ssize_t n = read(fd, buf, count);
    if (n < 0)
        bionic_set_errno_from_newlib();
    return n;
}

ssize_t b_write(int fd, const void* buf, size_t count) {
    OpenFile* of = ifd_file(fd);
    if (of) {
        ssize_t n = of_write(of, buf, count);
        const int e = errno;
        of_release(of);
        if (n < 0)
            errno = bionic_errno_from_newlib(e);
        return n;
    }
    if (fd_is_internal(fd))
        return ifd_write(fd, buf, count);
    if (fd == 1 || fd == 2) {
        // The engine's stdout and stderr go to the log.
        char tmp[1024];
        size_t n = count < sizeof(tmp) - 1 ? count : sizeof(tmp) - 1;
        memcpy(tmp, buf, n);
        tmp[n] = 0;
        log_write(fd == 1 ? "stdout" : "stderr", "%s", tmp);
        return (ssize_t)count;
    }
    ssize_t n = write(fd, buf, count);
    if (n < 0)
        bionic_set_errno_from_newlib();
    return n;
}

ssize_t b___read_chk(int fd, void* buf, size_t count, size_t buf_size) {
    if (count > buf_size)
        fatal("__read_chk: read of %zu bytes into a %zu byte buffer", count, buf_size);
    return b_read(fd, buf, count);
}

off_t b_lseek(int fd, off_t offset, int whence) {
    OpenFile* of = ifd_file(fd);
    if (of) {
        int64_t r = of_seek(of, offset, whence);
        const int e = errno;
        of_release(of);
        if (r < 0)
            errno = bionic_errno_from_newlib(e);
        return (off_t)r;
    }
    if (fd_is_internal(fd)) {
        mutexLock(&g_ifd_lock);
        Ifd* f = ifd_get_locked(fd);
        off_t ret = -1;
        if (!f)
            errno = EBADF;
        else if (f->kind != IFD_MEMFILE)
            errno = 29; // ESPIPE
        else {
            off_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? (off_t)f->mem_pos : (off_t)f->mem_size;
            off_t pos = base + offset;
            if (pos < 0)
                errno = EINVAL;
            else {
                f->mem_pos = (size_t)pos > f->mem_size ? f->mem_size : (size_t)pos;
                ret = pos;
            }
        }
        mutexUnlock(&g_ifd_lock);
        return ret;
    }
    off_t r = lseek(fd, offset, whence);   // SEEK_SET/CUR/END are 0/1/2 on both
    if (r < 0)
        bionic_set_errno_from_newlib();
    return r;
}

int b_fsync(int fd) {
    OpenFile* of = ifd_file(fd);
    if (of) {
        int rc = of_sync(of);
        const int e = errno;
        of_release(of);
        if (rc != 0)
            errno = bionic_errno_from_newlib(e);
        return rc;
    }
    if (fd_is_internal(fd))
        return 0;
    int rc = fsync(fd);
    if (rc != 0)
        bionic_set_errno_from_newlib();
    return rc;
}

int b_ftruncate(int fd, off_t length) {
    OpenFile* of = ifd_file(fd);
    if (of) {
        int rc = of_truncate(of, length);
        const int e = errno;
        of_release(of);
        if (rc != 0)
            errno = bionic_errno_from_newlib(e);
        return rc;
    }
    if (fd_is_internal(fd)) {
        errno = EINVAL;
        return -1;
    }
    int rc = ftruncate(fd, length);
    if (rc != 0)
        bionic_set_errno_from_newlib();
    return rc;
}

int b_dup2(int oldfd, int newfd) {
    if (oldfd == newfd)
        return newfd;
    if (fd_is_internal(oldfd)) {
        if (!fd_is_internal(newfd)) {
            LOGE("dup2(%d, %d): an internal descriptor cannot become a newlib one", oldfd, newfd);
            errno = EINVAL;
            return -1;
        }
        mutexLock(&g_ifd_lock);
        Ifd* src = ifd_get_locked(oldfd);
        if (!src) {
            mutexUnlock(&g_ifd_lock);
            errno = EBADF;
            return -1;
        }
        Ifd* dst = &g_ifd[newfd - FD_INTERNAL_BASE];
        if (dst->kind != IFD_FREE)
            ifd_release_locked(dst);
        *dst = *src;
        dst->fd_flags = 0;
        ifd_retain_locked(dst);
        mutexUnlock(&g_ifd_lock);
        return newfd;
    }
    if (fd_is_internal(newfd)) {
        LOGE("dup2(%d, %d): a newlib descriptor cannot take an internal number", oldfd, newfd);
        errno = EINVAL;
        return -1;
    }
    int rc = dup2(oldfd, newfd);
    if (rc < 0) {
        bionic_set_errno_from_newlib();
        return rc;
    }
    if (rc < FD_INTERNAL_BASE && oldfd >= 0 && oldfd < FD_INTERNAL_BASE) {
        g_real_socket[rc] = g_real_socket[oldfd];
        g_real_status_flags[rc] = g_real_status_flags[oldfd];
        g_real_fd_flags[rc] = 0;
    }
    return rc;
}

int b_pipe(int fds[2]) {
    Pipe* p = pipe_new();
    if (!p) {
        errno = ENOMEM;
        return -1;
    }
    mutexLock(&g_ifd_lock);
    int r = ifd_alloc_locked();
    if (r >= 0)
        g_ifd[r - FD_INTERNAL_BASE].kind = IFD_PIPE_R;   // reserve it
    int w = ifd_alloc_locked();
    if (r < 0 || w < 0) {
        if (r >= 0)
            g_ifd[r - FD_INTERNAL_BASE].kind = IFD_FREE;
        mutexUnlock(&g_ifd_lock);
        free(p->buf);
        free(p);
        errno = EMFILE;
        return -1;
    }
    Ifd* fr = &g_ifd[r - FD_INTERNAL_BASE];
    Ifd* fw = &g_ifd[w - FD_INTERNAL_BASE];
    memset(fr, 0, sizeof(*fr));
    memset(fw, 0, sizeof(*fw));
    fr->kind = IFD_PIPE_R;
    fr->in = p;
    fw->kind = IFD_PIPE_W;
    fw->out = p;
    p->readers = 1;
    p->writers = 1;
    mutexUnlock(&g_ifd_lock);
    fds[0] = r;
    fds[1] = w;
    return 0;
}

int b_socketpair(int domain, int type, int protocol, int sv[2]) {
    (void)protocol;
    if (domain != B_AF_UNIX) {
        errno = 97; // EAFNOSUPPORT
        return -1;
    }
    Pipe* a = pipe_new();
    Pipe* b = pipe_new();
    if (!a || !b) {
        if (a) { free(a->buf); free(a); }
        if (b) { free(b->buf); free(b); }
        errno = ENOMEM;
        return -1;
    }
    mutexLock(&g_ifd_lock);
    int x = ifd_alloc_locked();
    if (x >= 0)
        g_ifd[x - FD_INTERNAL_BASE].kind = IFD_SOCKPAIR;
    int y = ifd_alloc_locked();
    if (x < 0 || y < 0) {
        if (x >= 0)
            g_ifd[x - FD_INTERNAL_BASE].kind = IFD_FREE;
        mutexUnlock(&g_ifd_lock);
        free(a->buf); free(a); free(b->buf); free(b);
        errno = EMFILE;
        return -1;
    }
    Ifd* fx = &g_ifd[x - FD_INTERNAL_BASE];
    Ifd* fy = &g_ifd[y - FD_INTERNAL_BASE];
    memset(fx, 0, sizeof(*fx));
    memset(fy, 0, sizeof(*fy));
    fx->kind = fy->kind = IFD_SOCKPAIR;
    fx->in = a; fx->out = b;   // x reads a, writes b
    fy->in = b; fy->out = a;   // y reads b, writes a
    a->readers = a->writers = 1;
    b->readers = b->writers = 1;
    if (type & B_SOCK_NONBLOCK)
        fx->status_flags = fy->status_flags = B_O_NONBLOCK;
    mutexUnlock(&g_ifd_lock);
    sv[0] = x;
    sv[1] = y;
    return 0;
}

/* ------------------------------------------------------------------ */
/* fcntl / ioctl                                                       */
/* ------------------------------------------------------------------ */

int b_fcntl(int fd, int cmd, ...) {
    va_list ap;
    va_start(ap, cmd);
    long arg = va_arg(ap, long);
    va_end(ap);

    if (fd_is_internal(fd)) {
        mutexLock(&g_ifd_lock);
        Ifd* f = ifd_get_locked(fd);
        int ret = -1;
        if (!f) {
            errno = EBADF;
        } else if (f->kind == IFD_FILE && cmd == B_F_GETFL) {
            ret = of_flags(f->of);
        } else if (f->kind == IFD_FILE && cmd == B_F_SETFL) {
            of_set_flags(f->of, (int)arg);
            ret = 0;
        } else if (f->kind == IFD_FILE && cmd == B_F_GETLK) {
            // One process owns every file here: nothing else holds a lock.
            struct b_flock* fl = (struct b_flock*)arg;
            if (fl)
                fl->l_type = B_F_UNLCK;
            ret = 0;
        } else if (f->kind == IFD_FILE && (cmd == B_F_SETLK || cmd == B_F_SETLKW)) {
            ret = 0;
        } else if (cmd == B_F_GETFL) {
            ret = f->status_flags | (f->kind == IFD_PIPE_W ? B_O_WRONLY : f->kind == IFD_SOCKPAIR ? B_O_RDWR : B_O_RDONLY);
        } else if (cmd == B_F_SETFL) {
            f->status_flags = (int)arg & (B_O_NONBLOCK | B_O_APPEND);
            ret = 0;
        } else if (cmd == B_F_GETFD) {
            ret = f->fd_flags;
        } else if (cmd == B_F_SETFD) {
            f->fd_flags = (int)arg & 1;
            ret = 0;
        } else if (cmd == B_F_DUPFD || cmd == B_F_DUPFD_CLOEXEC) {
            int nfd = -1;
            for (int i = (int)arg > FD_INTERNAL_BASE ? (int)arg - FD_INTERNAL_BASE : 0; i < IFD_COUNT; i++)
                if (g_ifd[i].kind == IFD_FREE) { nfd = FD_INTERNAL_BASE + i; break; }
            if (nfd < 0) {
                errno = EMFILE;
            } else {
                Ifd* d = &g_ifd[nfd - FD_INTERNAL_BASE];
                *d = *f;
                d->fd_flags = cmd == B_F_DUPFD_CLOEXEC;
                ifd_retain_locked(d);
                ret = nfd;
            }
        } else {
            LOGW("fcntl(%d, %d): not supported on an internal descriptor", fd, cmd);
            errno = EINVAL;
        }
        mutexUnlock(&g_ifd_lock);
        return ret;
    }

    if (fd < 0 || fd >= FD_INTERNAL_BASE) {
        errno = EBADF;
        return -1;
    }
    switch (cmd) {
    case B_F_GETLK: {
        // One process owns every file here: nothing else holds a lock.
        struct b_flock* fl = (struct b_flock*)arg;
        if (fl)
            fl->l_type = B_F_UNLCK;
        return 0;
    }
    case B_F_SETLK:
    case B_F_SETLKW:
        // Granted: no other process can contend for it.
        return 0;
    case B_F_GETFD:
        return g_real_fd_flags[fd];
    case B_F_SETFD:
        g_real_fd_flags[fd] = (int)arg & 1;
        return 0;
    case B_F_GETFL:
        if (g_real_socket[fd]) {
            int fl = fcntl(fd, F_GETFL, 0);
            if (fl < 0) {
                bionic_set_errno_from_newlib();
                return -1;
            }
            return B_O_RDWR | ((fl & O_NONBLOCK) ? B_O_NONBLOCK : 0);
        }
        return g_real_status_flags[fd];
    case B_F_SETFL:
        if (g_real_socket[fd]) {
            int rc = fcntl(fd, F_SETFL, (arg & B_O_NONBLOCK) ? O_NONBLOCK : 0);
            if (rc < 0) {
                bionic_set_errno_from_newlib();
                return -1;
            }
            return 0;
        }
        // Files on the SD card are never blocking; keep what was asked.
        g_real_status_flags[fd] = (g_real_status_flags[fd] & B_O_ACCMODE) | ((int)arg & (B_O_NONBLOCK | B_O_APPEND));
        return 0;
    case B_F_DUPFD:
    case B_F_DUPFD_CLOEXEC: {
        int nfd = dup(fd);
        if (nfd < 0) {
            bionic_set_errno_from_newlib();
            return -1;
        }
        g_real_socket[nfd] = g_real_socket[fd];
        g_real_status_flags[nfd] = g_real_status_flags[fd];
        g_real_fd_flags[nfd] = cmd == B_F_DUPFD_CLOEXEC;
        return nfd;
    }
    default:
        LOGW("fcntl(%d, %d): not supported", fd, cmd);
        errno = EINVAL;
        return -1;
    }
}

int b_ioctl(int fd, int request, ...) {
    va_list ap;
    va_start(ap, request);
    void* argp = va_arg(ap, void*);
    va_end(ap);
    const unsigned req = (unsigned)request;

    if (req == B_FIONBIO) {
        const int on = argp ? *(int*)argp : 0;
        int fl = b_fcntl(fd, B_F_GETFL, 0);
        if (fl < 0)
            return -1;
        return b_fcntl(fd, B_F_SETFL, on ? (fl | B_O_NONBLOCK) : (fl & ~B_O_NONBLOCK));
    }
    if (req == B_FIONREAD) {
        if (fd_is_internal(fd)) {
            mutexLock(&g_ifd_lock);
            Ifd* f = ifd_get_locked(fd);
            int n = -1;
            if (!f)
                errno = EBADF;
            else if (f->in)
                n = (int)f->in->len;
            else if (f->kind == IFD_MEMFILE)
                n = (int)(f->mem_size - f->mem_pos);
            else
                n = 0;
            mutexUnlock(&g_ifd_lock);
            if (n < 0)
                return -1;
            *(int*)argp = n;
            return 0;
        }
        if (fd_is_socket(fd)) {
            int rc = ioctl(fd, FIONREAD, argp);
            if (rc < 0)
                bionic_set_errno_from_newlib();
            return rc;
        }
        errno = 25; // ENOTTY
        return -1;
    }
    // TCGETS (isatty), SIOCGIFADDR and the like have no Horizon equivalent.
    LOG_ONCE("ioctl(%d, 0x%x): not supported (ENOTTY); later requests are not logged", fd, req);
    errno = 25; // ENOTTY
    return -1;
}

/* ------------------------------------------------------------------ */
/* poll / select                                                       */
/* ------------------------------------------------------------------ */

struct b_pollfd {
    int fd;
    short events;
    short revents;
};

int b_poll(struct b_pollfd* fds, unsigned long nfds, int timeout_ms) {
    WATCH_WAIT("poll", nfds ? fds[0].fd : -1, timeout_ms);
    // POLLIN, POLLPRI, POLLOUT, POLLERR, POLLHUP and POLLNVAL have the same
    // values in bionic and libnx.
    const int64_t deadline = timeout_ms < 0 ? -1 : (int64_t)now_ns() + (int64_t)timeout_ms * 1000000LL;
    int nsockets = 0, ninternal = 0;
    for (unsigned long i = 0; i < nfds; i++) {
        if (fds[i].fd < 0)
            continue;
        if (fd_is_internal(fds[i].fd))
            ninternal++;
        else if (fd_is_socket(fds[i].fd))
            nsockets++;
    }
    struct pollfd* sp = nsockets ? malloc(sizeof(*sp) * nsockets) : NULL;

    for (;;) {
        int ready = 0;
        const uint64_t gen = fd_internal_generation();
        for (unsigned long i = 0; i < nfds; i++) {
            fds[i].revents = 0;
            const int fd = fds[i].fd;
            if (fd < 0)
                continue;
            if (fd_is_internal(fd))
                fds[i].revents = (short)fd_internal_revents(fd, fds[i].events);
            else if (!fd_is_socket(fd))
                fds[i].revents = fds[i].events & (POLLIN | POLLOUT);   // files are always ready
            if (fds[i].revents)
                ready++;
        }

        int64_t remaining = deadline < 0 ? -1 : deadline - (int64_t)now_ns();
        if (remaining < 0 && deadline >= 0)
            remaining = 0;

        if (nsockets) {
            int k = 0;
            for (unsigned long i = 0; i < nfds; i++)
                if (fds[i].fd >= 0 && fd_is_socket(fds[i].fd)) {
                    sp[k].fd = fds[i].fd;
                    sp[k].events = fds[i].events;
                    sp[k].revents = 0;
                    k++;
                }
            // Block in the socket poll only when nothing else can wake us;
            // with internal descriptors in the set, poll in short slices.
            int slice;
            if (ready)
                slice = 0;
            else if (ninternal)
                slice = remaining < 0 || remaining > 10000000 ? 10 : (int)(remaining / 1000000);
            else
                slice = remaining < 0 ? -1 : (int)((remaining + 999999) / 1000000);
            int rc = poll(sp, (nfds_t)nsockets, slice);
            if (rc < 0) {
                bionic_set_errno_from_newlib();
                free(sp);
                return -1;
            }
            k = 0;
            for (unsigned long i = 0; i < nfds; i++)
                if (fds[i].fd >= 0 && fd_is_socket(fds[i].fd)) {
                    fds[i].revents = sp[k].revents;
                    if (sp[k].revents)
                        ready++;
                    k++;
                }
        }
        if (ready || remaining == 0) {
            free(sp);
            return ready;
        }
        if (!nsockets)
            fd_internal_wait(gen, remaining);
    }
}

int b_select(int nfds, b_fd_set* rd, b_fd_set* wr, b_fd_set* ex, struct b_timeval* tv) {
    WATCH_WAIT("select", nfds, tv ? tv->tv_sec : -1);
    if (nfds < 0 || nfds > B_FD_SETSIZE) {
        errno = EINVAL;
        return -1;
    }
    const int bits = 8 * sizeof(unsigned long);
#define FDISSET(set, fd) ((set) && ((set)->fds_bits[(fd) / bits] & (1UL << ((fd) % bits))))
    struct b_pollfd* pfd = calloc(nfds ? nfds : 1, sizeof(*pfd));
    int n = 0;
    for (int fd = 0; fd < nfds; fd++) {
        short ev = 0;
        if (FDISSET(rd, fd)) ev |= POLLIN;
        if (FDISSET(wr, fd)) ev |= POLLOUT;
        if (FDISSET(ex, fd)) ev |= POLLPRI;
        if (ev) {
            pfd[n].fd = fd;
            pfd[n].events = ev;
            n++;
        }
    }
    const int timeout = tv ? (int)(tv->tv_sec * 1000 + tv->tv_usec / 1000) : -1;
    int rc = b_poll(pfd, (unsigned long)n, timeout);
    if (rc < 0) {
        free(pfd);
        return -1;
    }
    if (rd) memset(rd, 0, sizeof(*rd));
    if (wr) memset(wr, 0, sizeof(*wr));
    if (ex) memset(ex, 0, sizeof(*ex));
    int count = 0;
    for (int i = 0; i < n; i++) {
        const int fd = pfd[i].fd;
        const short r = pfd[i].revents;
        if (rd && (pfd[i].events & POLLIN) && (r & (POLLIN | POLLHUP | POLLERR))) {
            rd->fds_bits[fd / bits] |= 1UL << (fd % bits);
            count++;
        }
        if (wr && (pfd[i].events & POLLOUT) && (r & (POLLOUT | POLLERR))) {
            wr->fds_bits[fd / bits] |= 1UL << (fd % bits);
            count++;
        }
        if (ex && (pfd[i].events & POLLPRI) && (r & POLLPRI)) {
            ex->fds_bits[fd / bits] |= 1UL << (fd % bits);
            count++;
        }
    }
#undef FDISSET
    free(pfd);
    return count;
}

void b___FD_SET_chk(int fd, b_fd_set* set, size_t set_size) {
    if (fd < 0 || fd >= B_FD_SETSIZE || set_size < sizeof(b_fd_set))
        fatal("FD_SET: descriptor %d is outside fd_set", fd);
    set->fds_bits[fd / (8 * sizeof(unsigned long))] |= 1UL << (fd % (8 * sizeof(unsigned long)));
}

/* ------------------------------------------------------------------ */
/* stat and the file system                                            */
/* ------------------------------------------------------------------ */

static void stat_to_bionic(const struct stat* s, struct b_stat* b) {
    memset(b, 0, sizeof(*b));
    b->st_dev = s->st_dev;
    b->st_ino = s->st_ino;
    b->st_mode = s->st_mode;   // S_IF* and permission bits have the same values
    b->st_nlink = s->st_nlink;
    b->st_uid = 10000;
    b->st_gid = 10000;
    b->st_rdev = s->st_rdev;
    b->st_size = s->st_size;
    b->st_blksize = 4096;
    b->st_blocks = (s->st_size + 511) / 512;
    b->st_atim.tv_sec = s->st_atime;
    b->st_mtim.tv_sec = s->st_mtime;
    b->st_ctim.tv_sec = s->st_ctime;
}

int b_stat(const char* path, struct b_stat* out) {
    if (strncmp(path, "/proc/", 6) == 0 || strncmp(path, "/sys/", 5) == 0 || strncmp(path, "/dev/", 5) == 0) {
        size_t size = 0;
        char* data = strncmp(path, "/dev/", 5) == 0 ? NULL : vfs_generate(path, &size);
        const bool dev = strcmp(path, "/dev/null") == 0 || strcmp(path, "/dev/urandom") == 0 || strcmp(path, "/dev/random") == 0;
        if (!data && !dev) {
            errno = ENOENT;
            return -1;
        }
        free(data);
        memset(out, 0, sizeof(*out));
        out->st_mode = (dev ? 0020000 : 0100000) | 0444;
        out->st_size = (int64_t)size;
        out->st_nlink = 1;
        return 0;
    }
    char buf[512];
    struct stat s;
    if (stat(path_from_bionic(path, buf), &s) != 0) {
        bionic_set_errno_from_newlib();
        return -1;
    }
    stat_to_bionic(&s, out);
    return 0;
}

int b_lstat(const char* path, struct b_stat* out) {
    return b_stat(path, out);   // the SD card has no symbolic links
}

int b_fstat(int fd, struct b_stat* out) {
    OpenFile* of = ifd_file(fd);
    if (of) {
        struct stat s;
        int rc = of_fstat(of, &s);
        const int e = errno;
        of_release(of);
        if (rc != 0) {
            errno = bionic_errno_from_newlib(e);
            return -1;
        }
        stat_to_bionic(&s, out);
        return 0;
    }
    if (fd_is_internal(fd)) {
        mutexLock(&g_ifd_lock);
        Ifd* f = ifd_get_locked(fd);
        if (!f) {
            mutexUnlock(&g_ifd_lock);
            errno = EBADF;
            return -1;
        }
        memset(out, 0, sizeof(*out));
        out->st_nlink = 1;
        switch (f->kind) {
        case IFD_PIPE_R:
        case IFD_PIPE_W:
            out->st_mode = 0010000 | 0600;    // S_IFIFO
            break;
        case IFD_SOCKPAIR:
            out->st_mode = 0140000 | 0600;    // S_IFSOCK
            break;
        case IFD_MEMFILE:
            out->st_mode = 0100000 | 0444;    // S_IFREG
            out->st_size = (int64_t)f->mem_size;
            break;
        default:
            out->st_mode = 0020000 | 0666;    // S_IFCHR
            break;
        }
        mutexUnlock(&g_ifd_lock);
        return 0;
    }
    if (fd_is_socket(fd)) {
        memset(out, 0, sizeof(*out));
        out->st_mode = 0140000 | 0600;
        out->st_nlink = 1;
        return 0;
    }
    struct stat s;
    if (fstat(fd, &s) != 0) {
        bionic_set_errno_from_newlib();
        return -1;
    }
    stat_to_bionic(&s, out);
    return 0;
}

int b_access(const char* path, int mode) {
    struct b_stat st;
    if (b_stat(path, &st) != 0)
        return -1;
    (void)mode;   // there are no permissions on the SD card: every file is readable and writable
    return 0;
}

int b_mkdir(const char* path, uint32_t mode) {
    char buf[512];
    int rc = mkdir(path_from_bionic(path, buf), mode);
    if (rc != 0)
        bionic_set_errno_from_newlib();
    return rc;
}

int b_rmdir(const char* path) {
    char buf[512];
    int rc = rmdir(path_from_bionic(path, buf));
    if (rc != 0)
        bionic_set_errno_from_newlib();
    return rc;
}

int b_unlink(const char* path) {
    char buf[512];
    const char* p = path_from_bionic(path, buf);
    if (of_path_is_open(p))
        LOGW("unlink(%s): the file is open, which Horizon does not allow deleting", path);
    int rc = unlink(p);
    if (rc != 0)
        bionic_set_errno_from_newlib();
    return rc;
}

int b_remove(const char* path) {
    char buf[512];
    const char* p = path_from_bionic(path, buf);
    if (of_path_is_open(p))
        LOGW("remove(%s): the file is open, which Horizon does not allow deleting", path);
    int rc = remove(p);
    if (rc != 0)
        bionic_set_errno_from_newlib();
    return rc;
}

ssize_t b_readlink(const char* path, char* buf, size_t size) {
    (void)buf;
    (void)size;
    struct b_stat st;
    if (b_stat(path, &st) != 0)
        return -1;
    errno = EINVAL;   // it exists, and is not a symbolic link
    return -1;
}

int b_chmod(const char* path, uint32_t mode) {
    (void)mode;
    struct b_stat st;
    return b_stat(path, &st);   // the SD card keeps no permissions
}

int b_fchmod(int fd, uint32_t mode) {
    (void)mode;
    struct b_stat st;
    return b_fstat(fd, &st);
}

int b_fchown(int fd, uint32_t uid, uint32_t gid) {
    (void)uid;
    (void)gid;
    struct b_stat st;
    return b_fstat(fd, &st);
}

int b_utimes(const char* path, const struct b_timeval times[2]) {
    (void)times;
    LOG_ONCE("utimes(%s): the SD card's file times are not set", path);
    struct b_stat st;
    return b_stat(path, &st);
}

char* b_getcwd(char* buf, size_t size) {
    char* r = getcwd(buf, size);
    if (!r)
        bionic_set_errno_from_newlib();
    return r;
}

int b_tcgetattr(int fd, void* termios) {
    (void)fd;
    (void)termios;
    errno = 25; // ENOTTY
    return -1;
}

int b_tcsetattr(int fd, int action, const void* termios) {
    (void)fd;
    (void)action;
    (void)termios;
    errno = 25; // ENOTTY
    return -1;
}

/* ---- directories ---- */

typedef struct BDir {
    DIR* dir;
    struct b_dirent ent;
} BDir;

BDir* b_opendir(const char* path) {
    char buf[512];
    DIR* d = opendir(path_from_bionic(path, buf));
    if (!d) {
        bionic_set_errno_from_newlib();
        return NULL;
    }
    BDir* bd = calloc(1, sizeof(*bd));
    bd->dir = d;
    return bd;
}

struct b_dirent* b_readdir(BDir* bd) {
    if (!bd) {
        errno = EBADF;
        return NULL;
    }
    struct dirent* e = readdir(bd->dir);
    if (!e)
        return NULL;
    memset(&bd->ent, 0, sizeof(bd->ent));
    bd->ent.d_ino = e->d_ino;
    bd->ent.d_reclen = sizeof(bd->ent);
#ifdef _DIRENT_HAVE_D_TYPE
    bd->ent.d_type = e->d_type;   // DT_DIR and DT_REG have the same values
#else
    bd->ent.d_type = B_DT_UNKNOWN;
#endif
    snprintf(bd->ent.d_name, sizeof(bd->ent.d_name), "%s", e->d_name);
    return &bd->ent;
}

int b_closedir(BDir* bd) {
    if (!bd) {
        errno = EBADF;
        return -1;
    }
    int rc = closedir(bd->dir);
    free(bd);
    return rc;
}

/* ---- init ---- */

void fd_init(void) {
    of_init();
    mutexInit(&g_ifd_lock);
    condvarInit(&g_ifd_cv);
}
