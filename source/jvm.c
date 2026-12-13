/* SPDX-License-Identifier: MIT
 * osrsnx: the JNI function table and the object model behind it.
 */
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "jvm.h"
#include "osrsnx.h"
#include "shim.h"

#define JOBJ_MAGIC 0x4A4F424Au   // "JOBJ"

enum { K_CLASS = 1, K_INSTANCE, K_STRING, K_ARRAY };

typedef struct FieldValue {
    const char* name;
    jvalue value;
    struct FieldValue* next;
} FieldValue;

struct JObj {
    uint32_t magic;
    uint8_t kind;
    bool pinned;
    int32_t refs;
    JClass* cls;
    union {
        JClass* class_of;                  // K_CLASS
        struct {
            void* native;
            FieldValue* fields;
        } inst;                            // K_INSTANCE
        struct {
            char* utf8;
            jchar* utf16;
            jsize len16;
        } str;                             // K_STRING
        struct {
            char type;                     // element signature letter, 'L' for objects
            jsize length;
            void* data;
        } arr;                             // K_ARRAY
    };
};

struct JMethod {
    JClass* cls;
    char* name;
    char* sig;
    bool is_static;
    JImpl impl;
    void* native;          // registered by the engine
    char params[64];       // one letter per parameter ('L' for objects and arrays)
    int nparams;
    char ret;              // return type letter
    bool logged;
};

typedef struct JField {
    JClass* cls;
    char* name;
    char* sig;
    bool is_static;
    jvalue static_value;
} JField;

struct JClass {
    char* name;
    JClass* super;
    JMethod** methods;
    size_t nmethods, capmethods;
    JField** fields;
    size_t nfields, capfields;
    struct JObj* obj;
    JClass* next;
};

static JClass* g_classes;
static RMutex g_lock;          // guards the class registry
static RMutex g_monitor;       // MonitorEnter/MonitorExit

/* ------------------------------------------------------------------ */
/* Signatures                                                          */
/* ------------------------------------------------------------------ */

static void parse_sig(JMethod* m) {
    const char* p = m->sig;
    m->nparams = 0;
    m->ret = 'V';
    if (*p != '(')
        return;
    p++;
    while (*p && *p != ')') {
        char t = *p;
        if (t == '[') {
            while (*p == '[')
                p++;
            if (*p == 'L')
                while (*p && *p != ';')
                    p++;
            p++;
            t = 'L';
        } else if (t == 'L') {
            while (*p && *p != ';')
                p++;
            p++;
        } else {
            p++;
        }
        if (m->nparams < (int)sizeof(m->params))
            m->params[m->nparams++] = t;
    }
    if (*p == ')')
        p++;
    m->ret = (*p == '[') ? 'L' : *p;
}

/* ------------------------------------------------------------------ */
/* Classes                                                             */
/* ------------------------------------------------------------------ */

static struct JObj* obj_alloc(uint8_t kind, JClass* cls) {
    struct JObj* o = calloc(1, sizeof(*o));
    o->magic = JOBJ_MAGIC;
    o->kind = kind;
    o->refs = 1;
    o->cls = cls;
    return o;
}

static JClass* class_find_locked(const char* name) {
    for (JClass* c = g_classes; c; c = c->next)
        if (strcmp(c->name, name) == 0)
            return c;
    return NULL;
}

static JClass* g_class_class;
static JClass* g_string_class;
static JClass* g_object_class;

JClass* jclass_get(const char* name) {
    rmutexLock(&g_lock);
    JClass* c = class_find_locked(name);
    if (!c) {
        c = calloc(1, sizeof(*c));
        c->name = strdup(name);
        c->obj = obj_alloc(K_CLASS, g_class_class);
        c->obj->class_of = c;
        c->obj->pinned = true;
        c->next = g_classes;
        g_classes = c;
        if (g_object_class && strcmp(name, "java/lang/Object") != 0)
            c->super = g_object_class;
    }
    rmutexUnlock(&g_lock);
    return c;
}

void jclass_set_super(JClass* cls, JClass* super) { cls->super = super; }
jclass jclass_object(JClass* cls) { return cls->obj; }
const char* jclass_name(const JClass* cls) { return cls->name; }

static JMethod* method_find(JClass* cls, const char* name, const char* sig, bool is_static, bool search_super) {
    for (JClass* c = cls; c; c = search_super ? c->super : NULL) {
        for (size_t i = 0; i < c->nmethods; i++) {
            JMethod* m = c->methods[i];
            if (m->is_static == is_static && strcmp(m->name, name) == 0 && strcmp(m->sig, sig) == 0)
                return m;
        }
        if (!search_super)
            break;
    }
    return NULL;
}

static JMethod* method_add_locked(JClass* cls, const char* name, const char* sig, bool is_static) {
    if (cls->nmethods == cls->capmethods) {
        cls->capmethods = cls->capmethods ? cls->capmethods * 2 : 16;
        cls->methods = realloc(cls->methods, cls->capmethods * sizeof(*cls->methods));
    }
    JMethod* m = calloc(1, sizeof(*m));
    m->cls = cls;
    m->name = strdup(name);
    m->sig = strdup(sig);
    m->is_static = is_static;
    parse_sig(m);
    cls->methods[cls->nmethods++] = m;
    return m;
}

void jclass_def(JClass* cls, const char* name, const char* sig, bool is_static, JImpl impl) {
    rmutexLock(&g_lock);
    JMethod* m = method_find(cls, name, sig, is_static, false);
    if (!m)
        m = method_add_locked(cls, name, sig, is_static);
    m->impl = impl;
    rmutexUnlock(&g_lock);
}

static JField* field_find(JClass* cls, const char* name, bool is_static) {
    for (JClass* c = cls; c; c = c->super)
        for (size_t i = 0; i < c->nfields; i++)
            if (c->fields[i]->is_static == is_static && strcmp(c->fields[i]->name, name) == 0)
                return c->fields[i];
    return NULL;
}

