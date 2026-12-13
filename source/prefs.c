/* SPDX-License-Identifier: MIT
 * osrsnx: the activity's SharedPreferences, which the engine reads and
 * writes through JagexMobileSDKWrapper. Kept in a text file in the files
 * directory and written on every change (as commit() writes).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "osrsnx.h"
#include "prefs.h"

typedef struct Pref {
    char type;   // 'i', 'b', 's'
    char* key;
    char* value;
    struct Pref* next;
} Pref;

static Pref* g_prefs;
static Mutex g_prefs_lock;
static char g_path[256];

static void escape(FILE* f, const char* s) {
    for (; *s; s++) {
        if (*s == '\\') fputs("\\\\", f);
        else if (*s == '\t') fputs("\\t", f);
        else if (*s == '\n') fputs("\\n", f);
        else fputc(*s, f);
    }
}

static char* unescape(const char* s, size_t n) {
    char* out = malloc(n + 1);
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\\' && i + 1 < n) {
            i++;
            out[k++] = s[i] == 't' ? '\t' : s[i] == 'n' ? '\n' : s[i];
        } else {
            out[k++] = s[i];
        }
    }
    out[k] = 0;
    return out;
}

static void save_locked(void) {
    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.new", g_path);
    FILE* f = fopen(tmp, "w");
    if (!f) {
        LOGE("prefs: cannot write %s", tmp);
        return;
    }
    for (Pref* p = g_prefs; p; p = p->next) {
        fputc(p->type, f);
        fputc('\t', f);
        escape(f, p->key);
        fputc('\t', f);
        escape(f, p->value);
        fputc('\n', f);
    }
    fclose(f);
    remove(g_path);
    rename(tmp, g_path);
}

void prefs_init(const char* path) {
    mutexInit(&g_prefs_lock);
    snprintf(g_path, sizeof(g_path), "%s", path);
    FILE* f = fopen(path, "r");
    if (!f)
        return;
    char line[4096];
    int count = 0;
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = 0;
        char* t1 = strchr(line, '\t');
        char* t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2 || t1 != line + 1)
            continue;
        Pref* p = calloc(1, sizeof(*p));
        p->type = line[0];
        p->key = unescape(t1 + 1, (size_t)(t2 - t1 - 1));
        p->value = unescape(t2 + 1, strlen(t2 + 1));
        p->next = g_prefs;
        g_prefs = p;
        count++;
    }
    fclose(f);
    LOGI("prefs: %d values from %s", count, path);
}

static Pref* find_locked(const char* key) {
    for (Pref* p = g_prefs; p; p = p->next)
        if (strcmp(p->key, key) == 0)
            return p;
    return NULL;
}

static void set(const char* key, char type, const char* value) {
    if (!key)
        return;
    mutexLock(&g_prefs_lock);
    Pref* p = find_locked(key);
    if (!p) {
        p = calloc(1, sizeof(*p));
        p->key = strdup(key);
        p->next = g_prefs;
        g_prefs = p;
    } else {
        free(p->value);
    }
    p->type = type;
    p->value = strdup(value ? value : "");
    save_locked();
    mutexUnlock(&g_prefs_lock);
}

int prefs_get_int(const char* key, int def) {
    mutexLock(&g_prefs_lock);
    Pref* p = key ? find_locked(key) : NULL;
    int v = p && p->type == 'i' ? atoi(p->value) : def;
    mutexUnlock(&g_prefs_lock);
    return v;
}

bool prefs_get_bool(const char* key, bool def) {
    mutexLock(&g_prefs_lock);
    Pref* p = key ? find_locked(key) : NULL;
    bool v = p && p->type == 'b' ? strcmp(p->value, "1") == 0 : def;
    mutexUnlock(&g_prefs_lock);
    return v;
}

char* prefs_get_string(const char* key, const char* def) {
    mutexLock(&g_prefs_lock);
    Pref* p = key ? find_locked(key) : NULL;
    char* v = p && p->type == 's' ? strdup(p->value) : (def ? strdup(def) : NULL);
    mutexUnlock(&g_prefs_lock);
    return v;
}

void prefs_set_int(const char* key, int v) {
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", v);
    set(key, 'i', buf);
}

void prefs_set_bool(const char* key, bool v) { set(key, 'b', v ? "1" : "0"); }
void prefs_set_string(const char* key, const char* v) { set(key, 's', v); }

bool prefs_remove(const char* key) {
    if (!key)
        return false;
    mutexLock(&g_prefs_lock);
    bool found = false;
    for (Pref** pp = &g_prefs; *pp; pp = &(*pp)->next) {
        if (strcmp((*pp)->key, key) == 0) {
            Pref* p = *pp;
            *pp = p->next;
            free(p->key);
            free(p->value);
            free(p);
            found = true;
            break;
        }
    }
    if (found)
        save_locked();
    mutexUnlock(&g_prefs_lock);
    return true;
}
