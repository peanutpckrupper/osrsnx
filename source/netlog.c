/* SPDX-License-Identifier: MIT
 * osrsnx: the live stream to the PC.
 *
 * When hbmenu's NetLoader started osrsnx (deploy.sh), the PC's address is in
 * __nxlink_host. osrsnx connects back to it on port 28771, where deploy.sh's
 * listener (netlog_receiver.ps1) writes:
 *   console.log         every log line, as it is written
 *   console-samples.log the fast sampler's lines ("S ...")
 *   console-flight.txt  the latest flight recorder snapshot
 * A crash kills the process at once; the PC keeps everything sent before it.
 *
 * Writers append to a ring under a mutex and never block on the network; a
 * sender thread drains the ring.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <switch.h>

#include "osrsnx.h"

#define RING_BYTES (4u << 20)

static int g_sock = -1;
static char* g_ring;
static size_t g_head, g_len;      // g_len bytes from g_head, wrapping
static u64 g_dropped;
static Mutex g_ring_lock;
static Mutex g_send_lock;
static Thread g_sender;
static volatile bool g_live;

bool netlog_active(void) {
    return g_live;
}

void netlog_push(const char* data, size_t len) {
    if (!g_ring || !len)
        return;
    mutexLock(&g_ring_lock);
    if (!g_ring) {
        mutexUnlock(&g_ring_lock);
        return;
    }
    if (g_len + len > RING_BYTES) {
        g_dropped += len;
    } else {
        size_t tail = (g_head + g_len) % RING_BYTES;
        size_t first = len < RING_BYTES - tail ? len : RING_BYTES - tail;
        memcpy(g_ring + tail, data, first);
        memcpy(g_ring, data + first, len - first);
        g_len += len;
    }
    mutexUnlock(&g_ring_lock);
}

static bool send_all(const char* p, size_t n) {
    while (n) {
        ssize_t k = send(g_sock, p, n, 0);
        if (k <= 0)
            return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

/// Sends what the ring holds. From the sender thread, or from a dying thread.
void netlog_pump(void) {
    if (!g_live)
        return;
    static char chunk[64 * 1024];
    mutexLock(&g_send_lock);
    for (;;) {
        mutexLock(&g_ring_lock);
        size_t n = g_len < sizeof(chunk) ? g_len : sizeof(chunk);
        size_t first = n < RING_BYTES - g_head ? n : RING_BYTES - g_head;
        memcpy(chunk, g_ring + g_head, first);
        memcpy(chunk + first, g_ring, n - first);
        g_head = (g_head + n) % RING_BYTES;
        g_len -= n;
        const u64 dropped = g_dropped;
        g_dropped = 0;
        mutexUnlock(&g_ring_lock);
        if (dropped) {
            char note[96];
            int m = snprintf(note, sizeof(note), "[netlog] %llu bytes dropped: the network fell behind\n",
                             (unsigned long long)dropped);
            send_all(note, (size_t)m);
        }
        if (!n)
            break;
        if (!send_all(chunk, n)) {
            g_live = false;
            break;
        }
    }
    mutexUnlock(&g_send_lock);
}

static void sender(void* arg) {
    (void)arg;
    while (g_live) {
        netlog_pump();
        svcSleepThread(3000000ULL);
    }
}

/// Before the first log line: with a PC to stream to, lines queue in the
/// ring from the start and go out once the socket is up.
void netlog_prepare(void) {
    mutexInit(&g_ring_lock);
    mutexInit(&g_send_lock);
    if (__nxlink_host.s_addr)
        g_ring = malloc(RING_BYTES);
}

static void drop_ring(void) {
    mutexLock(&g_ring_lock);
    free(g_ring);
    g_ring = NULL;
    g_len = 0;
    mutexUnlock(&g_ring_lock);
}

void netlog_init(void) {
    if (!__nxlink_host.s_addr) {
        LOGI("netlog: not started by the NetLoader; the log is on the SD card only");
        return;
    }
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (!g_ring || s < 0) {
        LOGE("netlog: no socket (errno %d)", errno);
        drop_ring();
        return;
    }
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(NXLINK_CLIENT_PORT);
    addr.sin_addr = __nxlink_host;
    // Connect with a timeout: no listener must not stall the start.
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    int rc = connect(s, (struct sockaddr*)&addr, sizeof(addr));
    if (rc < 0 && errno == EINPROGRESS) {
        struct pollfd p = {s, POLLOUT, 0};
        int err = 0;
        socklen_t el = sizeof(err);
        rc = (poll(&p, 1, 3000) == 1 && getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0) ? 0 : -1;
    }
    if (rc < 0) {
        close(s);
        drop_ring();
        LOGW("netlog: %s:%d is not listening; the log is on the SD card only", inet_ntoa(__nxlink_host),
             NXLINK_CLIENT_PORT);
        return;
    }
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) & ~O_NONBLOCK);
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    g_sock = s;
    g_live = true;
    if (R_SUCCEEDED(threadCreate(&g_sender, sender, NULL, NULL, 0x10000, 0x2B, -2)))
        threadStart(&g_sender);
    LOGI("netlog: streaming to %s:%d", inet_ntoa(__nxlink_host), NXLINK_CLIENT_PORT);
}