static JField* field_add_locked(JClass* cls, const char* name, const char* sig, bool is_static) {
    if (cls->nfields == cls->capfields) {
        cls->capfields = cls->capfields ? cls->capfields * 2 : 16;
        cls->fields = realloc(cls->fields, cls->capfields * sizeof(*cls->fields));
    }
    JField* f = calloc(1, sizeof(*f));
    f->cls = cls;
    f->name = strdup(name);
    f->sig = strdup(sig);
    f->is_static = is_static;
    cls->fields[cls->nfields++] = f;
    return f;
}

void jclass_def_field_int(JClass* cls, const char* name, const char* sig, jvalue value, bool is_static) {
    rmutexLock(&g_lock);
    JField* f = field_find(cls, name, is_static);
    if (!f)
        f = field_add_locked(cls, name, sig, is_static);
    f->static_value = value;
    rmutexUnlock(&g_lock);
}

/* ------------------------------------------------------------------ */
/* Objects                                                             */
/* ------------------------------------------------------------------ */

static bool is_obj(jobject o) {
    return o && o->magic == JOBJ_MAGIC;
}

jobject jobj_new(JClass* cls, void* native) {
    struct JObj* o = obj_alloc(K_INSTANCE, cls);
    o->inst.native = native;
    return o;
}

JClass* jobj_class(jobject obj) {
    if (!is_obj(obj))
        return NULL;
    return obj->kind == K_CLASS ? g_class_class : obj->cls;
}

void* jobj_native(jobject obj) {
    return is_obj(obj) && obj->kind == K_INSTANCE ? obj->inst.native : NULL;
}

void jobj_set_native(jobject obj, void* native) {
    if (is_obj(obj) && obj->kind == K_INSTANCE)
        obj->inst.native = native;
}

jobject jobj_pin(jobject obj) {
    if (is_obj(obj))
        obj->pinned = true;
    return obj;
}

static FieldValue* field_value(jobject obj, const char* name, bool create) {
    for (FieldValue* v = obj->inst.fields; v; v = v->next)
        if (strcmp(v->name, name) == 0)
            return v;
    if (!create)
        return NULL;
    FieldValue* v = calloc(1, sizeof(*v));
    v->name = strdup(name);
    v->next = obj->inst.fields;
    obj->inst.fields = v;
    return v;
}

void jobj_set_field(jobject obj, const char* name, jvalue value) {
    if (!is_obj(obj) || obj->kind != K_INSTANCE)
        return;
    rmutexLock(&g_lock);
    field_value(obj, name, true)->value = value;
    rmutexUnlock(&g_lock);
}

jvalue jobj_get_field(jobject obj, const char* name) {
    jvalue r = jv_void();
    if (!is_obj(obj) || obj->kind != K_INSTANCE)
        return r;
    rmutexLock(&g_lock);
    FieldValue* v = field_value(obj, name, false);
    if (v) {
        r = v->value;
    } else {
        JField* f = field_find(obj->cls, name, false);
        if (f)
            r = f->static_value;
    }
    rmutexUnlock(&g_lock);
    return r;
}

static void obj_unref(jobject o) {
    if (!is_obj(o) || o->pinned || o->kind == K_CLASS)
        return;
    if (__atomic_sub_fetch(&o->refs, 1, __ATOMIC_ACQ_REL) > 0)
        return;
    // Instances may be referenced from fields of others; only strings and
    // arrays, which nothing else points at, are freed.
    if (o->kind == K_STRING) {
        free(o->str.utf8);
        free(o->str.utf16);
    } else if (o->kind == K_ARRAY) {
        free(o->arr.data);
    } else {
        __atomic_store_n(&o->refs, 0, __ATOMIC_RELEASE);
        return;
    }
    o->magic = 0;
    free(o);
}

static jobject obj_ref(jobject o) {
    if (is_obj(o))
        __atomic_add_fetch(&o->refs, 1, __ATOMIC_ACQ_REL);
    return o;
}

/* ------------------------------------------------------------------ */
/* Strings                                                             */
/* ------------------------------------------------------------------ */

jstring jstr_new(const char* utf8) {
    if (!utf8)
        return NULL;
    struct JObj* o = obj_alloc(K_STRING, g_string_class);
    o->str.utf8 = strdup(utf8);
    o->str.len16 = -1;
    return o;
}

const char* jstr_utf8(jstring s) {
    return is_obj(s) && s->kind == K_STRING ? s->str.utf8 : NULL;
}

/// Decodes UTF-8 (and Java's modified UTF-8) into UTF-16, cached on the string.
static void str_make_utf16(jstring s) {
    if (s->str.utf16)
        return;
    const unsigned char* p = (const unsigned char*)s->str.utf8;
    size_t n = strlen((const char*)p);
    jchar* out = malloc((n + 1) * sizeof(jchar));
    jsize k = 0;
    for (size_t i = 0; i < n;) {
        uint32_t c = p[i];
        int len = 1;
        if (c >= 0xF0 && i + 3 < n + 1) { c = ((c & 7) << 18) | ((p[i+1] & 0x3F) << 12) | ((p[i+2] & 0x3F) << 6) | (p[i+3] & 0x3F); len = 4; }
        else if (c >= 0xE0) { c = ((c & 0xF) << 12) | ((p[i+1] & 0x3F) << 6) | (p[i+2] & 0x3F); len = 3; }
        else if (c >= 0xC0) { c = ((c & 0x1F) << 6) | (p[i+1] & 0x3F); len = 2; }
        i += len;
        if (c >= 0x10000) {
            c -= 0x10000;
            out[k++] = (jchar)(0xD800 | (c >> 10));
            out[k++] = (jchar)(0xDC00 | (c & 0x3FF));
        } else {
            out[k++] = (jchar)c;
        }
    }
    out[k] = 0;
    s->str.utf16 = out;
    s->str.len16 = k;
}

