/* SPDX-License-Identifier: MIT
 * osrsnx: a small HTTPS client on Horizon's ssl service (system CA store,
 * certificate and host name checked), for the Jagex sign-in's own requests.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE   // asprintf, strcasestr
#endif
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#include <switch.h>

#include "osrsnx.h"
#include "https.h"

static char* json_value(const char* json, const char* key, bool string);

static Mutex g_ssl_lock;
static bool g_ssl_ready;
static SslContext g_ctx;

static bool ssl_ready(void) {
    mutexLock(&g_ssl_lock);
    if (!g_ssl_ready) {
        Result rc = sslInitialize(3);
        if (R_SUCCEEDED(rc))
            rc = sslCreateContext(&g_ctx, SslVersion_Auto);
        if (R_FAILED(rc))
            LOGE("https: the ssl service is not available: 0x%x", rc);
        else
            g_ssl_ready = true;
    }
    mutexUnlock(&g_ssl_lock);
    return g_ssl_ready;
}

static bool split_url(const char* url, char* host, size_t hn, char* path, size_t pn) {
    if (strncmp(url, "https://", 8) != 0)
        return false;
    const char* h = url + 8;
    const char* slash = strchr(h, '/');
    size_t hl = slash ? (size_t)(slash - h) : strlen(h);
    if (hl == 0 || hl >= hn)
        return false;
    memcpy(host, h, hl);
    host[hl] = 0;
    snprintf(path, pn, "%s", slash ? slash : "/");
    return true;
}

static int connect_host(const char* host) {
    struct addrinfo hints = {0}, *res = NULL;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int rc = getaddrinfo(host, "443", &hints, &res);
    if (rc != 0 || !res) {
        LOGE("https: cannot resolve %s: %d", host, rc);
        return -1;
    }
    int fd = -1;
    for (struct addrinfo* ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0)
            continue;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
            break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0)
        LOGE("https: cannot connect to %s: errno %d", host, errno);
    return fd;
}

/// Undoes Transfer-Encoding: chunked in place; returns the new length.
static size_t dechunk(char* body, size_t len) {
    size_t in = 0, out = 0;
    while (in < len) {
        char* end;
        unsigned long n = strtoul(body + in, &end, 16);
        char* crlf = strstr(body + in, "\r\n");
        if (!crlf || end == body + in)
            break;
        in = (size_t)(crlf - body) + 2;
        if (n == 0 || in + n > len)
            break;
        memmove(body + out, body + in, n);
        out += n;
        in += n + 2;
    }
    body[out] = 0;
    return out;
}

int https_request_h(const char* method, const char* url, const char* headers, const char* content_type,
                    const char* body, char** out_body, int* out_status) {
    *out_body = NULL;
    *out_status = 0;
    char host[256], path[2048];
    if (!split_url(url, host, sizeof(host), path, sizeof(path))) {
        LOGE("https: not an https URL: %s", url);
        return -1;
    }
    if (!ssl_ready())
        return -1;
    int fd = connect_host(host);
    if (fd < 0)
        return -1;
    SslConnection conn;
    Result rc = sslContextCreateConnection(&g_ctx, &conn);
    if (R_FAILED(rc)) {
        LOGE("https: sslContextCreateConnection: 0x%x", rc);
        close(fd);
        return -1;
    }
    int ret = -1;
    char* resp = NULL;
    if (socketSslConnectionSetSocketDescriptor(&conn, fd) < 0) {   // the ssl service owns the socket from here
        LOGE("https: cannot hand the socket to the ssl service: errno %d", errno);
        close(fd);
        goto out;
    }
    if (R_FAILED(rc = sslConnectionSetHostName(&conn, host, (u32)strlen(host) + 1)) ||
        R_FAILED(rc = sslConnectionSetVerifyOption(&conn, SslVerifyOption_PeerCa | SslVerifyOption_HostName)) ||
        R_FAILED(rc = sslConnectionDoHandshake(&conn, NULL, NULL, NULL, 0))) {
        LOGE("https: TLS with %s failed: 0x%x", host, rc);
        goto out;
    }
    const size_t blen = body ? strlen(body) : 0;
    char* req = NULL;
    int rl = asprintf(&req,
                      "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: osrsnx\r\nAccept: application/json\r\n"
                      "Connection: close\r\n%s%s%s%s"
                      "Content-Length: %zu\r\n\r\n%s",
                      method, path, host, headers ? headers : "", content_type ? "Content-Type: " : "",
                      content_type ? content_type : "", content_type ? "\r\n" : "", blen, body ? body : "");
    if (rl < 0)
        goto out;
    for (int done = 0; done < rl;) {
        u32 n = 0;
        if (R_FAILED(rc = sslConnectionWrite(&conn, req + done, (u32)(rl - done), &n)) || n == 0) {
            LOGE("https: write to %s failed: 0x%x", host, rc);
            free(req);
            goto out;
        }
        done += (int)n;
    }
    free(req);
    size_t cap = 16384, len = 0;
    resp = malloc(cap);
    for (;;) {
        if (cap - len < 4096) {
            cap *= 2;
            char* r2 = realloc(resp, cap);
            if (!r2)
                goto out;
            resp = r2;
        }
        u32 n = 0;
        rc = sslConnectionRead(&conn, resp + len, (u32)(cap - len - 1), &n);
        if (R_FAILED(rc) || n == 0)
            break;   // the server closed the connection (Connection: close)
        len += n;
    }
    resp[len] = 0;
    char* hend = strstr(resp, "\r\n\r\n");
    if (strncmp(resp, "HTTP/1.", 7) != 0 || !hend) {
        LOGE("https: no HTTP response from %s (%zu bytes)", host, len);
        goto out;
    }
    *out_status = atoi(resp + 9);
    *hend = 0;
    const bool chunked = strcasestr(resp, "transfer-encoding: chunked") != NULL;
    char* b = hend + 4;
    size_t bl = len - (size_t)(b - resp);
    if (chunked)
        bl = dechunk(b, bl);
    *out_body = malloc(bl + 1);
    memcpy(*out_body, b, bl);
    (*out_body)[bl] = 0;
    ret = 0;
out:
    free(resp);
    sslConnectionClose(&conn);
    return ret;
}

int https_request(const char* method, const char* url, const char* content_type, const char* body, char** out_body,
                  int* out_status) {
    return https_request_h(method, url, NULL, content_type, body, out_body, out_status);
}

/// The string value of "key" in a flat JSON object, unescaped; NULL if absent.
char* json_string(const char* json, const char* key) {
    return json_value(json, key, true);
}

/// A number's text for "key" (e.g. "expires_in": 1800), malloc'd, or NULL.
char* json_number(const char* json, const char* key) {
    return json_value(json, key, false);
}

static char* json_value(const char* json, const char* key, bool string) {
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = json ? strstr(json, pat) : NULL;
    if (!p)
        return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ':')
        p++;
    if (!string) {
        size_t n = strspn(p, "-+.0123456789eE");
        if (!n)
            return NULL;
        return strndup(p, n);
    }
    if (*p != '"')
        return NULL;
    p++;
    char* out = malloc(strlen(p) + 1);
    size_t o = 0;
    for (; *p && *p != '"'; p++) {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case 'n': out[o++] = '\n'; break;
            case 't': out[o++] = '\t'; break;
            case 'r': out[o++] = '\r'; break;
            case 'b': out[o++] = '\b'; break;
            case 'f': out[o++] = '\f'; break;
            case 'u': {   // ASCII is all a token or URL holds
                unsigned v = (unsigned)strtoul((char[5]){p[1], p[2], p[3], p[4], 0}, NULL, 16);
                out[o++] = v < 0x80 ? (char)v : '?';
                p += 4;
                break;
            }
            default: out[o++] = *p; break;
            }
        } else {
            out[o++] = *p;
        }
    }
    out[o] = 0;
    return out;
}

void https_init(void) {
    mutexInit(&g_ssl_lock);
}
