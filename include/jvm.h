/* SPDX-License-Identifier: MIT
 * osrsnx: a Java environment without Java.
 *
 * The engine reaches its Java side through JNI: it looks classes and methods
 * up by name and signature, and calls them. osrsnx answers those calls with
 * C functions. Classes, methods and fields exist from the first time they
 * are named; a method with no C implementation returns the default value of
 * its return type (an empty string for String) and is logged once, so the
 * log lists exactly which Java calls still need one.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "jni.h"

typedef struct JClass JClass;
typedef struct JMethod JMethod;

/// A method's C implementation. args holds one jvalue per parameter.
typedef jvalue (*JImpl)(JNIEnv* env, jobject self, const jvalue* args);

void jvm_init(void);
JNIEnv* jvm_env(void);
JavaVM* jvm_vm(void);

/* ---- classes and methods ---- */

/// The class of a name in JNI form ("java/lang/String"), made if new.
JClass* jclass_get(const char* name);
void jclass_set_super(JClass* cls, JClass* super);
jclass jclass_object(JClass* cls);
const char* jclass_name(const JClass* cls);
/// Defines (or replaces) a method's implementation.
void jclass_def(JClass* cls, const char* name, const char* sig, bool is_static, JImpl impl);
/// Gives a field of the class a value read by every instance that has not
/// set its own (and the static value, for static fields).
void jclass_def_field_int(JClass* cls, const char* name, const char* sig, jvalue value, bool is_static);

/// The native function the engine registered (RegisterNatives) or exported
/// (Java_...) for a Java method, or NULL.
void* jvm_find_native(const char* class_name, const char* name, const char* sig);

/* ---- objects ---- */

jobject jobj_new(JClass* cls, void* native);
JClass* jobj_class(jobject obj);
void* jobj_native(jobject obj);
void jobj_set_native(jobject obj, void* native);
/// Keeps an object for the life of the program.
jobject jobj_pin(jobject obj);
void jobj_set_field(jobject obj, const char* name, jvalue value);
jvalue jobj_get_field(jobject obj, const char* name);

/* ---- strings ---- */

/// A new string object (one reference). NULL gives NULL.
jstring jstr_new(const char* utf8);
/// The string's UTF-8 bytes, owned by the object. NULL for NULL.
const char* jstr_utf8(jstring s);

/* ---- arrays ---- */

/// A new primitive array; type is the element's signature letter.
jarray jarr_new(char type, jsize length);
void* jarr_data(jarray arr);
jsize jarr_length(jarray arr);

/* ---- jvalue helpers ---- */

static inline jvalue jv_int(jint v) { jvalue r; r.j = 0; r.i = v; return r; }
static inline jvalue jv_bool(bool v) { jvalue r; r.j = 0; r.z = v ? JNI_TRUE : JNI_FALSE; return r; }
static inline jvalue jv_long(jlong v) { jvalue r; r.j = v; return r; }
static inline jvalue jv_float(jfloat v) { jvalue r; r.j = 0; r.f = v; return r; }
static inline jvalue jv_obj(jobject v) { jvalue r; r.j = 0; r.l = v; return r; }
static inline jvalue jv_str(const char* s) { return jv_obj(jstr_new(s)); }
static inline jvalue jv_void(void) { jvalue r; r.j = 0; return r; }