static char* jstr_utf16_to_utf8(const jchar* s, jsize len) {
    char* out = malloc((size_t)len * 3 + 1);
    size_t k = 0;
    for (jsize i = 0; i < len; i++) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < len && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            i++;
        }
        if (c < 0x80) out[k++] = (char)c;
        else if (c < 0x800) { out[k++] = (char)(0xC0 | (c >> 6)); out[k++] = (char)(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out[k++] = (char)(0xE0 | (c >> 12)); out[k++] = (char)(0x80 | ((c >> 6) & 0x3F)); out[k++] = (char)(0x80 | (c & 0x3F)); }
        else { out[k++] = (char)(0xF0 | (c >> 18)); out[k++] = (char)(0x80 | ((c >> 12) & 0x3F)); out[k++] = (char)(0x80 | ((c >> 6) & 0x3F)); out[k++] = (char)(0x80 | (c & 0x3F)); }
    }
    out[k] = 0;
    return out;
}

/* ------------------------------------------------------------------ */
/* Arrays                                                              */
/* ------------------------------------------------------------------ */

static size_t elem_size(char t) {
    switch (t) {
    case 'Z': case 'B': return 1;
    case 'C': case 'S': return 2;
    case 'I': case 'F': return 4;
    case 'J': case 'D': return 8;
    default:  return sizeof(jobject);
    }
}

static JClass* array_class(char t) {
    char name[4] = {'[', t, 0, 0};
    if (t == 'L')
        return jclass_get("[Ljava/lang/Object;");
    return jclass_get(name);
}

jarray jarr_new(char type, jsize length) {
    if (length < 0)
        return NULL;
    struct JObj* o = obj_alloc(K_ARRAY, array_class(type));
    o->arr.type = type;
    o->arr.length = length;
    o->arr.data = calloc(length ? (size_t)length : 1, elem_size(type));
    return o;
}

void* jarr_data(jarray a) { return is_obj(a) && a->kind == K_ARRAY ? a->arr.data : NULL; }
jsize jarr_length(jarray a) { return is_obj(a) && a->kind == K_ARRAY ? a->arr.length : 0; }

/* ------------------------------------------------------------------ */
/* Method dispatch                                                     */
/* ------------------------------------------------------------------ */

static jvalue default_return(const JMethod* m) {
    if (m->ret == 'L' && strstr(m->sig, ")Ljava/lang/String;"))
        return jv_str("");
    return jv_void();
}

static jvalue invoke(JNIEnv* env, jobject self, JMethod* m, const jvalue* args) {
    if (!m) {
        LOGE("JNI: call through a NULL method ID");
        return jv_void();
    }
    if (!m->logged) {
        m->logged = true;
        log_write("jni", "first call: %s%s.%s%s%s", m->is_static ? "static " : "", m->cls->name, m->name, m->sig,
                  m->impl ? "" : " (no implementation: default result)");
    }
    watch_jni(m->cls->name, m->name);
    if (m->impl)
        return m->impl(env, self, args);
    return default_return(m);
}

static void args_from_va(const JMethod* m, va_list* ap, jvalue* out) {
    for (int i = 0; i < m->nparams; i++) {
        out[i].j = 0;
        switch (m->params[i]) {
        case 'Z': out[i].z = (jboolean)va_arg(*ap, int); break;
        case 'B': out[i].b = (jbyte)va_arg(*ap, int); break;
        case 'C': out[i].c = (jchar)va_arg(*ap, int); break;
        case 'S': out[i].s = (jshort)va_arg(*ap, int); break;
        case 'I': out[i].i = va_arg(*ap, jint); break;
        case 'J': out[i].j = va_arg(*ap, jlong); break;
        case 'F': out[i].f = (jfloat)va_arg(*ap, double); break;
        case 'D': out[i].d = va_arg(*ap, double); break;
        default:  out[i].l = va_arg(*ap, jobject); break;
        }
    }
}

static jvalue invoke_v(JNIEnv* env, jobject self, jmethodID mid, va_list ap) {
    JMethod* m = (JMethod*)mid;
    jvalue args[64];
    va_list copy;
    va_copy(copy, ap);
    if (m)
        args_from_va(m, &copy, args);
    va_end(copy);
    return invoke(env, self, m, args);
}

/* ------------------------------------------------------------------ */
/* The JNI functions                                                   */
/* ------------------------------------------------------------------ */

static jint j_GetVersion(JNIEnv* env) { (void)env; return JNI_VERSION_1_6; }

static jclass j_DefineClass(JNIEnv* env, const char* name, jobject loader, const jbyte* buf, jsize len) {
    (void)env; (void)loader; (void)buf; (void)len;
    LOGE("JNI DefineClass(%s): not supported", name ? name : "-");
    return NULL;
}

static jclass j_FindClass(JNIEnv* env, const char* name) {
    (void)env;
    rmutexLock(&g_lock);
    const bool known = class_find_locked(name) != NULL;
    rmutexUnlock(&g_lock);
    if (!known)
        log_write("jni", "FindClass: %s (new, no definitions)", name);
    return jclass_get(name)->obj;
}

static jmethodID j_FromReflectedMethod(JNIEnv* env, jobject m) { (void)env; (void)m; return NULL; }
static jfieldID j_FromReflectedField(JNIEnv* env, jobject f) { (void)env; (void)f; return NULL; }
static jobject j_ToReflectedMethod(JNIEnv* env, jclass c, jmethodID m, jboolean s) { (void)env; (void)c; (void)m; (void)s; return NULL; }

