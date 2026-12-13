/* SPDX-License-Identifier: MIT
 * osrsnx: stdio.
 *
 * The engine's FILE pointers come from these functions, so they are newlib
 * FILEs, with one exception: the engine was built for an API level before 23,
 * where stdin, stdout and stderr are &__sF[0], [1] and [2] with bionic's
 * sizeof(FILE) of 152 (0x98) bytes. Those three addresses are recognized and
 * stdout/stderr go to the log.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE   // fopencookie
#endif
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

#define BIONIC_FILE_SIZE 152
uint8_t b___sF[3 * BIONIC_FILE_SIZE] __attribute__((aligned(16)));

static int std_index(const FILE* f) {
    const uintptr_t p = (uintptr_t)f, base = (uintptr_t)b___sF;
    if (p >= base && p < base + sizeof(b___sF))
        return (int)((p - base) / BIONIC_FILE_SIZE);
    return -1;
}

FILE* fp_from_bionic(FILE* f) {
    switch (std_index(f)) {
    case 0: return stdin;
    case 1: return stdout;
    case 2: return stderr;
    default: return f;
    }
}

/* Lines written to the engine's stdout and stderr are collected per stream
 * and logged when complete. */
static char g_line[3][1024];
static size_t g_line_len[3];
static Mutex g_line_lock;

static void std_put(int idx, const char* data, size_t len) {
    mutexLock(&g_line_lock);
    for (size_t i = 0; i < len; i++) {
        const char c = data[i];
        if (c == '\n' || g_line_len[idx] == sizeof(g_line[idx]) - 1) {
            g_line[idx][g_line_len[idx]] = 0;
            log_write(idx == 1 ? "stdout" : "stderr", "%s", g_line[idx]);
            g_line_len[idx] = 0;
            if (c == '\n')
                continue;
        }
        g_line[idx][g_line_len[idx]++] = c;
    }
    mutexUnlock(&g_line_lock);
}

static int std_vprintf(int idx, const char* fmt, va_list ap) {
    char* s = NULL;
    int n = vasprintf(&s, fmt, ap);
    if (n > 0)
        std_put(idx, s, (size_t)n);
    free(s);
    return n;
}

/* ---- opening ---- */

/* Streams on files go through the engine's descriptors (bionic_fd.c), so a
 * file open both as a stream and as a descriptor shares one Horizon handle,
 * as on Linux. */
extern ssize_t b_read(int fd, void* buf, size_t count);
extern ssize_t b_write(int fd, const void* buf, size_t count);
extern off_t b_lseek(int fd, off_t offset, int whence);
extern int b_close(int fd);

#define MAX_COOKIES 128
static struct {
    FILE* f;
    int fd;
} g_cookie[MAX_COOKIES];
static Mutex g_cookie_lock;

static ssize_t ck_read(void* c, char* buf, size_t n) { return b_read((int)(intptr_t)c, buf, n); }
static ssize_t ck_write(void* c, const char* buf, size_t n) {
    ssize_t r = b_write((int)(intptr_t)c, buf, n);
    return r < 0 ? 0 : r;   // fopencookie: 0 means an error
}
static int ck_seek(void* c, void* offp, int whence) {
    int64_t* off = offp;
    off_t r = b_lseek((int)(intptr_t)c, (off_t)*off, whence);
    if (r < 0)
        return -1;
    *off = r;
    return 0;
}
static int ck_close(void* c) {
    const int fd = (int)(intptr_t)c;
    mutexLock(&g_cookie_lock);
    for (int i = 0; i < MAX_COOKIES; i++)
        if (g_cookie[i].f && g_cookie[i].fd == fd)
            g_cookie[i].f = NULL;
    mutexUnlock(&g_cookie_lock);
    return b_close(fd);
}

static FILE* stream_on_fd(int fd, const char* mode) {
    cookie_io_functions_t io = {0};
    io.read = (__typeof__(io.read))ck_read;
    io.write = (__typeof__(io.write))ck_write;
    io.seek = (__typeof__(io.seek))ck_seek;
    io.close = (__typeof__(io.close))ck_close;
    FILE* f = fopencookie((void*)(intptr_t)fd, mode, io);
    if (!f)
        return NULL;
    mutexLock(&g_cookie_lock);
    for (int i = 0; i < MAX_COOKIES; i++)
        if (!g_cookie[i].f) {
            g_cookie[i].f = f;
            g_cookie[i].fd = fd;
            break;
        }
    mutexUnlock(&g_cookie_lock);
    return f;
}

static int stream_flags(const char* mode) {
    int fl;
    switch (mode[0]) {
    case 'w': fl = B_O_WRONLY | B_O_CREAT | B_O_TRUNC; break;
    case 'a': fl = B_O_WRONLY | B_O_CREAT | B_O_APPEND; break;
    default:  fl = B_O_RDONLY; break;
    }
    if (strchr(mode, '+'))
        fl = (fl & ~B_O_ACCMODE) | B_O_RDWR;
    if (strchr(mode, 'x'))
        fl |= B_O_EXCL;
    if (strchr(mode, 'e'))
        fl |= B_O_CLOEXEC;
    return fl;
}

