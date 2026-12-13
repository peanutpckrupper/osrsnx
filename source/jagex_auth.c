/* SPDX-License-Identifier: MIT
 * osrsnx: the Jagex account sign-in (JagexMobileSDKWrapper.authenticateWithJagexWeb).
 *
 * On Android the Jagex mobile SDK runs AppAuth: it reads the OpenID
 * configuration of https://account.jagex.com/, opens the authorization
 * endpoint in a Custom Tab with PKCE (S256), state, nonce and prompt=login,
 * catches the redirect to com.jagex.mobilesdk.android.osrs:/oauth2redirect,
 * exchanges the code at the token endpoint (a public client: client_id in
 * the body) and hands the engine the ID token: setSSOTokenState(id_token,
 * 1499), then, once consent is settled, setSSOTokenState(id_token, -3).
 * Failures are 1401 (setup), 1402 (cancelled), 1403 (authorization).
 *
 * The tokens are kept (OSRSNX_DATA_DIR/jagex_oauth.txt), as the SDK keeps
 * them in the app's preferences, so later launches skip the browser: the
 * engine sees isUserAuthenticated() and calls requestGameToken(), which
 * refreshes the access token at <issuerUriRuneScape>/shield/oauth/token when
 * it is within a minute of expiring and fetches the game's token from
 * <issuerUriRuneScape>/public/v1/games/YCfdbvr2pM1zUYMxJRexZY/play.
 *
 * The console has no browser this can use: under kaiHEN this process is
 * Civ VII, which the web applet refuses. The page opens on a PC instead, in
 * the user's own browser, through "osrsnx Sign-in" (signin/ in the repository): it
 * finds the console (UDP 28774), asks it for the authorization URL (TCP
 * 28773), registers the redirect's scheme for the Windows user, and hands
 * the redirect back the same way. The console keeps the PKCE verifier and
 * checks the state, then exchanges the code itself.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE   // asprintf, strcasestr
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <stdarg.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <switch.h>

#include "osrsnx.h"
#include "https.h"

#define COMPANION_PORT 28773   // TCP: osrsnx Sign-in on a PC
#define DISCOVERY_PORT 28774   // UDP: how it finds the console
#define SIGN_IN_TIMEOUT_S 600   // ten minutes to sign in
#define DEFAULT_AUTH_ENDPOINT "https://account.jagex.com/oauth2/auth"
#define DEFAULT_TOKEN_ENDPOINT "https://account.jagex.com/oauth2/token"

/* Set by the engine through JagexMobileSDKWrapper.init (java.c). */
static char* g_client_id;
static char* g_client_secret;
static char* g_scope;        // the game's scopes
static char* g_auth_scope;   // with openid, for the authorization request
static char* g_redirect;
static char* g_issuer;       // issuerUriJagex: OpenID discovery
static char* g_issuer_rs;    // issuerUriRuneScape: refresh, revoke, play

static Thread g_thread;
static bool g_thread_made;
static volatile bool g_busy;
static void (*g_set_state)(const char* token, int code);

/* The SDK's ya.a: access, refresh and ID tokens, expiry, session id. */
#define STORE_PATH OSRSNX_DATA_DIR "/jagex_oauth.txt"
static Mutex g_store_lock;
static struct {
    char* access;
    char* refresh;
    char* id;
    long long expires_ms;   // the access token's expiry, ms since 1970
    char* session;
} g_tok;

static void set(char** dst, const char* v) {
    free(*dst);
    *dst = strdup(v ? v : "");
}

static long long now_ms(void) { return (long long)time(NULL) * 1000; }

static void store_save_locked(void) {
    FILE* f = fopen(STORE_PATH, "w");
    if (!f) {
        LOGW("jagexweb: cannot save %s: errno %d", STORE_PATH, errno);
        return;
    }
    fprintf(f, "access=%s\nrefresh=%s\nid=%s\nexpires=%lld\nsession=%s\n", g_tok.access, g_tok.refresh, g_tok.id,
            g_tok.expires_ms, g_tok.session);
    fclose(f);
}