static JClass* class_of(jclass c) {
    return is_obj(c) && c->kind == K_CLASS ? c->class_of : NULL;
}

static jclass j_GetSuperclass(JNIEnv* env, jclass c) {
    (void)env;
    JClass* k = class_of(c);
    return k && k->super ? k->super->obj : NULL;
}

static jboolean j_IsAssignableFrom(JNIEnv* env, jclass a, jclass b) {
    (void)env;
    JClass* sub = class_of(a);
    JClass* sup = class_of(b);
    for (JClass* k = sub; k; k = k->super)
        if (k == sup)
            return JNI_TRUE;
    return sup == g_object_class;
}

static jobject j_ToReflectedField(JNIEnv* env, jclass c, jfieldID f, jboolean s) { (void)env; (void)c; (void)f; (void)s; return NULL; }

static jint j_Throw(JNIEnv* env, jthrowable t) {
    (void)env;
    LOGW("JNI Throw(%s): exceptions are logged, not raised", is_obj(t) ? t->cls->name : "?");
    return 0;
}

static jint j_ThrowNew(JNIEnv* env, jclass c, const char* msg) {
    (void)env;
    LOGW("JNI ThrowNew(%s, %s): exceptions are logged, not raised", class_of(c) ? class_of(c)->name : "?",
         msg ? msg : "");
    return 0;
}

static jthrowable j_ExceptionOccurred(JNIEnv* env) { (void)env; return NULL; }
static void j_ExceptionDescribe(JNIEnv* env) { (void)env; }
static void j_ExceptionClear(JNIEnv* env) { (void)env; }
static void j_FatalError(JNIEnv* env, const char* msg) { (void)env; fatal("JNI FatalError: %s", msg ? msg : ""); }
static jint j_PushLocalFrame(JNIEnv* env, jint n) { (void)env; (void)n; return 0; }
static jobject j_PopLocalFrame(JNIEnv* env, jobject r) { (void)env; return r; }
static jobject j_NewGlobalRef(JNIEnv* env, jobject o) { (void)env; return obj_ref(o); }
static void j_DeleteGlobalRef(JNIEnv* env, jobject o) { (void)env; obj_unref(o); }
static void j_DeleteLocalRef(JNIEnv* env, jobject o) { (void)env; obj_unref(o); }
static jboolean j_IsSameObject(JNIEnv* env, jobject a, jobject b) { (void)env; return a == b; }
static jobject j_NewLocalRef(JNIEnv* env, jobject o) { (void)env; return obj_ref(o); }
static jint j_EnsureLocalCapacity(JNIEnv* env, jint n) { (void)env; (void)n; return 0; }

static jobject j_AllocObject(JNIEnv* env, jclass c) {
    (void)env;
    JClass* k = class_of(c);
    return k ? jobj_new(k, NULL) : NULL;
}

static jobject new_object(JNIEnv* env, jclass c, jmethodID ctor, const jvalue* args) {
    JClass* k = class_of(c);
    if (!k)
        return NULL;
    jobject o = jobj_new(k, NULL);
    if (ctor)
        invoke(env, o, (JMethod*)ctor, args);
    return o;
}

static jobject j_NewObjectV(JNIEnv* env, jclass c, jmethodID m, va_list ap) {
    jvalue args[64];
    va_list copy;
    va_copy(copy, ap);
    if (m)
        args_from_va((JMethod*)m, &copy, args);
    va_end(copy);
    return new_object(env, c, m, args);
}

static jobject j_NewObject(JNIEnv* env, jclass c, jmethodID m, ...) {
    va_list ap;
    va_start(ap, m);
    jobject o = j_NewObjectV(env, c, m, ap);
    va_end(ap);
    return o;
}

static jobject j_NewObjectA(JNIEnv* env, jclass c, jmethodID m, const jvalue* args) {
    return new_object(env, c, m, args);
}

static jclass j_GetObjectClass(JNIEnv* env, jobject o) {
    (void)env;
    JClass* k = jobj_class(o);
    return k ? k->obj : NULL;
}

static jboolean j_IsInstanceOf(JNIEnv* env, jobject o, jclass c) {
    (void)env;
    if (!o)
        return JNI_TRUE;
    JClass* want = class_of(c);
    for (JClass* k = jobj_class(o); k; k = k->super)
        if (k == want)
            return JNI_TRUE;
    return want == g_object_class;
}

static jmethodID get_method(jclass c, const char* name, const char* sig, bool is_static) {
    JClass* k = class_of(c);
    if (!k) {
        LOGE("JNI Get%sMethodID(%s%s): not a class", is_static ? "Static" : "", name, sig);
        return NULL;
    }
    rmutexLock(&g_lock);
    JMethod* m = method_find(k, name, sig, is_static, true);
    if (!m) {
        m = method_add_locked(k, name, sig, is_static);
        log_write("jni", "%smethod %s.%s%s: not defined; calls return the default", is_static ? "static " : "",
                  k->name, name, sig);
    }
    rmutexUnlock(&g_lock);
    return (jmethodID)m;
}

static jmethodID j_GetMethodID(JNIEnv* env, jclass c, const char* name, const char* sig) {
    (void)env;
    return get_method(c, name, sig, false);
}

static jmethodID j_GetStaticMethodID(JNIEnv* env, jclass c, const char* name, const char* sig) {
    (void)env;
    return get_method(c, name, sig, true);
}

/* Call<Type>Method, Call<Type>MethodV and Call<Type>MethodA for each return
 * type, for instance, nonvirtual and static calls. */
