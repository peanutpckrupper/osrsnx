/* SPDX-License-Identifier: MIT
 * osrsnx: the log file. Every line is flushed, so a crash keeps what came
 * before it.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef OSRSNX_HOST
#include <sys/iosupport.h>
#endif
#include <sys/stat.h>
#include <switch.h>

#include "osrsnx.h"

static FILE* g_log;
static Mutex g_log_lock;
/// Set when a thread is dying (CPU exception, abort): the log lock may be
/// held by the thread that died, so a writer waits for it only briefly.
static volatile bool g_log_force;

static void log_lock(void) {
    if (!g_log_force) {
        mutexLock(&g_log_lock);
        return;
    }
    for (int i = 0; i < 200; i++) {
        if (mutexTryLock(&g_log_lock))
            return;
        svcSleepThread(1000000);
    }
    // Still held: write without it rather than lose the report.
}

static void log_unlock(void) {
    if (mutexIsLockedByCurrentThread(&g_log_lock))
        mutexUnlock(&g_log_lock);
}

void log_set_force(void) {
    g_log_force = true;
}

/* osrsnx's own stdout and stderr: the GL/Vulkan driver (Mesa: zink, NVK) and
 * libounce report errors there. Each write becomes a log line. */
#ifdef OSRSNX_HOST
void log_capture_stdio(void) {}
#else
static ssize_t stdio_to_log(struct _reent* r, void* fd, const char* ptr, size_t len) {
    (void)r;
    (void)fd;
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || ptr[i] == '\n') {
            if (i > start)
                log_write("stdio", "%.*s", (int)(i - start), ptr + start);
            start = i + 1;
        }
    }
    return (ssize_t)len;
}

static const devoptab_t g_stdio_dev = {
    .name = "osrsnxlog",
    .write_r = stdio_to_log,
};

void log_capture_stdio(void) {
    devoptab_list[STD_OUT] = &g_stdio_dev;
    devoptab_list[STD_ERR] = &g_stdio_dev;
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
}
#endif
static uint64_t g_start_ns;

uint64_t now_ns(void) {
    return armTicksToNs(armGetSystemTick());
}

int mkdirs(const char* path) {
    char buf[512];
    size_t len = strlen(path);
    if (len >= sizeof(buf))
        return -1;
    memcpy(buf, path, len + 1);
    for (char* p = buf; *p; p++) {
        if (*p != '/' || p == buf || p[-1] == ':')
            continue;
        *p = 0;
        mkdir(buf, 0777);
        *p = '/';
    }
    if (mkdir(buf, 0777) != 0 && errno != EEXIST) {
        struct stat st;
        if (stat(buf, &st) != 0 || !S_ISDIR(st.st_mode))
            return -1;
    }
    return 0;
}

uint64_t log_start_ns(void) {
    return g_start_ns;
}

void log_init(const char* path) {
    mutexInit(&g_log_lock);
    g_start_ns = now_ns();
    g_log = fopen(path, "w");
}

void log_close(void) {
    log_lock();
    if (g_log)
        fclose(g_log);
    g_log = NULL;
    log_unlock();
}

void log_vwrite(const char* tag, const char* fmt, va_list ap) {
    if (!g_log)
        return;
    char line[2049];   // room for the newline the stream adds
    const uint64_t ms = (now_ns() - g_start_ns) / 1000000ULL;
    int n = snprintf(line, sizeof(line), "[%6llu.%03llu] [%08x] %s: ",
                     (unsigned long long)(ms / 1000), (unsigned long long)(ms % 1000),
                     (unsigned)threadGetCurHandle(), tag);
    if (n < 0)
        n = 0;
    if ((size_t)n < sizeof(line))
        vsnprintf(line + n, sizeof(line) - n, fmt, ap);
    line[sizeof(line) - 1] = 0;
    size_t len = strlen(line);
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        line[--len] = 0;
    line[len] = '\n';
    netlog_push(line, len + 1);
    line[len] = 0;
    log_lock();
    if (g_log) {
        fputs(line, g_log);
        fputc('\n', g_log);
        fflush(g_log);
    }
    log_unlock();
}

void log_write(const char* tag, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vwrite(tag, fmt, ap);
    va_end(ap);
}

void log_flush(void) {
    log_lock();
    if (g_log)
        fflush(g_log);
    log_unlock();
}

void fatal(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vwrite("osrsnx:FATAL", fmt, ap);
    va_end(ap);
    log_close();
    // exit() runs the program's exit path (libounce closes the GPU and the
    // services) from whichever thread calls it.
    exit(1);
}