static void store_load(void) {
    mutexLock(&g_store_lock);
    set(&g_tok.access, "");
    set(&g_tok.refresh, "");
    set(&g_tok.id, "");
    set(&g_tok.session, "");
    g_tok.expires_ms = 0;
    FILE* f = fopen(STORE_PATH, "r");
    if (f) {
        // Lines are key=value; a token is a few KiB at most.
        const size_t cap = 16384;
        char* line = malloc(cap);
        while (line && fgets(line, (int)cap, f)) {
            line[strcspn(line, "\r\n")] = 0;
            char* eq = strchr(line, '=');
            if (!eq)
                continue;
            *eq = 0;
            const char* v = eq + 1;
            if (!strcmp(line, "access")) set(&g_tok.access, v);
            else if (!strcmp(line, "refresh")) set(&g_tok.refresh, v);
            else if (!strcmp(line, "id")) set(&g_tok.id, v);
            else if (!strcmp(line, "session")) set(&g_tok.session, v);
            else if (!strcmp(line, "expires")) g_tok.expires_ms = atoll(v);
        }
        free(line);
        fclose(f);
        LOGI("jagexweb: saved sign-in loaded (%s)", *g_tok.access ? "signed in" : "signed out");
    }
    mutexUnlock(&g_store_lock);
}

/// The SDK's l.e(): tokens cleared, the session id kept.
static void store_clear_tokens(void) {
    mutexLock(&g_store_lock);
    set(&g_tok.access, "");
    set(&g_tok.refresh, "");
    set(&g_tok.id, "");
    g_tok.expires_ms = 0;
    store_save_locked();
    mutexUnlock(&g_store_lock);
}

/// The SDK's l.f(): a new, empty state.
static void store_reset(void) {
    mutexLock(&g_store_lock);
    set(&g_tok.access, "");
    set(&g_tok.refresh, "");
    set(&g_tok.id, "");
    set(&g_tok.session, "");
    g_tok.expires_ms = 0;
    store_save_locked();
    mutexUnlock(&g_store_lock);
}

void jagex_auth_config(const char* client_id, const char* client_secret, const char* scope, const char* redirect,
                       const char* issuer, const char* issuer_rs, void (*set_state)(const char*, int)) {
    set(&g_client_id, client_id);
    set(&g_client_secret, client_secret);
    set(&g_scope, scope);
    free(g_auth_scope);
    // The SDK asks for the game's scopes and OpenID's.
    if (asprintf(&g_auth_scope, "%s openid", scope) < 0)
        g_auth_scope = strdup("openid");
    set(&g_redirect, redirect);
    set(&g_issuer, issuer);
    set(&g_issuer_rs, issuer_rs);
    g_set_state = set_state;
    static bool inited;
    if (!inited) {
        mutexInit(&g_store_lock);
        inited = true;
    }
    store_load();
}

const char* jagex_auth_session_id(void) { return g_tok.session ? g_tok.session : ""; }
void jagex_auth_set_session_id(const char* id) {
    mutexLock(&g_store_lock);
    set(&g_tok.session, id);
    store_save_locked();
    mutexUnlock(&g_store_lock);
}

bool jagex_auth_in_progress(void) { return g_busy; }
/// The SDK's l.k(): an access token is held.
bool jagex_auth_authenticated(void) {
    mutexLock(&g_store_lock);
    const bool yes = g_tok.access && *g_tok.access;
    mutexUnlock(&g_store_lock);
    return yes;
}

/* ---- encodings ---- */

static void base64url(const u8* in, size_t n, char* out) {
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        const u32 v = (u32)in[i] << 16 | (i + 1 < n ? (u32)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = t[(v >> 18) & 63];
        out[o++] = t[(v >> 12) & 63];
        if (i + 1 < n)
            out[o++] = t[(v >> 6) & 63];
        if (i + 2 < n)
            out[o++] = t[v & 63];
    }
    out[o] = 0;
}

static void random_token(char* out, size_t bytes) {
    u8 buf[64];
    randomGet(buf, bytes);
    base64url(buf, bytes, out);
}

/// Percent-encodes s for a query or form (unreserved characters stay).
static char* urlenc(const char* s) {
    char* out = malloc(strlen(s) * 3 + 1);
    size_t o = 0;
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            o += (size_t)sprintf(out + o, "%%%02X", c);
        }
    }
    out[o] = 0;
    return out;
}