#define CALLS(Name, T, field)                                                                         \
    static T j_Call##Name##MethodV(JNIEnv* env, jobject o, jmethodID m, va_list ap) {                \
        return invoke_v(env, o, m, ap).field;                                                         \
    }                                                                                                 \
    static T j_Call##Name##Method(JNIEnv* env, jobject o, jmethodID m, ...) {                        \
        va_list ap; va_start(ap, m); T r = invoke_v(env, o, m, ap).field; va_end(ap); return r;       \
    }                                                                                                 \
    static T j_Call##Name##MethodA(JNIEnv* env, jobject o, jmethodID m, const jvalue* a) {           \
        return invoke(env, o, (JMethod*)m, a).field;                                                  \
    }                                                                                                 \
    static T j_CallNonvirtual##Name##MethodV(JNIEnv* env, jobject o, jclass c, jmethodID m, va_list ap) { \
        (void)c; return invoke_v(env, o, m, ap).field;                                                \
    }                                                                                                 \
    static T j_CallNonvirtual##Name##Method(JNIEnv* env, jobject o, jclass c, jmethodID m, ...) {    \
        (void)c; va_list ap; va_start(ap, m); T r = invoke_v(env, o, m, ap).field; va_end(ap); return r; \
    }                                                                                                 \
    static T j_CallNonvirtual##Name##MethodA(JNIEnv* env, jobject o, jclass c, jmethodID m, const jvalue* a) { \
        (void)c; return invoke(env, o, (JMethod*)m, a).field;                                         \
    }                                                                                                 \
    static T j_CallStatic##Name##MethodV(JNIEnv* env, jclass c, jmethodID m, va_list ap) {           \
        return invoke_v(env, c, m, ap).field;                                                         \
    }                                                                                                 \
    static T j_CallStatic##Name##Method(JNIEnv* env, jclass c, jmethodID m, ...) {                   \
        va_list ap; va_start(ap, m); T r = invoke_v(env, c, m, ap).field; va_end(ap); return r;       \
    }                                                                                                 \
    static T j_CallStatic##Name##MethodA(JNIEnv* env, jclass c, jmethodID m, const jvalue* a) {      \
        return invoke(env, c, (JMethod*)m, a).field;                                                  \
    }

CALLS(Object, jobject, l)
CALLS(Boolean, jboolean, z)
CALLS(Byte, jbyte, b)
CALLS(Char, jchar, c)
CALLS(Short, jshort, s)
CALLS(Int, jint, i)
CALLS(Long, jlong, j)
CALLS(Float, jfloat, f)
CALLS(Double, jdouble, d)

static void j_CallVoidMethodV(JNIEnv* env, jobject o, jmethodID m, va_list ap) { invoke_v(env, o, m, ap); }
static void j_CallVoidMethod(JNIEnv* env, jobject o, jmethodID m, ...) { va_list ap; va_start(ap, m); invoke_v(env, o, m, ap); va_end(ap); }
static void j_CallVoidMethodA(JNIEnv* env, jobject o, jmethodID m, const jvalue* a) { invoke(env, o, (JMethod*)m, a); }
static void j_CallNonvirtualVoidMethodV(JNIEnv* env, jobject o, jclass c, jmethodID m, va_list ap) { (void)c; invoke_v(env, o, m, ap); }
static void j_CallNonvirtualVoidMethod(JNIEnv* env, jobject o, jclass c, jmethodID m, ...) { (void)c; va_list ap; va_start(ap, m); invoke_v(env, o, m, ap); va_end(ap); }
static void j_CallNonvirtualVoidMethodA(JNIEnv* env, jobject o, jclass c, jmethodID m, const jvalue* a) { (void)c; invoke(env, o, (JMethod*)m, a); }
static void j_CallStaticVoidMethodV(JNIEnv* env, jclass c, jmethodID m, va_list ap) { invoke_v(env, c, m, ap); }
static void j_CallStaticVoidMethod(JNIEnv* env, jclass c, jmethodID m, ...) { va_list ap; va_start(ap, m); invoke_v(env, c, m, ap); va_end(ap); }
static void j_CallStaticVoidMethodA(JNIEnv* env, jclass c, jmethodID m, const jvalue* a) { invoke(env, c, (JMethod*)m, a); }

/* ---- fields ---- */

static jfieldID get_field(jclass c, const char* name, const char* sig, bool is_static) {
    JClass* k = class_of(c);
    if (!k)
        return NULL;
    rmutexLock(&g_lock);
    JField* f = field_find(k, name, is_static);
    if (!f) {
        f = field_add_locked(k, name, sig, is_static);
        log_write("jni", "%sfield %s.%s %s: not defined; reads give 0", is_static ? "static " : "", k->name, name, sig);
    }
    rmutexUnlock(&g_lock);
    return (jfieldID)f;
}

static jfieldID j_GetFieldID(JNIEnv* env, jclass c, const char* name, const char* sig) { (void)env; return get_field(c, name, sig, false); }
static jfieldID j_GetStaticFieldID(JNIEnv* env, jclass c, const char* name, const char* sig) { (void)env; return get_field(c, name, sig, true); }

static jvalue field_get(jobject o, jfieldID fid) {
    JField* f = (JField*)fid;
    if (!f)
        return jv_void();
    if (f->is_static)
        return f->static_value;
    return jobj_get_field(o, f->name);
}

static void field_set(jobject o, jfieldID fid, jvalue v) {
    JField* f = (JField*)fid;
    if (!f)
        return;
    if (f->is_static)
        f->static_value = v;
    else
        jobj_set_field(o, f->name, v);
}

#define FIELDS(Name, T, field)                                                                       \
    static T j_Get##Name##Field(JNIEnv* env, jobject o, jfieldID f) { (void)env; return field_get(o, f).field; } \
    static void j_Set##Name##Field(JNIEnv* env, jobject o, jfieldID f, T v) {                       \
        (void)env; jvalue x; x.j = 0; x.field = v; field_set(o, f, x);                               \
    }                                                                                                \
    static T j_GetStatic##Name##Field(JNIEnv* env, jclass c, jfieldID f) { (void)env; return field_get(c, f).field; } \
    static void j_SetStatic##Name##Field(JNIEnv* env, jclass c, jfieldID f, T v) {                  \
        (void)env; jvalue x; x.j = 0; x.field = v; field_set(c, f, x);                               \
    }

