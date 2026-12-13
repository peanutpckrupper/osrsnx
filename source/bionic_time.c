/* SPDX-License-Identifier: MIT
 * osrsnx: time.
 *
 * bionic's struct tm has two more fields than newlib's (tm_gmtoff, tm_zone),
 * so every function that takes or returns one converts it. Local time comes
 * from the console's own time zone rule.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

static void tm_to_newlib(const struct b_tm* b, struct tm* t) {
    memset(t, 0, sizeof(*t));
    t->tm_sec = b->tm_sec;
    t->tm_min = b->tm_min;
    t->tm_hour = b->tm_hour;
    t->tm_mday = b->tm_mday;
    t->tm_mon = b->tm_mon;
    t->tm_year = b->tm_year;
    t->tm_wday = b->tm_wday;
    t->tm_yday = b->tm_yday;
    t->tm_isdst = b->tm_isdst;
}

static void tm_to_bionic(const struct tm* t, struct b_tm* b, long gmtoff, const char* zone) {
    b->tm_sec = t->tm_sec;
    b->tm_min = t->tm_min;
    b->tm_hour = t->tm_hour;
    b->tm_mday = t->tm_mday;
    b->tm_mon = t->tm_mon;
    b->tm_year = t->tm_year;
    b->tm_wday = t->tm_wday;
    b->tm_yday = t->tm_yday;
    b->tm_isdst = t->tm_isdst;
    b->tm_gmtoff = gmtoff;
    b->tm_zone = zone;
}

struct b_tm* b_gmtime_r(const time_t* t, struct b_tm* out) {
    struct tm tmp;
    if (!gmtime_r(t, &tmp))
        return NULL;
    tm_to_bionic(&tmp, out, 0, "UTC");
    return out;
}

struct b_tm* b_gmtime(const time_t* t) {
    static __thread struct b_tm tm;
    return b_gmtime_r(t, &tm);
}

/* The console's zone names, kept for tm_zone, which points at them. */
static char g_zone_names[2][8];

struct b_tm* b_localtime_r(const time_t* t, struct b_tm* out) {
    TimeCalendarTime cal;
    TimeCalendarAdditionalInfo info;
    if (R_SUCCEEDED(timeToCalendarTimeWithMyRule((u64)*t, &cal, &info))) {
        struct tm tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.tm_year = cal.year - 1900;
        tmp.tm_mon = cal.month - 1;
        tmp.tm_mday = cal.day;
        tmp.tm_hour = cal.hour;
        tmp.tm_min = cal.minute;
        tmp.tm_sec = cal.second;
        tmp.tm_wday = (int)info.wday;
        tmp.tm_yday = (int)info.yday;
        tmp.tm_isdst = info.DST ? 1 : 0;
        char* zone = g_zone_names[info.DST ? 1 : 0];
        memcpy(zone, info.timezoneName, sizeof(info.timezoneName));
        zone[sizeof(g_zone_names[0]) - 1] = 0;
        tm_to_bionic(&tmp, out, info.offset, zone);
        return out;
    }
    return b_gmtime_r(t, out);
}

struct b_tm* b_localtime(const time_t* t) {
    static __thread struct b_tm tm;
    return b_localtime_r(t, &tm);
}

time_t b_timegm(struct b_tm* b) {
    struct tm t;
    tm_to_newlib(b, &t);
    t.tm_isdst = 0;
    // newlib has no timegm; with no TZ set, mktime works in UTC.
    time_t r = mktime(&t);
    tm_to_bionic(&t, b, 0, "UTC");
    return r;
}

time_t b_mktime(struct b_tm* b) {
    // Local time: find the console zone's offset at about that time.
    struct tm t;
    tm_to_newlib(b, &t);
    t.tm_isdst = 0;
    time_t guess = mktime(&t);   // as if UTC
    struct b_tm local;
    long off = 0;
    if (b_localtime_r(&guess, &local))
        off = local.tm_gmtoff;
    time_t r = guess - off;
    b_localtime_r(&r, b);
    return r;
}