/// The value of name in a URL's query, percent-decoded; NULL if absent.
static char* query_param(const char* url, const char* name) {
    const char* q = strchr(url, '?');
    if (!q)
        return NULL;
    const size_t nl = strlen(name);
    for (const char* p = q + 1; p && *p;) {
        const char* amp = strchr(p, '&');
        const char* hash = strchr(p, '#');
        const char* end = amp ? amp : (hash ? hash : p + strlen(p));
        if ((size_t)(end - p) > nl && strncmp(p, name, nl) == 0 && p[nl] == '=') {
            const char* v = p + nl + 1;
            char* out = malloc((size_t)(end - v) + 1);
            size_t o = 0;
            for (; v < end; v++) {
                if (*v == '%' && v + 2 < end + 1 && v[1] && v[2]) {
                    out[o++] = (char)strtoul((char[3]){v[1], v[2], 0}, NULL, 16);
                    v += 2;
                } else {
                    out[o++] = *v == '+' ? ' ' : *v;
                }
            }
            out[o] = 0;
            return out;
        }
        p = amp ? amp + 1 : NULL;
    }
    return NULL;
}

/* ---- the flow ---- */

static void finish(const char* token, int code) {
    if (g_set_state)
        g_set_state(token, code);
}

/// The redirect's code for tokens at token_ep (a public client: client_id in
/// the body), checked against state; the tokens are kept. 0 with the ID
/// token, or -1 with the SDK's message for the engine.
static int exchange_code(const char* redirect, const char* state, const char* verifier, const char* token_ep,
                         char** id_token_out, char** err_out) {
    *id_token_out = NULL;
    *err_out = NULL;
    char* got_state = query_param(redirect, "state");
    char* error = query_param(redirect, "error");
    char* code = query_param(redirect, "code");
    int ret = -1;
    if (error || !code || !got_state || strcmp(got_state, state) != 0) {
        char* desc = query_param(redirect, "error_description");
        LOGW("jagexweb: authorization failed: %s%s%s", error ? error : (code ? "state mismatch" : "no code"),
             desc ? ": " : "", desc ? desc : "");
        *err_out = desc ? desc : strdup(error ? error : "");   // desc is handed over
        goto out;
    }
    char* e_code = urlenc(code);
    char* e_redirect = urlenc(g_redirect);
    char* e_client = urlenc(g_client_id);
    char* form = NULL;
    if (asprintf(&form, "grant_type=authorization_code&code=%s&redirect_uri=%s&code_verifier=%s&client_id=%s", e_code,
                 e_redirect, verifier, e_client) < 0)
        form = NULL;
    free(e_code);
    free(e_redirect);
    free(e_client);
    char* body = NULL;
    int status = 0;
    if (!form || https_request("POST", token_ep, "application/x-www-form-urlencoded", form, &body, &status) != 0) {
        *err_out = strdup("No authentication response from OAuth token request");
    } else {
        char* id_token = json_string(body, "id_token");
        if (status != 200 || !id_token || !*id_token) {
            char* e = json_string(body, "error_description");
            if (!e)
                e = json_string(body, "error");
            LOGW("jagexweb: token request: status %d: %s", status, e ? e : "(no id_token)");
            *err_out = e ? e : strdup("No authentication response from OAuth token request");
            free(id_token);
        } else {
            LOGI("jagexweb: signed in (ID token %zu characters)", strlen(id_token));
            char* access = json_string(body, "access_token");
            char* refresh = json_string(body, "refresh_token");
            char* expires = json_number(body, "expires_in");
            mutexLock(&g_store_lock);
            set(&g_tok.access, access);
            set(&g_tok.refresh, refresh);
            set(&g_tok.id, id_token);
            g_tok.expires_ms = now_ms() + (expires ? atoll(expires) : 0) * 1000;
            store_save_locked();
            mutexUnlock(&g_store_lock);
            free(access);
            free(refresh);
            free(expires);
            *id_token_out = id_token;
            ret = 0;
        }
    }
    free(body);
    free(form);
out:
    free(got_state);
    free(error);
    free(code);
    return ret;
}