FIELDS(Object, jobject, l)
FIELDS(Boolean, jboolean, z)
FIELDS(Byte, jbyte, b)
FIELDS(Char, jchar, c)
FIELDS(Short, jshort, s)
FIELDS(Int, jint, i)
FIELDS(Long, jlong, j)
FIELDS(Float, jfloat, f)
FIELDS(Double, jdouble, d)

/* ---- strings ---- */

static jstring j_NewString(JNIEnv* env, const jchar* s, jsize len) {
    (void)env;
    char* u = jstr_utf16_to_utf8(s, len);
    jstring r = jstr_new(u);
    free(u);
    return r;
}

static jsize j_GetStringLength(JNIEnv* env, jstring s) {
    (void)env;
    if (!jstr_utf8(s))
        return 0;
    str_make_utf16(s);
    return s->str.len16;
}

static const jchar* j_GetStringChars(JNIEnv* env, jstring s, jboolean* is_copy) {
    (void)env;
    if (is_copy)
        *is_copy = JNI_FALSE;
    if (!jstr_utf8(s))
        return NULL;
    str_make_utf16(s);
    return s->str.utf16;
}

static void j_ReleaseStringChars(JNIEnv* env, jstring s, const jchar* c) { (void)env; (void)s; (void)c; }
static jstring j_NewStringUTF(JNIEnv* env, const char* s) { (void)env; return jstr_new(s); }
static jsize j_GetStringUTFLength(JNIEnv* env, jstring s) { (void)env; const char* u = jstr_utf8(s); return u ? (jsize)strlen(u) : 0; }

static const char* j_GetStringUTFChars(JNIEnv* env, jstring s, jboolean* is_copy) {
    (void)env;
    if (is_copy)
        *is_copy = JNI_FALSE;
    return jstr_utf8(s);
}

static void j_ReleaseStringUTFChars(JNIEnv* env, jstring s, const char* c) { (void)env; (void)s; (void)c; }

static void j_GetStringRegion(JNIEnv* env, jstring s, jsize start, jsize len, jchar* buf) {
    (void)env;
    if (!jstr_utf8(s))
        return;
    str_make_utf16(s);
    if (start < 0 || len < 0 || start + len > s->str.len16)
        return;
    memcpy(buf, s->str.utf16 + start, (size_t)len * sizeof(jchar));
}

static void j_GetStringUTFRegion(JNIEnv* env, jstring s, jsize start, jsize len, char* buf) {
    (void)env;
    if (!jstr_utf8(s))
        return;
    str_make_utf16(s);
    if (start < 0 || len < 0 || start + len > s->str.len16) {
        buf[0] = 0;
        return;
    }
    char* u = jstr_utf16_to_utf8(s->str.utf16 + start, len);
    strcpy(buf, u);
    free(u);
}

static const jchar* j_GetStringCritical(JNIEnv* env, jstring s, jboolean* is_copy) { return j_GetStringChars(env, s, is_copy); }
static void j_ReleaseStringCritical(JNIEnv* env, jstring s, const jchar* c) { (void)env; (void)s; (void)c; }

/* ---- arrays ---- */

static jsize j_GetArrayLength(JNIEnv* env, jarray a) { (void)env; return jarr_length(a); }

static jobjectArray j_NewObjectArray(JNIEnv* env, jsize len, jclass c, jobject init) {
    (void)env;
    (void)c;
    jarray a = jarr_new('L', len);
    if (a && init)
        for (jsize i = 0; i < len; i++)
            ((jobject*)a->arr.data)[i] = init;
    return a;
}

static jobject j_GetObjectArrayElement(JNIEnv* env, jobjectArray a, jsize i) {
    (void)env;
    if (!is_obj(a) || a->kind != K_ARRAY || i < 0 || i >= a->arr.length)
        return NULL;
    return ((jobject*)a->arr.data)[i];
}

static void j_SetObjectArrayElement(JNIEnv* env, jobjectArray a, jsize i, jobject v) {
    (void)env;
    if (!is_obj(a) || a->kind != K_ARRAY || i < 0 || i >= a->arr.length)
        return;
    ((jobject*)a->arr.data)[i] = v;
}

#define ARRAYS(Name, T, letter)                                                                         \
    static T##Array j_New##Name##Array(JNIEnv* env, jsize len) { (void)env; return jarr_new(letter, len); } \
    static T* j_Get##Name##ArrayElements(JNIEnv* env, T##Array a, jboolean* is_copy) {                 \
        (void)env; if (is_copy) *is_copy = JNI_FALSE; return (T*)jarr_data(a);                          \
    }                                                                                                   \
    static void j_Release##Name##ArrayElements(JNIEnv* env, T##Array a, T* e, jint mode) {             \
        (void)env; (void)a; (void)e; (void)mode;                                                        \
    }                                                                                                   \
    static void j_Get##Name##ArrayRegion(JNIEnv* env, T##Array a, jsize s, jsize n, T* buf) {          \
        (void)env; if (s < 0 || n < 0 || s + n > jarr_length(a)) return;                               \
        memcpy(buf, (T*)jarr_data(a) + s, (size_t)n * sizeof(T));                                       \
    }                                                                                                   \
    static void j_Set##Name##ArrayRegion(JNIEnv* env, T##Array a, jsize s, jsize n, const T* buf) {    \
        (void)env; if (s < 0 || n < 0 || s + n > jarr_length(a)) return;                               \
        memcpy((T*)jarr_data(a) + s, buf, (size_t)n * sizeof(T));                                       \
    }