FILE* b_fopen(const char* path, const char* mode) {
    if (strncmp(path, "/proc/", 6) == 0 || strncmp(path, "/sys/", 5) == 0) {
        size_t size;
        char* data = vfs_generate(path, &size);
        if (!data) {
            LOGI("fopen(%s): no such virtual file", path);
            errno = ENOENT;
            return NULL;
        }
        // The buffer lives as long as the stream; a few hundred bytes per
        // open of a /proc file is not worth tracking.
        FILE* f = fmemopen(data, size ? size : 1, "r");
        if (!f)
            free(data);
        return f;
    }
    extern int b_open(const char* path, int flags, ...);
    const int fd = b_open(path, stream_flags(mode), 0666);
    if (fd < 0) {
        LOGI("fopen(%s, %s) failed: errno %d", path, mode, errno);
        return NULL;
    }
    FILE* f = stream_on_fd(fd, mode);
    if (!f) {
        b_close(fd);
        errno = 12;   // ENOMEM
    }
    return f;
}

FILE* b_fdopen(int fd, const char* mode) {
    if (fd_is_internal(fd))
        return stream_on_fd(fd, mode);
    FILE* f = fdopen(fd, mode);
    if (!f)
        bionic_set_errno_from_newlib();
    return f;
}

int b_fclose(FILE* f) {
    if (std_index(f) >= 0)
        return 0;
    int rc = fclose(f);
    if (rc != 0)
        bionic_set_errno_from_newlib();
    return rc;
}

/* ---- writing ---- */

int b_vfprintf(FILE* f, const char* fmt, va_list ap) {
    const int idx = std_index(f);
    if (idx == 1 || idx == 2)
        return std_vprintf(idx, fmt, ap);
    return vfprintf(fp_from_bionic(f), fmt, ap);
}

int b_fprintf(FILE* f, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = b_vfprintf(f, fmt, ap);
    va_end(ap);
    return n;
}

int b_printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = std_vprintf(1, fmt, ap);
    va_end(ap);
    return n;
}

int b_fputs(const char* s, FILE* f) {
    const int idx = std_index(f);
    if (idx == 1 || idx == 2) {
        std_put(idx, s, strlen(s));
        return 0;
    }
    return fputs(s, fp_from_bionic(f));
}

int b_fputc(int c, FILE* f) {
    const int idx = std_index(f);
    if (idx == 1 || idx == 2) {
        const char ch = (char)c;
        std_put(idx, &ch, 1);
        return (unsigned char)c;
    }
    return fputc(c, fp_from_bionic(f));
}

size_t b_fwrite(const void* p, size_t size, size_t n, FILE* f) {
    const int idx = std_index(f);
    if (idx == 1 || idx == 2) {
        std_put(idx, p, size * n);
        return n;
    }
    return fwrite(p, size, n, fp_from_bionic(f));
}

int b_fflush(FILE* f) {
    if (!f)
        return fflush(NULL);
    if (std_index(f) >= 0)
        return 0;
    return fflush(f);
}

/* ---- reading and positioning ---- */

size_t b_fread(void* p, size_t size, size_t n, FILE* f) { return fread(p, size, n, fp_from_bionic(f)); }
int b_fgetc(FILE* f) { return fgetc(fp_from_bionic(f)); }
char* b_fgets(char* s, int n, FILE* f) { return fgets(s, n, fp_from_bionic(f)); }
int b_feof(FILE* f) { return feof(fp_from_bionic(f)); }
int b_ferror(FILE* f) { return ferror(fp_from_bionic(f)); }
int b_fileno(FILE* f) {
    mutexLock(&g_cookie_lock);
    for (int i = 0; i < MAX_COOKIES; i++)
        if (g_cookie[i].f == f) {
            const int fd = g_cookie[i].fd;
            mutexUnlock(&g_cookie_lock);
            return fd;
        }
    mutexUnlock(&g_cookie_lock);
    return fileno(fp_from_bionic(f));
}
int b_fseek(FILE* f, long off, int whence) { return fseek(fp_from_bionic(f), off, whence); }
int b_fseeko(FILE* f, off_t off, int whence) { return fseeko(fp_from_bionic(f), off, whence); }
long b_ftell(FILE* f) { return ftell(fp_from_bionic(f)); }
off_t b_ftello(FILE* f) { return ftello(fp_from_bionic(f)); }

int b_setvbuf(FILE* f, char* buf, int mode, size_t size) {
    if (std_index(f) >= 0)
        return 0;
    // _IOFBF/_IOLBF/_IONBF are 0/1/2 in both.
    return setvbuf(f, buf, mode, size);
}

void stdio_init(void) {
    mutexInit(&g_line_lock);
    mutexInit(&g_cookie_lock);
}
