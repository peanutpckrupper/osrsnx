/* SPDX-License-Identifier: MIT
 * osrsnx: the Android (bionic, arm64) ABI as the engine sees it.
 *
 * The engine was compiled against bionic's headers. Where bionic's structures
 * or constants differ from Horizon's newlib/libnx ones, this header gives the
 * bionic form, prefixed b_/B_, and the shims translate at the boundary.
 * Values are from bionic's libc/include and libc/kernel/uapi (arm64).
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* ---- errno ---- */
int  bionic_errno_from_newlib(int e);   // newlib errno value -> Linux value
void bionic_set_errno_from_newlib(void); // errno = bionic_errno_from_newlib(errno)
int* b___errno(void);

/* ---- fcntl / open (asm-arm64/asm/fcntl.h, asm-generic/fcntl.h) ---- */
#define B_O_ACCMODE   00000003
#define B_O_RDONLY    00000000
#define B_O_WRONLY    00000001
#define B_O_RDWR      00000002
#define B_O_CREAT     00000100
#define B_O_EXCL      00000200
#define B_O_NOCTTY    00000400
#define B_O_TRUNC     00001000
#define B_O_APPEND    00002000
#define B_O_NONBLOCK  00004000
#define B_O_DSYNC     00010000
#define B_O_DIRECTORY 0040000
#define B_O_NOFOLLOW  0100000
#define B_O_DIRECT    0200000
#define B_O_LARGEFILE 0400000
#define B_O_CLOEXEC   02000000

#define B_F_DUPFD 0
#define B_F_GETFD 1
#define B_F_SETFD 2
#define B_F_GETFL 3
#define B_F_SETFL 4
#define B_F_DUPFD_CLOEXEC 1030
#define B_F_GETLK 5
#define B_F_SETLK 6
#define B_F_SETLKW 7
#define B_F_UNLCK 2
/// bionic's struct flock on arm64.
struct b_flock {
    short l_type;
    short l_whence;
    int64_t l_start;
    int64_t l_len;
    int l_pid;
};

/* ---- ioctl ---- */
#define B_FIONREAD  0x541B
#define B_FIONBIO   0x5421
#define B_TCGETS    0x5401
#define B_SIOCGIFADDR 0x8915

/* ---- struct stat (arm64) ---- */
struct b_stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    uint64_t __pad1;
    int64_t  st_size;
    int32_t  st_blksize;
    int32_t  __pad2;
    int64_t  st_blocks;
    struct timespec st_atim;
    struct timespec st_mtim;
    struct timespec st_ctim;
    uint32_t __unused4;
    uint32_t __unused5;
};
_Static_assert(sizeof(struct b_stat) == 128, "bionic arm64 struct stat is 128 bytes");

/* ---- dirent ---- */
struct b_dirent {
    uint64_t d_ino;
    int64_t  d_off;
    uint16_t d_reclen;
    uint8_t  d_type;
    char     d_name[256];
};
#define B_DT_UNKNOWN 0
#define B_DT_DIR     4
#define B_DT_REG     8

/* ---- struct tm ---- */
struct b_tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
    long tm_gmtoff;
    const char* tm_zone;
};

/* ---- sockets ---- */
#define B_AF_UNSPEC 0
#define B_AF_UNIX   1
#define B_AF_INET   2
#define B_AF_INET6  10

#define B_SOCK_STREAM   1
#define B_SOCK_DGRAM    2
#define B_SOCK_NONBLOCK B_O_NONBLOCK
#define B_SOCK_CLOEXEC  B_O_CLOEXEC

#define B_SOL_SOCKET    1
#define B_SO_REUSEADDR  2
#define B_SO_TYPE       3
#define B_SO_ERROR      4
#define B_SO_DONTROUTE  5
#define B_SO_BROADCAST  6
#define B_SO_SNDBUF     7
#define B_SO_RCVBUF     8
#define B_SO_KEEPALIVE  9
#define B_SO_OOBINLINE  10
#define B_SO_LINGER     13
#define B_SO_REUSEPORT  15
#define B_SO_RCVLOWAT   18
#define B_SO_SNDLOWAT   19
#define B_SO_RCVTIMEO   20
#define B_SO_SNDTIMEO   21
#define B_SO_BINDTODEVICE 25
#define B_SO_ACCEPTCONN 30