ARRAYS(Boolean, jboolean, 'Z')
ARRAYS(Byte, jbyte, 'B')
ARRAYS(Char, jchar, 'C')
ARRAYS(Short, jshort, 'S')
ARRAYS(Int, jint, 'I')
ARRAYS(Long, jlong, 'J')
ARRAYS(Float, jfloat, 'F')
ARRAYS(Double, jdouble, 'D')

static void* j_GetPrimitiveArrayCritical(JNIEnv* env, jarray a, jboolean* is_copy) {
    (void)env;
    if (is_copy)
        *is_copy = JNI_FALSE;
    return jarr_data(a);
}

static void j_ReleasePrimitiveArrayCritical(JNIEnv* env, jarray a, void* p, jint mode) { (void)env; (void)a; (void)p; (void)mode; }

/* ---- natives ---- */

static jint j_RegisterNatives(JNIEnv* env, jclass c, const JNINativeMethod* methods, jint n) {
    (void)env;
    JClass* k = class_of(c);
    if (!k)
        return JNI_ERR;
    rmutexLock(&g_lock);
    for (jint i = 0; i < n; i++) {
        JMethod* m = method_find(k, methods[i].name, methods[i].signature, false, false);
        if (!m)
            m = method_find(k, methods[i].name, methods[i].signature, true, false);
        if (!m)
            m = method_add_locked(k, methods[i].name, methods[i].signature, false);
        m->native = methods[i].fnPtr;
        log_write("jni", "RegisterNatives: %s.%s%s -> %p", k->name, methods[i].name, methods[i].signature,
                  methods[i].fnPtr);
    }
    rmutexUnlock(&g_lock);
    return JNI_OK;
}

static jint j_UnregisterNatives(JNIEnv* env, jclass c) {
    (void)env;
    JClass* k = class_of(c);
    if (!k)
        return JNI_ERR;
    rmutexLock(&g_lock);
    for (size_t i = 0; i < k->nmethods; i++)
        k->methods[i]->native = NULL;
    rmutexUnlock(&g_lock);
    return JNI_OK;
}

static jint j_MonitorEnter(JNIEnv* env, jobject o) { (void)env; (void)o; rmutexLock(&g_monitor); return 0; }
static jint j_MonitorExit(JNIEnv* env, jobject o) { (void)env; (void)o; rmutexUnlock(&g_monitor); return 0; }

static jint j_GetJavaVM(JNIEnv* env, JavaVM** vm) { (void)env; *vm = jvm_vm(); return JNI_OK; }

static jweak j_NewWeakGlobalRef(JNIEnv* env, jobject o) { (void)env; return obj_ref(o); }
static void j_DeleteWeakGlobalRef(JNIEnv* env, jweak o) { (void)env; obj_unref(o); }
static jboolean j_ExceptionCheck(JNIEnv* env) { (void)env; return JNI_FALSE; }

static JClass* g_bytebuffer_class;

static jobject j_NewDirectByteBuffer(JNIEnv* env, void* addr, jlong cap) {
    (void)env;
    jobject o = jobj_new(g_bytebuffer_class, addr);
    jobj_set_field(o, "capacity", jv_long(cap));
    return o;
}

static void* j_GetDirectBufferAddress(JNIEnv* env, jobject b) { (void)env; return jobj_native(b); }
static jlong j_GetDirectBufferCapacity(JNIEnv* env, jobject b) { (void)env; return jobj_get_field(b, "capacity").j; }
static jobjectRefType j_GetObjectRefType(JNIEnv* env, jobject o) { (void)env; return is_obj(o) ? JNIGlobalRefType : JNIInvalidRefType; }
static jobject j_GetModule(JNIEnv* env, jclass c) { (void)env; (void)c; return NULL; }
static jboolean j_IsVirtualThread(JNIEnv* env, jobject o) { (void)env; (void)o; return JNI_FALSE; }

/* ------------------------------------------------------------------ */
/* The tables                                                          */
/* ------------------------------------------------------------------ */

static struct JNINativeInterface_ g_native_table;
static const struct JNINativeInterface_* g_env_ptr = &g_native_table;

static jint vm_DestroyJavaVM(JavaVM* vm) { (void)vm; return JNI_OK; }
static jint vm_AttachCurrentThread(JavaVM* vm, void** penv, void* args) { (void)vm; (void)args; *penv = jvm_env(); return JNI_OK; }
static jint vm_DetachCurrentThread(JavaVM* vm) { (void)vm; return JNI_OK; }
static jint vm_GetEnv(JavaVM* vm, void** penv, jint version) { (void)vm; (void)version; *penv = jvm_env(); return JNI_OK; }
static jint vm_AttachCurrentThreadAsDaemon(JavaVM* vm, void** penv, void* args) { return vm_AttachCurrentThread(vm, penv, args); }

static struct JNIInvokeInterface_ g_invoke_table = {
    NULL, NULL, NULL,
    vm_DestroyJavaVM,
    vm_AttachCurrentThread,
    vm_DetachCurrentThread,
    vm_GetEnv,
    vm_AttachCurrentThreadAsDaemon,
};
static const struct JNIInvokeInterface_* g_vm_ptr = &g_invoke_table;

JNIEnv* jvm_env(void) { return (JNIEnv*)&g_env_ptr; }
JavaVM* jvm_vm(void) { return (JavaVM*)&g_vm_ptr; }

/// Catches a call through a slot of the table osrsnx did not fill.
static void unfilled_slot(void) {
    fatal("JNI: the engine called a JNI function osrsnx does not provide");
}