/// The authorization request, as AppAuth makes it.
static char* auth_url(const char* auth_ep, const char* state, const char* nonce, const char* challenge) {
    char* e_client = urlenc(g_client_id);
    char* e_redirect = urlenc(g_redirect);
    char* e_scope = urlenc(g_auth_scope);
    char* url = NULL;
    if (asprintf(&url,
                 "%s?redirect_uri=%s&client_id=%s&response_type=code&state=%s&nonce=%s&scope=%s&prompt=login"
                 "&code_challenge=%s&code_challenge_method=S256",
                 auth_ep, e_redirect, e_client, state, nonce, e_scope, challenge) < 0)
        url = NULL;
    free(e_client);
    free(e_redirect);
    free(e_scope);
    return url;
}

static void new_pkce(char* verifier, char* challenge, char* state, char* nonce) {
    random_token(verifier, 48);   // 64 characters
    u8 digest[32];
    sha256CalculateHash(digest, verifier, strlen(verifier));
    base64url(digest, sizeof(digest), challenge);
    random_token(state, 16);
    random_token(nonce, 16);
}

/* ---- osrsnx Sign-in (the PC companion) ----
 * UDP DISCOVERY_PORT: "OSRSNX-DISCOVER 1" from anyone on the network is
 * answered "OSRSNX-HERE 1 <tcp port> <name>" while a sign-in waits.
 * TCP COMPANION_PORT, lines:
 *   HELLO 1          -> URL <authorization URL>
 *   REDIRECT <url>   -> OK, or ERR <message> (the code is spent either way)
 *   CANCEL           -> OK, and the sign-in ends as cancelled
 * Only the console that made the URL holds its PKCE verifier and state, so a
 * redirect from any other sign-in is refused. */

static int listen_on(int type, int port) {
    int fd = socket(AF_INET, type, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr*)&a, sizeof(a)) != 0 || (type == SOCK_STREAM && listen(fd, 2) != 0)) {
        LOGE("jagexweb: cannot listen on %s port %d: errno %d", type == SOCK_STREAM ? "TCP" : "UDP", port, errno);
        close(fd);
        return -1;
    }
    return fd;
}

static void send_line(int fd, const char* fmt, ...) {
    char* line = NULL;
    va_list ap;
    va_start(ap, fmt);
    const int n = vasprintf(&line, fmt, ap);
    va_end(ap);
    for (int done = 0; n > 0 && done < n;) {
        const ssize_t w = send(fd, line + done, (size_t)(n - done), 0);
        if (w <= 0)
            break;
        done += (int)w;
    }
    free(line);
}