#define B_IPPROTO_IP   0
#define B_IPPROTO_TCP  6
#define B_IPPROTO_UDP  17
#define B_IPPROTO_IPV6 41

#define B_TCP_NODELAY   1
#define B_TCP_MAXSEG    2
#define B_TCP_KEEPIDLE  4
#define B_TCP_KEEPINTVL 5
#define B_TCP_KEEPCNT   6
#define B_TCP_QUICKACK  12
#define B_TCP_USER_TIMEOUT 18
#define B_TCP_NOTSENT_LOWAT 25
#define B_TCP_FASTOPEN_CONNECT 30

#define B_IP_TOS       1
#define B_IPV6_V6ONLY  26

#define B_MSG_OOB       0x1
#define B_MSG_PEEK      0x2
#define B_MSG_DONTROUTE 0x4
#define B_MSG_TRUNC     0x20
#define B_MSG_DONTWAIT  0x40
#define B_MSG_EOR       0x80
#define B_MSG_WAITALL   0x100
#define B_MSG_NOSIGNAL  0x4000

typedef uint32_t b_socklen_t;

struct b_sockaddr {
    uint16_t sa_family;
    char     sa_data[14];
};
struct b_sockaddr_in {
    uint16_t sin_family;
    uint16_t sin_port;
    uint32_t sin_addr;
    uint8_t  sin_zero[8];
};
struct b_sockaddr_in6 {
    uint16_t sin6_family;
    uint16_t sin6_port;
    uint32_t sin6_flowinfo;
    uint8_t  sin6_addr[16];
    uint32_t sin6_scope_id;
};
struct b_sockaddr_storage {
    uint16_t ss_family;
    char     __data[126];
};

struct b_addrinfo {
    int ai_flags;
    int ai_family;
    int ai_socktype;
    int ai_protocol;
    b_socklen_t ai_addrlen;
    char* ai_canonname;
    struct b_sockaddr* ai_addr;
    struct b_addrinfo* ai_next;
};

/* fd_set: 1024 bits */
#define B_FD_SETSIZE 1024
typedef struct {
    unsigned long fds_bits[B_FD_SETSIZE / (8 * sizeof(unsigned long))];
} b_fd_set;

/* ---- mmap ---- */
#define B_PROT_READ  0x1
#define B_PROT_WRITE 0x2
#define B_PROT_EXEC  0x4
#define B_MAP_SHARED    0x01
#define B_MAP_PRIVATE   0x02
#define B_MAP_FIXED     0x10
#define B_MAP_ANONYMOUS 0x20
#define B_MAP_FAILED ((void*)-1)
#define B_MREMAP_MAYMOVE 1
#define B_MREMAP_FIXED   2

/* ---- clocks ---- */
#define B_CLOCK_REALTIME 0
#define B_CLOCK_MONOTONIC 1
#define B_CLOCK_PROCESS_CPUTIME_ID 2
#define B_CLOCK_THREAD_CPUTIME_ID 3
#define B_CLOCK_MONOTONIC_RAW 4
#define B_CLOCK_REALTIME_COARSE 5
#define B_CLOCK_MONOTONIC_COARSE 6
#define B_CLOCK_BOOTTIME 7

/* ---- sysconf (bits/sysconf.h) ---- */
#define B_SC_CLK_TCK 0x0006
#define B_SC_OPEN_MAX 0x000b
#define B_SC_PAGESIZE 0x0027
#define B_SC_PAGE_SIZE 0x0028
#define B_SC_NPROCESSORS_CONF 0x0060
#define B_SC_NPROCESSORS_ONLN 0x0061
#define B_SC_PHYS_PAGES 0x0062
#define B_SC_AVPHYS_PAGES 0x0063
#define B_SC_LEVEL1_DCACHE_LINESIZE 0x0094

/* ---- getauxval ---- */
#define B_AT_PAGESZ 6
#define B_AT_HWCAP  16
#define B_AT_HWCAP2 26