void jvm_init(void) {
    rmutexInit(&g_lock);
    rmutexInit(&g_monitor);

    struct JNINativeInterface_* t = &g_native_table;
    void** slots = (void**)t;
    for (size_t i = 0; i < JNI_NATIVE_INTERFACE_SLOTS; i++)
        slots[i] = (void*)unfilled_slot;
    t->reserved0 = t->reserved1 = t->reserved2 = t->reserved3 = NULL;

#define SET(name) t->name = j_##name
    SET(GetVersion); SET(DefineClass); SET(FindClass); SET(FromReflectedMethod); SET(FromReflectedField);
    SET(ToReflectedMethod); SET(GetSuperclass); SET(IsAssignableFrom); SET(ToReflectedField);
    SET(Throw); SET(ThrowNew); SET(ExceptionOccurred); SET(ExceptionDescribe); SET(ExceptionClear); SET(FatalError);
    SET(PushLocalFrame); SET(PopLocalFrame); SET(NewGlobalRef); SET(DeleteGlobalRef); SET(DeleteLocalRef);
    SET(IsSameObject); SET(NewLocalRef); SET(EnsureLocalCapacity);
    SET(AllocObject); SET(NewObject); SET(NewObjectV); SET(NewObjectA);
    SET(GetObjectClass); SET(IsInstanceOf); SET(GetMethodID);
#define SETCALLS(N) SET(Call##N##Method); SET(Call##N##MethodV); SET(Call##N##MethodA); \
    SET(CallNonvirtual##N##Method); SET(CallNonvirtual##N##MethodV); SET(CallNonvirtual##N##MethodA); \
    SET(CallStatic##N##Method); SET(CallStatic##N##MethodV); SET(CallStatic##N##MethodA)
    SETCALLS(Object); SETCALLS(Boolean); SETCALLS(Byte); SETCALLS(Char); SETCALLS(Short);
    SETCALLS(Int); SETCALLS(Long); SETCALLS(Float); SETCALLS(Double); SETCALLS(Void);
    SET(GetFieldID); SET(GetStaticFieldID); SET(GetStaticMethodID);
#define SETFIELDS(N) SET(Get##N##Field); SET(Set##N##Field); SET(GetStatic##N##Field); SET(SetStatic##N##Field)
    SETFIELDS(Object); SETFIELDS(Boolean); SETFIELDS(Byte); SETFIELDS(Char); SETFIELDS(Short);
    SETFIELDS(Int); SETFIELDS(Long); SETFIELDS(Float); SETFIELDS(Double);
    SET(NewString); SET(GetStringLength); SET(GetStringChars); SET(ReleaseStringChars);
    SET(NewStringUTF); SET(GetStringUTFLength); SET(GetStringUTFChars); SET(ReleaseStringUTFChars);
    SET(GetArrayLength); SET(NewObjectArray); SET(GetObjectArrayElement); SET(SetObjectArrayElement);
#define SETARRAYS(N) SET(New##N##Array); SET(Get##N##ArrayElements); SET(Release##N##ArrayElements); \
    SET(Get##N##ArrayRegion); SET(Set##N##ArrayRegion)
    SETARRAYS(Boolean); SETARRAYS(Byte); SETARRAYS(Char); SETARRAYS(Short); SETARRAYS(Int);
    SETARRAYS(Long); SETARRAYS(Float); SETARRAYS(Double);
    SET(RegisterNatives); SET(UnregisterNatives); SET(MonitorEnter); SET(MonitorExit); SET(GetJavaVM);
    SET(GetStringRegion); SET(GetStringUTFRegion); SET(GetPrimitiveArrayCritical); SET(ReleasePrimitiveArrayCritical);
    SET(GetStringCritical); SET(ReleaseStringCritical); SET(NewWeakGlobalRef); SET(DeleteWeakGlobalRef);
    SET(ExceptionCheck); SET(NewDirectByteBuffer); SET(GetDirectBufferAddress); SET(GetDirectBufferCapacity);
    SET(GetObjectRefType); SET(GetModule); SET(IsVirtualThread);
#undef SET

    // The classes every other one depends on.
    g_class_class = calloc(1, sizeof(JClass));   // made by hand: jclass_get needs it
    g_class_class->name = strdup("java/lang/Class");
    g_class_class->obj = obj_alloc(K_CLASS, g_class_class);
    g_class_class->obj->class_of = g_class_class;
    g_class_class->obj->pinned = true;
    g_classes = g_class_class;
    g_object_class = jclass_get("java/lang/Object");
    g_class_class->super = g_object_class;
    g_string_class = jclass_get("java/lang/String");
    g_bytebuffer_class = jclass_get("java/nio/DirectByteBuffer");
    jclass_set_super(g_bytebuffer_class, jclass_get("java/nio/ByteBuffer"));
}

void* jvm_find_native(const char* class_name, const char* name, const char* sig) {
    JClass* k = jclass_get(class_name);
    rmutexLock(&g_lock);
    void* fn = NULL;
    for (size_t i = 0; i < k->nmethods && !fn; i++) {
        JMethod* m = k->methods[i];
        if (m->native && strcmp(m->name, name) == 0 && (!sig || strcmp(m->sig, sig) == 0))
            fn = m->native;
    }
    rmutexUnlock(&g_lock);
    if (fn)
        return fn;
    // An exported Java_<class>_<method>, with JNI's short name mangling.
    char sym[512] = "Java_";
    size_t p = 5;
    for (const char* s = class_name; *s && p < sizeof(sym) - 8; s++) {
        if (*s == '/') sym[p++] = '_';
        else if (*s == '_') { sym[p++] = '_'; sym[p++] = '1'; }
        else if (*s == '$') { memcpy(sym + p, "_00024", 6); p += 6; }
        else sym[p++] = *s;
    }
    sym[p++] = '_';
    for (const char* s = name; *s && p < sizeof(sym) - 3; s++) {
        if (*s == '_') { sym[p++] = '_'; sym[p++] = '1'; }
        else sym[p++] = *s;
    }
    sym[p] = 0;
    return so_sym(&g_engine, sym);
}