size_t b_strftime(char* s, size_t max, const char* fmt, const struct b_tm* b) {
    struct tm t;
    tm_to_newlib(b, &t);
    return strftime(s, max, fmt, &t);
}

size_t b_strftime_l(char* s, size_t max, const char* fmt, const struct b_tm* b, locale_t loc) {
    (void)loc;   // the engine's locales are all "C"
    return b_strftime(s, max, fmt, b);
}

/* ---- clocks ---- */

int b_clock_gettime(int clk, struct timespec* ts) {
    switch (clk) {
    case B_CLOCK_REALTIME:
    case B_CLOCK_REALTIME_COARSE:
        if (clock_gettime(CLOCK_REALTIME, ts) != 0) {
            bionic_set_errno_from_newlib();
            return -1;
        }
        return 0;
    case B_CLOCK_MONOTONIC:
    case B_CLOCK_MONOTONIC_RAW:
    case B_CLOCK_MONOTONIC_COARSE:
    case B_CLOCK_BOOTTIME: {
        const uint64_t ns = now_ns();
        ts->tv_sec = (time_t)(ns / 1000000000ULL);
        ts->tv_nsec = (long)(ns % 1000000000ULL);
        return 0;
    }
    case B_CLOCK_PROCESS_CPUTIME_ID:
    case B_CLOCK_THREAD_CPUTIME_ID: {
        // Horizon counts no CPU time per process; the engine uses these only
        // for profiling, and the monotonic clock serves that.
        LOG_ONCE("clock_gettime(%d): CPU-time clocks use the monotonic clock", clk);
        const uint64_t ns = now_ns();
        ts->tv_sec = (time_t)(ns / 1000000000ULL);
        ts->tv_nsec = (long)(ns % 1000000000ULL);
        return 0;
    }
    default:
        errno = EINVAL;
        return -1;
    }
}

int b_gettimeofday(struct b_timeval* tv, void* tz) {
    (void)tz;
    struct timespec ts;
    if (b_clock_gettime(B_CLOCK_REALTIME, &ts) != 0)
        return -1;
    tv->tv_sec = ts.tv_sec;
    tv->tv_usec = ts.tv_nsec / 1000;
    return 0;
}

int b_nanosleep(const struct timespec* req, struct timespec* rem) {
    WATCH_WAIT("nanosleep", req ? req->tv_sec : 0, req ? req->tv_nsec : 0);
    if (!req || req->tv_nsec < 0 || req->tv_nsec >= 1000000000L || req->tv_sec < 0) {
        errno = EINVAL;
        return -1;
    }
    svcSleepThread((s64)req->tv_sec * 1000000000LL + req->tv_nsec);
    if (rem) {
        rem->tv_sec = 0;
        rem->tv_nsec = 0;
    }
    return 0;
}

int b_usleep(unsigned long usec) {
    WATCH_WAIT("usleep", usec, 0);
    svcSleepThread((s64)usec * 1000LL);
    return 0;
}

unsigned b_sleep(unsigned sec) {
    WATCH_WAIT("sleep", sec, 0);
    svcSleepThread((s64)sec * 1000000000LL);
    return 0;
}

long b_clock(void) {
    // CLOCKS_PER_SEC is 1000000 in bionic.
    return (long)(now_ns() / 1000ULL);
}

int b_getrusage(int who, struct b_rusage* ru) {
    (void)who;
    memset(ru, 0, sizeof(*ru));
    const uint64_t us = now_ns() / 1000ULL;
    ru->ru_utime.tv_sec = (long)(us / 1000000ULL);
    ru->ru_utime.tv_usec = (long)(us % 1000000ULL);
    u64 used = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    ru->ru_maxrss = (long)(used / 1024);
    return 0;
}