/* ---- syscall numbers used by the engine (arm64) ---- */
#define B_SYS_sched_setaffinity 122
#define B_SYS_rt_sigprocmask    135
#define B_SYS_gettid            178

/* ---- locale ---- */
#define B_LC_CTYPE    0
#define B_LC_NUMERIC  1
#define B_LC_TIME     2
#define B_LC_COLLATE  3
#define B_LC_MONETARY 4
#define B_LC_MESSAGES 5
#define B_LC_ALL      6

/* ---- dlfcn ---- */
#define B_RTLD_LAZY 1
#define B_RTLD_NOW  2
#define B_RTLD_DEFAULT ((void*)0)
#define B_RTLD_NEXT    ((void*)-1L)

typedef struct {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} b_Dl_info;

struct b_dl_phdr_info {
    uint64_t dlpi_addr;
    const char* dlpi_name;
    const void* dlpi_phdr;      // const Elf64_Phdr*
    uint16_t dlpi_phnum;
    unsigned long long dlpi_adds;
    unsigned long long dlpi_subs;
    size_t dlpi_tls_modid;
    void* dlpi_tls_data;
};

/* ---- sysinfo / rusage / passwd ---- */
struct b_sysinfo {
    long uptime;
    unsigned long loads[3];
    unsigned long totalram;
    unsigned long freeram;
    unsigned long sharedram;
    unsigned long bufferram;
    unsigned long totalswap;
    unsigned long freeswap;
    uint16_t procs;
    uint16_t pad;
    unsigned long totalhigh;
    unsigned long freehigh;
    uint32_t mem_unit;
    char _f[20 - 2 * sizeof(unsigned long) - sizeof(uint32_t)];
};

struct b_timeval {
    long tv_sec;
    long tv_usec;
};
struct b_rusage {
    struct b_timeval ru_utime;
    struct b_timeval ru_stime;
    long ru_maxrss, ru_ixrss, ru_idrss, ru_isrss, ru_minflt, ru_majflt, ru_nswap,
         ru_inblock, ru_oublock, ru_msgsnd, ru_msgrcv, ru_nsignals, ru_nvcsw, ru_nivcsw;
};
struct b_passwd {
    char* pw_name;
    char* pw_passwd;
    uint32_t pw_uid;
    uint32_t pw_gid;
    char* pw_gecos;
    char* pw_dir;
    char* pw_shell;
};

/* ---- mallinfo ---- */
struct b_mallinfo {
    size_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost;
};

/* ---- pthread (bits/pthread_types.h, LP64) ---- */
typedef struct {
    uint32_t flags;
    void* stack_base;
    size_t stack_size;
    size_t guard_size;
    int32_t sched_policy;
    int32_t sched_priority;
    char __reserved[16];
} b_pthread_attr_t;
typedef struct { int32_t __private[10]; } b_pthread_mutex_t;
typedef struct { int32_t __private[12]; } b_pthread_cond_t;
typedef struct { int32_t __private[14]; } b_pthread_rwlock_t;
typedef long b_pthread_mutexattr_t;
typedef long b_pthread_condattr_t;
typedef int  b_pthread_once_t;
typedef int  b_pthread_key_t;
typedef long b_pthread_t;
_Static_assert(sizeof(b_pthread_attr_t) == 56, "bionic pthread_attr_t");
_Static_assert(sizeof(b_pthread_mutex_t) == 40, "bionic pthread_mutex_t");
_Static_assert(sizeof(b_pthread_cond_t) == 48, "bionic pthread_cond_t");
_Static_assert(sizeof(b_pthread_rwlock_t) == 56, "bionic pthread_rwlock_t");

#define B_PTHREAD_MUTEX_NORMAL     0
#define B_PTHREAD_MUTEX_RECURSIVE  1
#define B_PTHREAD_MUTEX_ERRORCHECK 2
#define B_PTHREAD_CREATE_JOINABLE  0
#define B_PTHREAD_CREATE_DETACHED  1

/* ---- signals ---- */
#define B_SIGPIPE 13
#define B_SIG_ERR ((void*)-1L)