/// Waits for osrsnx Sign-in. 0 when signed in (the ID token), -2 when
/// cancelled or out of time, -1 when the sign-in failed (err).
static int serve_companion(const char* url, const char* state, const char* verifier, const char* token_ep,
                           char** id_token, char** err) {
    const int udp = listen_on(SOCK_DGRAM, DISCOVERY_PORT);
    const int tcp = listen_on(SOCK_STREAM, COMPANION_PORT);
    if (tcp < 0) {
        if (udp >= 0)
            close(udp);
        *err = strdup("The console cannot wait for osrsnx Sign-in (network)");
        return -1;
    }
    {
        struct in_addr ip = {gethostid()};
        LOGI("jagexweb: waiting for osrsnx Sign-in on a PC (this console: %s, TCP %d, UDP %d)", inet_ntoa(ip),
             COMPANION_PORT, DISCOVERY_PORT);
    }
    int client = -1;
    char buf[8192];
    size_t len = 0;
    int result = -2;
    const time_t deadline = time(NULL) + SIGN_IN_TIMEOUT_S;
    while (time(NULL) < deadline) {
        fd_set rd;
        FD_ZERO(&rd);
        int top = tcp;
        FD_SET(tcp, &rd);
        if (udp >= 0) {
            FD_SET(udp, &rd);
            if (udp > top)
                top = udp;
        }
        if (client >= 0) {
            FD_SET(client, &rd);
            if (client > top)
                top = client;
        }
        struct timeval tv = {1, 0};
        if (select(top + 1, &rd, NULL, NULL, &tv) <= 0)
            continue;
        if (udp >= 0 && FD_ISSET(udp, &rd)) {
            char q[128];
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            const ssize_t n = recvfrom(udp, q, sizeof(q) - 1, 0, (struct sockaddr*)&from, &fl);
            if (n > 0) {
                q[n] = 0;
                if (strncmp(q, "OSRSNX-DISCOVER 1", 17) == 0) {
                    char a[96];
                    const int al = snprintf(a, sizeof(a), "OSRSNX-HERE 1 %d osrsnx\n", COMPANION_PORT);
                    sendto(udp, a, (size_t)al, 0, (struct sockaddr*)&from, fl);
                }
            }
        }
        if (FD_ISSET(tcp, &rd)) {
            const int c = accept(tcp, NULL, NULL);
            if (c >= 0) {
                if (client >= 0)
                    close(client);   // the newest companion wins
                client = c;
                len = 0;
            }
            continue;
        }
        if (client < 0 || !FD_ISSET(client, &rd))
            continue;
        const ssize_t n = recv(client, buf + len, sizeof(buf) - 1 - len, 0);
        if (n <= 0) {
            close(client);
            client = -1;
            continue;
        }
        len += (size_t)n;
        buf[len] = 0;
        char* nl;
        while ((nl = strchr(buf, '\n'))) {
            *nl = 0;
            if (nl > buf && nl[-1] == '\r')
                nl[-1] = 0;
            if (strncmp(buf, "HELLO ", 6) == 0) {
                LOGI("jagexweb: osrsnx Sign-in connected; it opens the sign-in page");
                send_line(client, "URL %s\n", url);
            } else if (strncmp(buf, "REDIRECT ", 9) == 0) {
                const char* redirect = buf + 9;
                char* got_state = query_param(redirect, "state");
                char* got_error = query_param(redirect, "error");
                const bool ours = got_state && strcmp(got_state, state) == 0;
                free(got_state);
                if (strncmp(redirect, g_redirect, strlen(g_redirect)) != 0) {
                    send_line(client, "ERR That is not a Jagex sign-in for this game.\n");
                } else if (!ours && !got_error) {
                    // An older page (another sign-in, a reused tab): this one
                    // still waits, so the user can simply sign in again.
                    LOGW("jagexweb: a redirect for an earlier sign-in; still waiting");
                    send_line(client, "ERR That sign-in was for an earlier request. Press Sign in again.\n");
                } else {
                    result = exchange_code(redirect, state, verifier, token_ep, id_token, err);
                    if (result == 0)
                        send_line(client, "OK\n");
                    else
                        send_line(client, "ERR %s\n", *err && **err ? *err : "Jagex refused the sign-in.");
                    free(got_error);
                    goto done;
                }
                free(got_error);
            } else if (strcmp(buf, "CANCEL") == 0) {
                send_line(client, "OK\n");
                result = -2;
                goto done;
            }
            const size_t used = (size_t)(nl - buf) + 1;
            memmove(buf, nl + 1, len - used + 1);
            len -= used;
        }
        if (len >= sizeof(buf) - 1) {   // a line longer than any redirect
            close(client);
            client = -1;
            len = 0;
        }
    }
    LOGW("jagexweb: no sign-in from osrsnx Sign-in within %d minutes", SIGN_IN_TIMEOUT_S / 60);
done:
    if (client >= 0)
        close(client);
    close(tcp);
    if (udp >= 0)
        close(udp);
    return result;
}

static void sign_in(void* arg) {
    (void)arg;
    char verifier[96], challenge[64], state[32], nonce[32];
    new_pkce(verifier, challenge, state, nonce);

    // AppAuth's discovery: the issuer's OpenID configuration.
    char* auth_ep = NULL;
    char* token_ep = NULL;
    {
        char* conf_url = NULL;
        const size_t il = strlen(g_issuer);
        if (asprintf(&conf_url, "%s%s.well-known/openid-configuration", g_issuer,
                     il && g_issuer[il - 1] == '/' ? "" : "/") > 0) {
            char* body = NULL;
            int status = 0;
            if (https_request("GET", conf_url, NULL, NULL, &body, &status) == 0 && status == 200) {
                auth_ep = json_string(body, "authorization_endpoint");
                token_ep = json_string(body, "token_endpoint");
            } else {
                LOGW("jagexweb: %s: status %d", conf_url, status);
            }
            free(body);
            free(conf_url);
        }
    }
    if (!auth_ep || !token_ep) {
        LOGW("jagexweb: no OpenID configuration; using Jagex's known endpoints");
        free(auth_ep);
        free(token_ep);
        auth_ep = strdup(DEFAULT_AUTH_ENDPOINT);
        token_ep = strdup(DEFAULT_TOKEN_ENDPOINT);
    }
    char* url = auth_url(auth_ep, state, nonce, challenge);
    LOGI("jagexweb: authorization URL: %s", url ? url : "(none)");

    char* id_token = NULL;
    char* err = NULL;
    const int r = url ? serve_companion(url, state, verifier, token_ep, &id_token, &err) : -1;
    if (r == 0) {
        // The SDK's onResult, then its consent step (settled: no CMP here).
        finish(id_token, 1499);
        finish(id_token, -3);
    } else if (r == -2) {
        finish("", 1402);   // cancelled, or no sign-in within the time
    } else {
        finish(err ? err : "", 1403);
    }
    free(id_token);
    free(err);
    free(url);
    free(auth_ep);
    free(token_ep);
    g_busy = false;
}

