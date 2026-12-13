/* SPDX-License-Identifier: MIT
 * osrsnx: shared definitions.
 */
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OSRSNX_DIR        "sdmc:/switch/osrsnx"
#define OSRSNX_LOG        OSRSNX_DIR "/log.txt"
#define OSRSNX_BASE_APK   OSRSNX_DIR "/base.apk"
#define OSRSNX_SPLIT_APK  OSRSNX_DIR "/split_config.arm64_v8a.apk"
#define OSRSNX_DATA_DIR   OSRSNX_DIR "/data"
#define OSRSNX_FILES_DIR  OSRSNX_DATA_DIR "/files"
#define OSRSNX_CACHE_DIR  OSRSNX_DATA_DIR "/cache"
#define OSRSNX_OBB_DIR    OSRSNX_DATA_DIR "/obb"
#define OSRSNX_EXT_DIR    OSRSNX_DATA_DIR "/external"

#define ENGINE_LIB_PATH   "lib/arm64-v8a/liblibs.hal.system.osclient.so"
#define ENGINE_LIB_NAME   "liblibs.hal.system.osclient.so"
#define PACKAGE_NAME      "com.jagex.oldscape.android"

/* ---- log.c ---- */
void log_init(const char* path);
void log_close(void);
void log_write(const char* tag, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void log_vwrite(const char* tag, const char* fmt, va_list ap);
void log_flush(void);
/// now_ns() at log_init: the zero of the log's timestamps.
uint64_t log_start_ns(void);
/// Sends osrsnx's own stdout/stderr (Mesa, libounce) to the log.
void log_capture_stdio(void);
/// From a dying thread: the log stops waiting long for its lock.
void log_set_force(void);
/// Logs, flushes and ends the program. Safe from any thread.
void fatal(const char* fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));

#define LOGI(...) log_write("osrsnx", __VA_ARGS__)
#define LOGW(...) log_write("osrsnx:W", __VA_ARGS__)
#define LOGE(...) log_write("osrsnx:E", __VA_ARGS__)

/// Logs a message once per call site (for shims hit in hot loops).
#define LOG_ONCE(...) do { static bool _done; if (!_done) { _done = true; log_write("osrsnx:once", __VA_ARGS__); } } while (0)

/* ---- watch.c: the hang watchdog ---- */
void watch_init(void);
void watch_start(void);
void watch_wait_begin(const char* what, uintptr_t caller, uintptr_t obj, uintptr_t detail);
void watch_wait_end(void);
void watch_jni(const char* cls, const char* name);
void watch_thread_start(uintptr_t entry);
void watch_thread_exit(void);
void watch_describe_handle(uint32_t handle);
void watch_dump_threads(const char* why);
/// The flight recorder (watch.c): reads sdmc:/switch/osrsnx/notrace.
void trace_init(void);
/// The address the engine's PLT slot for an import should hold: a recording
/// trampoline in front of target, or target itself.
void* trace_wrap(const char* name, void* target);
typedef struct { int active; } WatchGuard;
static inline void watch_guard_end(WatchGuard* g) { if (g->active) watch_wait_end(); }
/// At the top of a shim that can block: marks the thread as waiting in it,
/// called from the engine address the shim returns to, until it returns.
#define WATCH_WAIT(what, obj, detail)                                                   \
    WatchGuard _watch_guard __attribute__((cleanup(watch_guard_end))) = {1};          \
    watch_wait_begin(what, (uintptr_t)__builtin_return_address(0), (uintptr_t)(obj),  \
                     (uintptr_t)(detail))

/* ---- crash.c ---- */
/// "engine+0x... (symbol+0x...)", "osrsnx+0x..." or the bare address.
void addr_describe(char* out, size_t n, uintptr_t addr);
/// Logs a frame-pointer backtrace (pc and lr first, when not 0).
void crash_log_backtrace(uintptr_t fp, uintptr_t pc, uintptr_t lr);
/// Starts the crash self-test when sdmc:/switch/osrsnx/crashtest exists.
void crash_selftest_start(void);

/* ---- bionic_pthread.c ---- */
/// Gives the calling thread a bionic TLS block in TPIDR_EL0 (stack canary at +0x28).
void bionic_tls_setup(const char* who);

/* ---- netlog.c: the live stream to the PC ---- */
void netlog_prepare(void);
void netlog_init(void);
bool netlog_active(void);
void netlog_push(const char* data, size_t len);
void netlog_pump(void);

/* ---- util ---- */
/// Creates every directory of a path (like mkdir -p). Returns 0 or -1.
int mkdirs(const char* path);
/// Monotonic nanoseconds since boot.
uint64_t now_ns(void);
