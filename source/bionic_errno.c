/* SPDX-License-Identifier: MIT
 * osrsnx: errno. The engine reads errno through __errno(), which returns
 * newlib's per-thread errno. newlib numbers its errors differently from
 * Linux above ERANGE, so every shim that can fail translates its error to the
 * Linux number before it returns. The table is generated from bionic's
 * asm-generic errno headers, keyed by newlib's names.
 */
#include <errno.h>
#include <stddef.h>

#include "bionic.h"

static const struct { int newlib; int linux_; } g_errno_map[] = {
#ifdef E2BIG
    {E2BIG, 7},
#endif
#ifdef EACCES
    {EACCES, 13},
#endif
#ifdef EADDRINUSE
    {EADDRINUSE, 98},
#endif
#ifdef EADDRNOTAVAIL
    {EADDRNOTAVAIL, 99},
#endif
#ifdef EADV
    {EADV, 68},
#endif
#ifdef EAFNOSUPPORT
    {EAFNOSUPPORT, 97},
#endif
#ifdef EAGAIN
    {EAGAIN, 11},
#endif
#ifdef EALREADY
    {EALREADY, 114},
#endif
#ifdef EBADE
    {EBADE, 52},
#endif
#ifdef EBADF
    {EBADF, 9},
#endif
#ifdef EBADFD
    {EBADFD, 77},
#endif
#ifdef EBADMSG
    {EBADMSG, 74},
#endif
#ifdef EBADR
    {EBADR, 53},
#endif
#ifdef EBADRQC
    {EBADRQC, 56},
#endif
#ifdef EBADSLT
    {EBADSLT, 57},
#endif
#ifdef EBFONT
    {EBFONT, 59},
#endif
#ifdef EBUSY
    {EBUSY, 16},
#endif
#ifdef ECANCELED
    {ECANCELED, 125},
#endif
#ifdef ECHILD
    {ECHILD, 10},
#endif
#ifdef ECHRNG
    {ECHRNG, 44},
#endif
#ifdef ECOMM
    {ECOMM, 70},
#endif
#ifdef ECONNABORTED
    {ECONNABORTED, 103},
#endif
#ifdef ECONNREFUSED
    {ECONNREFUSED, 111},
#endif
#ifdef ECONNRESET
    {ECONNRESET, 104},
#endif
#ifdef EDEADLK
    {EDEADLK, 35},
#endif
#ifdef EDEADLOCK
    {EDEADLOCK, 35},
#endif
#ifdef EDESTADDRREQ
    {EDESTADDRREQ, 89},
#endif
#ifdef EDOM
    {EDOM, 33},
#endif
#ifdef EDOTDOT
    {EDOTDOT, 73},
#endif
#ifdef EDQUOT
    {EDQUOT, 122},
#endif
#ifdef EEXIST
    {EEXIST, 17},
#endif
#ifdef EFAULT
    {EFAULT, 14},
#endif
#ifdef EFBIG
    {EFBIG, 27},
#endif
#ifdef EHOSTDOWN
    {EHOSTDOWN, 112},
#endif
#ifdef EHOSTUNREACH
    {EHOSTUNREACH, 113},
#endif
#ifdef EIDRM
    {EIDRM, 43},
#endif
#ifdef EILSEQ
    {EILSEQ, 84},
#endif
#ifdef EINPROGRESS
    {EINPROGRESS, 115},
#endif
#ifdef EINTR
    {EINTR, 4},
#endif
#ifdef EINVAL
    {EINVAL, 22},
#endif
#ifdef EIO
    {EIO, 5},
#endif
#ifdef EISCONN
    {EISCONN, 106},
#endif
#ifdef EISDIR
    {EISDIR, 21},
#endif
#ifdef EL2HLT
    {EL2HLT, 51},
#endif
#ifdef EL2NSYNC
    {EL2NSYNC, 45},
#endif
#ifdef EL3HLT
    {EL3HLT, 46},
#endif
#ifdef EL3RST
    {EL3RST, 47},
#endif
#ifdef ELIBACC
    {ELIBACC, 79},
#endif
#ifdef ELIBBAD
    {ELIBBAD, 80},
#endif
#ifdef ELIBEXEC
    {ELIBEXEC, 83},
#endif
#ifdef ELIBMAX
    {ELIBMAX, 82},
#endif
#ifdef ELIBSCN
    {ELIBSCN, 81},
#endif
#ifdef ELNRNG
    {ELNRNG, 48},
#endif
#ifdef ELOOP
    {ELOOP, 40},
#endif
#ifdef EMFILE
    {EMFILE, 24},
#endif
#ifdef EMLINK
    {EMLINK, 31},
#endif
#ifdef EMSGSIZE
    {EMSGSIZE, 90},
#endif
#ifdef EMULTIHOP
    {EMULTIHOP, 72},
#endif
#ifdef ENAMETOOLONG
    {ENAMETOOLONG, 36},
#endif
#ifdef ENETDOWN
    {ENETDOWN, 100},
#endif
#ifdef ENETRESET
    {ENETRESET, 102},
#endif
#ifdef ENETUNREACH
    {ENETUNREACH, 101},
#endif
#ifdef ENFILE
    {ENFILE, 23},
#endif
#ifdef ENOANO
    {ENOANO, 55},
#endif
#ifdef ENOBUFS
    {ENOBUFS, 105},
#endif
#ifdef ENOCSI
    {ENOCSI, 50},
#endif
#ifdef ENODATA
    {ENODATA, 61},
#endif
#ifdef ENODEV
    {ENODEV, 19},
#endif
#ifdef ENOENT
    {ENOENT, 2},
#endif
#ifdef ENOEXEC
    {ENOEXEC, 8},
#endif
#ifdef ENOLCK
    {ENOLCK, 37},
#endif
#ifdef ENOLINK
    {ENOLINK, 67},
#endif
#ifdef ENOMEDIUM
    {ENOMEDIUM, 123},
#endif
#ifdef ENOMEM
    {ENOMEM, 12},
#endif
#ifdef ENOMSG
    {ENOMSG, 42},
#endif
#ifdef ENONET
    {ENONET, 64},
#endif
#ifdef ENOPKG
    {ENOPKG, 65},
#endif
#ifdef ENOPROTOOPT
    {ENOPROTOOPT, 92},
#endif
#ifdef ENOSPC
    {ENOSPC, 28},
#endif
#ifdef ENOSR
    {ENOSR, 63},
#endif
#ifdef ENOSTR
    {ENOSTR, 60},
#endif
#ifdef ENOSYS
    {ENOSYS, 38},
#endif
#ifdef ENOTBLK
    {ENOTBLK, 15},
#endif
#ifdef ENOTCONN
    {ENOTCONN, 107},
#endif
#ifdef ENOTDIR
    {ENOTDIR, 20},
#endif
#ifdef ENOTEMPTY
    {ENOTEMPTY, 39},
#endif
#ifdef ENOTRECOVERABLE
    {ENOTRECOVERABLE, 131},
#endif
#ifdef ENOTSOCK
    {ENOTSOCK, 88},
#endif
#ifdef ENOTTY
    {ENOTTY, 25},
#endif
#ifdef ENOTUNIQ
    {ENOTUNIQ, 76},
#endif
#ifdef ENXIO
    {ENXIO, 6},
#endif
#ifdef EOPNOTSUPP
    {EOPNOTSUPP, 95},
#endif
#ifdef EOVERFLOW
    {EOVERFLOW, 75},
#endif
#ifdef EOWNERDEAD
    {EOWNERDEAD, 130},
#endif
#ifdef EPERM
    {EPERM, 1},
#endif
#ifdef EPFNOSUPPORT
    {EPFNOSUPPORT, 96},
#endif
#ifdef EPIPE
    {EPIPE, 32},
#endif
#ifdef EPROTO
    {EPROTO, 71},
#endif
#ifdef EPROTONOSUPPORT
    {EPROTONOSUPPORT, 93},
#endif
#ifdef EPROTOTYPE
    {EPROTOTYPE, 91},
#endif
#ifdef ERANGE
    {ERANGE, 34},
#endif
#ifdef EREMCHG
    {EREMCHG, 78},
#endif
#ifdef EREMOTE
    {EREMOTE, 66},
#endif
#ifdef EROFS
    {EROFS, 30},
#endif
#ifdef ESHUTDOWN
    {ESHUTDOWN, 108},
#endif
#ifdef ESOCKTNOSUPPORT
    {ESOCKTNOSUPPORT, 94},
#endif
#ifdef ESPIPE
    {ESPIPE, 29},
#endif
#ifdef ESRCH
    {ESRCH, 3},
#endif
#ifdef ESRMNT
    {ESRMNT, 69},
#endif
#ifdef ESTALE
    {ESTALE, 116},
#endif
#ifdef ESTRPIPE
    {ESTRPIPE, 86},
#endif
#ifdef ETIME
    {ETIME, 62},
#endif
#ifdef ETIMEDOUT
    {ETIMEDOUT, 110},
#endif
#ifdef ETOOMANYREFS
    {ETOOMANYREFS, 109},
#endif
#ifdef ETXTBSY
    {ETXTBSY, 26},
#endif
#ifdef EUNATCH
    {EUNATCH, 49},
#endif
#ifdef EUSERS
    {EUSERS, 87},
#endif
#ifdef EWOULDBLOCK
    {EWOULDBLOCK, 11},
#endif
#ifdef EXDEV
    {EXDEV, 18},
#endif
#ifdef EXFULL
    {EXFULL, 54},
#endif
};

int bionic_errno_from_newlib(int e) {
    if (e <= 34)   // EPERM..ERANGE have the same numbers on both
        return e;
    for (size_t i = 0; i < sizeof(g_errno_map) / sizeof(g_errno_map[0]); i++)
        if (g_errno_map[i].newlib == e)
            return g_errno_map[i].linux_;
    return e;
}

void bionic_set_errno_from_newlib(void) {
    errno = bionic_errno_from_newlib(errno);
}

int* b___errno(void) {
    return &errno;
}

int bionic_errno_to_newlib(int e) {
    if (e <= 34)
        return e;
    for (size_t i = 0; i < sizeof(g_errno_map) / sizeof(g_errno_map[0]); i++)
        if (g_errno_map[i].linux_ == e)
            return g_errno_map[i].newlib;
    return e;
}