/// The SDK's za.b.a: "Basic base64(clientId:clientSecret)".
static char* basic_auth(void) {
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char* raw = NULL;
    if (asprintf(&raw, "%s:%s", g_client_id, g_client_secret) < 0)
        return NULL;
    const size_t n = strlen(raw);
    char* out = malloc(n * 4 / 3 + 16);
    size_t o = (size_t)sprintf(out, "Basic ");
    for (size_t i = 0; i < n; i += 3) {
        const u32 v = (u32)(u8)raw[i] << 16 | (i + 1 < n ? (u32)(u8)raw[i + 1] << 8 : 0) | (i + 2 < n ? (u8)raw[i + 2] : 0);
        out[o++] = t[(v >> 18) & 63];
        out[o++] = t[(v >> 12) & 63];
        out[o++] = i + 1 < n ? t[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? t[v & 63] : '=';
    }
    out[o] = 0;
    free(raw);
    return out;
}

/// The SDK's za.b.d: HTTP status to its result code.
static int http_result(int status) {
    if (status == 200) return 0;
    if (status == 401) return 1404;
    if (status == 404 || status == 502) return 1403;
    return -1;
}

/// The SDK's l.o: a new access token from the refresh token, at
/// issuerUriRuneScape + "/shield/oauth/token" (joined as the SDK joins them).
static bool refresh_tokens(void) {
    mutexLock(&g_store_lock);
    char* refresh = strdup(g_tok.refresh ? g_tok.refresh : "");
    mutexUnlock(&g_store_lock);
    if (!*refresh) {
        free(refresh);
        return false;
    }
    char* url = NULL;
    char* hdr = NULL;
    char* auth = basic_auth();
    char* e_refresh = urlenc(refresh);
    char* e_scope = urlenc(g_scope);
    char* e_redirect = urlenc(g_redirect);
    char* form = NULL;
    bool ok = false;
    if (auth && asprintf(&url, "%s/shield/oauth/token", g_issuer_rs) > 0 &&
        asprintf(&hdr, "Authorization: %s\r\n", auth) > 0 &&
        asprintf(&form, "refresh_token=%s&scope=%s&redirect_uri=%s&grant_type=refresh_token", e_refresh, e_scope,
                 e_redirect) > 0) {
        char* body = NULL;
        int status = 0;
        if (https_request_h("POST", url, hdr, "application/x-www-form-urlencoded", form, &body, &status) == 0 &&
            status == 200) {
            char* access = json_string(body, "access_token");
            char* new_refresh = json_string(body, "refresh_token");
            char* expires = json_number(body, "expires_in");
            char* id = json_string(body, "id_token");
            if (access && *access && new_refresh && expires) {
                mutexLock(&g_store_lock);
                set(&g_tok.access, access);
                set(&g_tok.refresh, new_refresh);
                g_tok.expires_ms = now_ms() + atoll(expires) * 1000;
                set(&g_tok.id, id ? id : "");
                store_save_locked();
                mutexUnlock(&g_store_lock);
                ok = true;
                LOGI("jagexweb: access token refreshed");
            }
            free(access);
            free(new_refresh);
            free(expires);
            free(id);
        }
        if (!ok)
            LOGW("jagexweb: refresh failed: status %d", status);
        free(body);
    }
    if (!ok)
        store_reset();   // the SDK's l$c on an error: l.f()
    free(url);
    free(hdr);
    free(auth);
    free(form);
    free(e_refresh);
    free(e_scope);
    free(e_redirect);
    free(refresh);
    return ok;
}

/// requestGameToken: fresh tokens (l.n: refreshed unless more than a minute
/// is left), then the game's token from the play endpoint, handed over as
/// setSSOTokenState(body, result).
static void game_token(void* arg) {
    (void)arg;
    mutexLock(&g_store_lock);
    const bool fresh = g_tok.access && *g_tok.access && g_tok.expires_ms > now_ms() + 60000;
    mutexUnlock(&g_store_lock);
    if (!fresh && !refresh_tokens()) {
        finish("", 1401);   // ua.h.b with an exception
        g_busy = false;
        return;
    }
    mutexLock(&g_store_lock);
    char* hdr = NULL;
    if (asprintf(&hdr, "Authorization: Bearer %s\r\n", g_tok.access) < 0)
        hdr = NULL;
    mutexUnlock(&g_store_lock);
    char* url = NULL;
    char* body = NULL;
    int status = 0;
    if (hdr && asprintf(&url, "%s/public/v1/games/YCfdbvr2pM1zUYMxJRexZY/play", g_issuer_rs) > 0 &&
        https_request_h("GET", url, hdr, NULL, NULL, &body, &status) == 0) {
        LOGI("jagexweb: game token: status %d, %zu characters", status, body ? strlen(body) : 0);
        finish(status == 200 && body ? body : "", http_result(status));
    } else {
        finish("", -1);
    }
    free(body);
    free(url);
    free(hdr);
    g_busy = false;
}

/// revokeOAuth2Credentials: the refresh token revoked at the server (the
/// result is not waited for, as in the SDK) and a new, empty state.
static void revoke_job(void* arg) {
    char* refresh = arg;
    char* url = NULL;
    char* hdr = NULL;
    char* auth = basic_auth();
    char* e_tok = urlenc(refresh);
    char* form = NULL;
    if (auth && asprintf(&url, "%s/shield/oauth/revoke", g_issuer_rs) > 0 &&
        asprintf(&hdr, "Authorization: %s\r\n", auth) > 0 &&
        asprintf(&form, "token=%s&token_type_hint=refresh_token", e_tok) > 0) {
        char* body = NULL;
        int status = 0;
        https_request_h("POST", url, hdr, "application/x-www-form-urlencoded", form, &body, &status);
        LOGI("jagexweb: refresh token revoked: status %d", status);
        free(body);
    }
    free(url);
    free(hdr);
    free(auth);
    free(e_tok);
    free(form);
    free(refresh);
    g_busy = false;
}

static bool run(void (*fn)(void*), void* arg, const char* what) {
    if (g_busy) {
        LOGW("jagexweb: %s while another request runs", what);
        return false;
    }
    if (!g_client_id || !g_redirect || !g_issuer) {
        LOGE("jagexweb: %s before JagexMobileSDKWrapper.init", what);
        return false;
    }
    if (g_thread_made) {   // the last request's thread has ended (g_busy is false)
        threadWaitForExit(&g_thread);
        threadClose(&g_thread);
        g_thread_made = false;
    }
    g_busy = true;
    memset(&g_thread, 0, sizeof(g_thread));
    Result rc = threadCreate(&g_thread, fn, arg, NULL, 0x40000, 0x2C, -2);
    if (R_SUCCEEDED(rc)) {
        g_thread_made = true;
        rc = threadStart(&g_thread);
    }
    if (R_FAILED(rc)) {
        LOGE("jagexweb: cannot start the %s thread: 0x%x", what, rc);
        g_busy = false;
        return false;
    }
    return true;
}

void jagex_auth_start(void) {
    if (!run(sign_in, NULL, "sign-in"))
        finish("", 1401);
}

void jagex_auth_request_game_token(void) {
    LOGI("jagexweb: requestGameToken");
    if (!run(game_token, NULL, "game token"))
        finish("", 1401);
}

void jagex_auth_revoke(void) {
    mutexLock(&g_store_lock);
    char* refresh = strdup(g_tok.refresh ? g_tok.refresh : "");
    const bool had = g_tok.access && *g_tok.access;
    mutexUnlock(&g_store_lock);
    if (!had) {
        free(refresh);
        return;
    }
    store_reset();
    if (!run(revoke_job, refresh, "revoke"))
        free(refresh);
}

void jagex_auth_clear_tokens(void) {
    store_clear_tokens();
}
