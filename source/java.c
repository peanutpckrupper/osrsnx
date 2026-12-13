/* SPDX-License-Identifier: MIT
 * osrsnx: the Java classes the engine calls, written in C.
 *
 * Each method mirrors what the app's own Java code returns on a phone (see
 * the decompiled com.jagex.android classes), with the console's values:
 * its language, battery, screen and storage. Store, analytics, notification
 * and crash-reporting calls have nothing to reach on the console and keep
 * their default results; the log shows each one the first time it is called.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "jvm.h"
#include "osrsnx.h"
#include "prefs.h"
#include "shim.h"

const char* ndk_language(void);
const char* ndk_country(void);
void ndk_window_size(int* w, int* h);

#define DISPLAY_DPI 280

static jobject g_activity;
static jobject g_app_context;
static jobject g_sdk;
static jobject g_class_loader;
static jobject g_asset_manager;
static jobject g_configuration;
static jobject g_locale;
static jobject g_locale_list;
static jobject g_zero_insets;

static char* g_clipboard;
static char* g_cache_target_dir;
static char* g_sso_token;
static int g_result_code;
static bool g_keyboard_visible;
static volatile bool g_finish_requested;

jobject java_activity(void) { return g_activity; }
jobject java_asset_manager(void) { return g_asset_manager; }
jobject java_configuration(void) { return g_configuration; }
bool java_finish_requested(void) { return g_finish_requested; }

static void set_str(char** slot, const char* v) {
    free(*slot);
    *slot = v ? strdup(v) : NULL;
}

static const char* arg_str(const jvalue* a, int i) {
    const char* s = jstr_utf8(a[i].l);
    return s ? s : "";
}

/* ------------------------------------------------------------------ */
/* java.lang and java.util                                             */
/* ------------------------------------------------------------------ */

static jvalue ClassLoader_loadClass(JNIEnv* env, jobject self, const jvalue* a) {
    (void)env; (void)self;
    char name[256];
    snprintf(name, sizeof(name), "%s", arg_str(a, 0));
    for (char* p = name; *p; p++)
        if (*p == '.')
            *p = '/';
    return jv_obj(jclass_object(jclass_get(name)));
}

static jvalue Class_getName(JNIEnv* env, jobject self, const jvalue* a) {
    (void)env; (void)a;
    (void)self;
    return jv_str("java.lang.Object");
}

static jvalue Locale_getLanguage(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_str(ndk_language()); }
static jvalue Locale_getCountry(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_str(ndk_country()); }
static jvalue Locale_toString(JNIEnv* env, jobject self, const jvalue* a) {
    (void)env; (void)self; (void)a;
    char buf[16];
    snprintf(buf, sizeof(buf), *ndk_country() ? "%s_%s" : "%s", ndk_language(), ndk_country());
    return jv_str(buf);
}
static jvalue Locale_toLanguageTag(JNIEnv* env, jobject self, const jvalue* a) {
    (void)env; (void)self; (void)a;
    char buf[16];
    snprintf(buf, sizeof(buf), *ndk_country() ? "%s-%s" : "%s", ndk_language(), ndk_country());
    return jv_str(buf);
}
static jvalue Locale_getDefault(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_locale); }
static jvalue LocaleList_get(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; return jv_obj(a[0].i == 0 ? g_locale : NULL); }
static jvalue LocaleList_size(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_int(1); }
static jvalue LocaleList_getDefault(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_locale_list); }
static jvalue Configuration_getLocales(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_locale_list); }

static jvalue Debug_getPss(JNIEnv* env, jobject self, const jvalue* a) {
    (void)env; (void)self; (void)a;
    u64 used = 0;
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    return jv_long((jlong)(used / 1024));
}

/* ------------------------------------------------------------------ */
/* The activity                                                        */
/* ------------------------------------------------------------------ */

static jvalue Activity_getAndroidApplicationContext(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_app_context); }
static jvalue Activity_getJagexMobileSDKWrapper(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_sdk); }
/// Class.getClassLoader: every class here comes from the app's loader, the
/// PathClassLoader whose loadClass the engine uses to find its Java classes.
static jvalue Class_getClassLoader(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_class_loader); }
static jvalue Activity_getClassLoader(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_class_loader); }
static jvalue Activity_getAssets(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_asset_manager); }
static jvalue Activity_finish(JNIEnv* env, jobject self, const jvalue* a) {
    (void)env; (void)self; (void)a;
    LOGI("activity: finish() requested by the engine");
    g_finish_requested = true;
    return jv_void();
}
static jvalue Activity_getInsets(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_obj(g_zero_insets); }
static jvalue Activity_getDlError(JNIEnv* env, jobject self, const jvalue* a) { (void)env; (void)self; (void)a; return jv_str(""); }

/* ------------------------------------------------------------------ */
/* ApplicationContext                                                  */
/* ------------------------------------------------------------------ */

static jvalue AC_getBuildBrand(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str("Nintendo"); }
static jvalue AC_getBuildDevice(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str("osrsnx"); }
static jvalue AC_getBuildModel(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str("Nintendo Switch 2"); }
static jvalue AC_getBuildProduct(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str("osrsnx"); }
static jvalue AC_getBuildVersionRelease(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str("14"); }
static jvalue AC_getBuildVersionSDK(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(34); }
static jvalue AC_getDPIDensity(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(DISPLAY_DPI); }
static jvalue AC_getDPI(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_float((float)DISPLAY_DPI); }

static jvalue AC_getPhysicalScreenWidth(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    int w, h;
    ndk_window_size(&w, &h);
    return jv_float((float)(w > h ? w : h) / DISPLAY_DPI);
}
static jvalue AC_getPhysicalScreenHeight(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    int w, h;
    ndk_window_size(&w, &h);
    return jv_float((float)(w > h ? h : w) / DISPLAY_DPI);
}
static jvalue AC_getScreenOrientation(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(1); } // ROTATION_90: landscape
static jvalue AC_getPublicStorage(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str("/switch/osrsnx/data/external"); }
static jvalue AC_getPictureStorage(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str("/switch/osrsnx/data/pictures"); }

static jvalue AC_getRuntimeMaxMemory(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(512); }
static jvalue AC_getRuntimeHeapSize(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(64); }
static jvalue AC_getRuntimeFreeHeapSize(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(32); }

static jvalue AC_getBatteryLevelPercent(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    u32 pct = 100;
    if (R_FAILED(psmGetBatteryChargePercentage(&pct)))
        pct = 100;
    return jv_int((jint)pct);
}
static jvalue AC_isBatteryCharging(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    PsmChargerType t = PsmChargerType_Unconnected;
    psmGetChargerType(&t);
    return jv_bool(t != PsmChargerType_Unconnected);
}
static jvalue AC_isWifiAvailable(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_bool(true); }
static jvalue AC_getClipboardTextContents(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str(g_clipboard ? g_clipboard : ""); }
static jvalue AC_setClipboardTextContents(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; set_str(&g_clipboard, arg_str(a, 0)); return jv_void(); }
static jvalue AC_openBrowser(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    LOGI("activity: open browser at %s", arg_str(a, 0));
    return jv_void();
}
static jvalue AC_keepScreenOn(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    appletSetIdleTimeDetectionExtension(a[0].z ? AppletIdleTimeDetectionExtension_ExtendedUnsafe
                                               : AppletIdleTimeDetectionExtension_None);
    return jv_void();
}
static jvalue AC_addCrashlyticsLog(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    log_write("crashlytics", "%s", arg_str(a, 0));
    return jv_void();
}

/* ------------------------------------------------------------------ */
/* JagexMobileSDKWrapper                                               */
/* ------------------------------------------------------------------ */

/* The sign-in's result, as the SDK's setSSOTokenState keeps it: written by
 * the sign-in thread (jagex_auth.c), read by the engine's. */
static Mutex g_sso_lock;
static void sso_set(const char* token, int code) {
    mutexLock(&g_sso_lock);
    set_str(&g_sso_token, token ? token : "");
    g_result_code = code;
    mutexUnlock(&g_sso_lock);
    LOGI("JagexMobileSDKWrapper.setSSOTokenState(%zu chars, %d)", token ? strlen(token) : 0, code);
}

void jagex_auth_config(const char* client_id, const char* client_secret, const char* scope, const char* redirect,
                       const char* issuer, const char* issuer_rs, void (*set_state)(const char*, int));
void jagex_auth_start(void);
void jagex_auth_request_game_token(void);
void jagex_auth_revoke(void);
void jagex_auth_clear_tokens(void);
bool jagex_auth_in_progress(void);
bool jagex_auth_authenticated(void);
const char* jagex_auth_session_id(void);
void jagex_auth_set_session_id(const char* id);

static jvalue SDK_init(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    for (int i = 0; i < 10; i++)
        LOGI("JagexMobileSDKWrapper.init arg %d: %s", i, arg_str(a, i));
    // clientId, scope, redirectUri, issuerUriRuneScape, issuerUriJagex, shopName,
    // paymentUri, googleClientId, clientSecret, consentUri: AppAuth discovers
    // its endpoints from issuerUriJagex; refresh, revoke and play are on
    // issuerUriRuneScape.
    jagex_auth_config(arg_str(a, 0), arg_str(a, 8), arg_str(a, 1), arg_str(a, 2), arg_str(a, 4), arg_str(a, 3), sso_set);
    return jv_void();
}
static jvalue SDK_loadInt(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; return jv_int(prefs_get_int(jstr_utf8(a[0].l), a[1].i)); }
static jvalue SDK_loadBool(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; return jv_bool(prefs_get_bool(jstr_utf8(a[0].l), a[1].z)); }
static jvalue SDK_loadString(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    char* v = prefs_get_string(jstr_utf8(a[0].l), jstr_utf8(a[1].l));
    jvalue r = jv_obj(jstr_new(v));
    free(v);
    return r;
}
static jvalue SDK_storeInt(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; prefs_set_int(jstr_utf8(a[0].l), a[1].i); return jv_bool(true); }
static jvalue SDK_storeBool(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; prefs_set_bool(jstr_utf8(a[0].l), a[1].z); return jv_bool(true); }
static jvalue SDK_storeString(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; prefs_set_string(jstr_utf8(a[0].l), jstr_utf8(a[1].l)); return jv_bool(true); }
static jvalue SDK_removePref(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; return jv_bool(prefs_remove(jstr_utf8(a[0].l))); }
static jvalue SDK_isMobileCMPReady(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_bool(true); }
static jvalue SDK_getNotificationEnabled(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(2); } // disabled
static jvalue SDK_getResultCode(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    mutexLock(&g_sso_lock);
    const int code = g_result_code;
    mutexUnlock(&g_sso_lock);
    return jv_int(code);
}
static jvalue SDK_setResultCode(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; g_result_code = a[0].i; return jv_void(); }
static jvalue SDK_getSessionId(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_str(jagex_auth_session_id()); }
static jvalue SDK_setSessionId(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; jagex_auth_set_session_id(arg_str(a, 0)); return jv_void(); }
static jvalue SDK_getSSOToken(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    // The SDK hands the token out once and resets its state to ("", -2).
    mutexLock(&g_sso_lock);
    jvalue r = jv_str(g_sso_token ? g_sso_token : "");
    set_str(&g_sso_token, "");
    g_result_code = -2;
    mutexUnlock(&g_sso_lock);
    return r;
}
static jvalue SDK_setSSOTokenState(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    sso_set(arg_str(a, 0), a[1].i);
    return jv_void();
}
static jvalue SDK_authenticateWithJagexWeb(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    LOGI("JagexMobileSDKWrapper.authenticateWithJagexWeb");
    jagex_auth_start();
    return jv_void();
}
/* Google Play Billing: the SDK asks Play for purchases left pending (bought
 * but not yet granted) before the game connects, and waits for the answer.
 * There is no Play store here, so there are none: the check finds none
 * (NONE_FOUND, 2), applying them succeeds with nothing to do (APPLY_SUCCESS,
 * 2), and the purchase history fetch succeeds empty (1), as the SDK reports
 * an account without purchases. */
static int g_pending_check;       // JagexMobileSDKWrapper$p: NOT_STARTED 0 .. NONE_FOUND 2
static int g_pending_apply;       // JagexMobileSDKWrapper$o: NOT_STARTED 0 .. APPLY_SUCCESS 2
static int g_history_status = 1;  // the SDK's initial G
static jvalue SDK_checkForPendingTransactions(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    g_pending_check = 2;
    LOGI("JagexMobileSDKWrapper.checkForPendingTransactions: no Play store, none pending");
    return jv_void();
}
static jvalue SDK_getPendingTransactionCheckState(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(g_pending_check); }
static jvalue SDK_applyPendingTransactions(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; g_pending_apply = 2; return jv_void(); }
static jvalue SDK_getPendingTransactionApplicationState(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(g_pending_apply); }
static jvalue SDK_beginFetchPurchaseHistory(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; g_history_status = 1; return jv_void(); }
static jvalue SDK_getPurchaseHistoryStatus(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(g_history_status); }
static jvalue SDK_getPurchaseStatus(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(1); }
static jvalue SDK_noop(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_void(); }
static jvalue SDK_setCurrentCharacterAccountId(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    LOGI("JagexMobileSDKWrapper.setCurrentCharacterAccountId(%s)", arg_str(a, 0));
    return jv_void();
}
static jvalue SDK_isJagexWebSignInInProgress(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_bool(jagex_auth_in_progress()); }
static jvalue SDK_isUserAuthenticated(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_bool(jagex_auth_authenticated()); }
static jvalue SDK_claimEarlyJagexWebResult(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_bool(false); }
static jvalue SDK_revokeOAuth2Credentials(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    sso_set("", -2);
    jagex_auth_revoke();
    return jv_void();
}
static jvalue SDK_clearTokens(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    jagex_auth_clear_tokens();
    return jv_void();
}
static jvalue SDK_requestGameToken(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    jagex_auth_request_game_token();
    return jv_void();
}
static jvalue SDK_requestOAuth2Tokens(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    LOGI("JagexMobileSDKWrapper.requestOAuth2Tokens(%s, %s, %s, %s)", arg_str(a, 0), arg_str(a, 1), arg_str(a, 2), arg_str(a, 3));
    return jv_void();
}

/* ------------------------------------------------------------------ */
/* AndroidKeyboard, CacheInitialiser, StartupArguments                 */
/* ------------------------------------------------------------------ */

static jvalue KB_isVisible(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_bool(g_keyboard_visible); }
static jvalue KB_show(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    LOGI("AndroidKeyboard.show(%d, \"%s\", %d, %d, %d, %d)", a[0].i, arg_str(a, 1), a[2].i, a[3].z, a[4].z, a[5].i);
    return jv_void();
}
static jvalue KB_hide(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; g_keyboard_visible = false; return jv_void(); }

/* KeyCharacterMap.get(keyCode, metaState) for the virtual keyboard (US). */
static jint key_to_char(jint key, jint meta) {
    const bool shift = (meta & 1) != 0;   // META_SHIFT_ON
    if (key >= 29 && key <= 54)           // KEYCODE_A..KEYCODE_Z
        return (shift ? 'A' : 'a') + (key - 29);
    if (key >= 7 && key <= 16)            // KEYCODE_0..KEYCODE_9
        return shift ? ")!@#$%^&*("[key - 7] : '0' + (key - 7);
    switch (key) {
    case 62: return ' ';                  // SPACE
    case 66: return '\n';                 // ENTER
    case 61: return '\t';                 // TAB
    case 55: return shift ? '<' : ',';
    case 56: return shift ? '>' : '.';
    case 69: return shift ? '_' : '-';
    case 70: return shift ? '+' : '=';
    case 71: return shift ? '{' : '[';
    case 72: return shift ? '}' : ']';
    case 73: return shift ? '|' : '\\';
    case 74: return shift ? ':' : ';';
    case 75: return shift ? '"' : '\'';
    case 76: return shift ? '?' : '/';
    case 77: return '@';
    case 68: return shift ? '~' : '`';
    case 81: return '+';                  // PLUS
    case 17: return '*';                  // STAR
    case 18: return '#';                  // POUND
    default: return 0;
    }
}
static jvalue KB_keyCodeToUnicode(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; return jv_int(key_to_char(a[0].i, a[1].i)); }

static jvalue CI_setTargetDir(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    set_str(&g_cache_target_dir, arg_str(a, 0));
    LOGI("CacheInitialiser.setTargetDir(%s)", arg_str(a, 0));
    return jv_void();
}
static jvalue CI_requestTargetDirectoryWritable(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s; (void)a;
    if (!g_cache_target_dir)
        return jv_bool(false);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", OSRSNX_FILES_DIR, g_cache_target_dir);
    return jv_bool(mkdirs(path) == 0);
}

static jvalue SA_getArgumentCount(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(0); }

/* ------------------------------------------------------------------ */

void input_define_classes(void);
void textinput_define_classes(void);

static void define_classes(void) {
    input_define_classes();
    textinput_define_classes();
    JClass* object = jclass_get("java/lang/Object");
    (void)object;

    JClass* loader = jclass_get("java/lang/ClassLoader");
    jclass_def(loader, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;", false, ClassLoader_loadClass);
    jclass_def(jclass_get("java/lang/Class"), "getName", "()Ljava/lang/String;", false, Class_getName);
    jclass_def(jclass_get("java/lang/Class"), "getClassLoader", "()Ljava/lang/ClassLoader;", false, Class_getClassLoader);

    JClass* locale = jclass_get("java/util/Locale");
    jclass_def(locale, "getLanguage", "()Ljava/lang/String;", false, Locale_getLanguage);
    jclass_def(locale, "getCountry", "()Ljava/lang/String;", false, Locale_getCountry);
    jclass_def(locale, "toString", "()Ljava/lang/String;", false, Locale_toString);
    jclass_def(locale, "toLanguageTag", "()Ljava/lang/String;", false, Locale_toLanguageTag);
    jclass_def(locale, "getDefault", "()Ljava/util/Locale;", true, Locale_getDefault);
    JClass* locale_list = jclass_get("android/os/LocaleList");
    jclass_def(locale_list, "get", "(I)Ljava/util/Locale;", false, LocaleList_get);
    jclass_def(locale_list, "size", "()I", false, LocaleList_size);
    jclass_def(locale_list, "getDefault", "()Landroid/os/LocaleList;", true, LocaleList_getDefault);
    jclass_def(jclass_get("android/os/Debug"), "getPss", "()J", true, Debug_getPss);

    // android.content.res.Configuration, as a landscape tablet with a touch
    // screen and no keyboard, in the console's language.
    JClass* config = jclass_get("android/content/res/Configuration");
    int w, h;
    ndk_window_size(&w, &h);
    const int wdp = w * 160 / DISPLAY_DPI, hdp = h * 160 / DISPLAY_DPI;
    jclass_def_field_int(config, "orientation", "I", jv_int(2), false);          // ORIENTATION_LANDSCAPE
    jclass_def_field_int(config, "touchscreen", "I", jv_int(3), false);          // TOUCHSCREEN_FINGER
    jclass_def_field_int(config, "keyboard", "I", jv_int(1), false);             // KEYBOARD_NOKEYS
    jclass_def_field_int(config, "keyboardHidden", "I", jv_int(1), false);       // KEYBOARDHIDDEN_NO (soft keyboard)
    jclass_def_field_int(config, "hardKeyboardHidden", "I", jv_int(2), false);   // HARDKEYBOARDHIDDEN_YES
    jclass_def_field_int(config, "navigation", "I", jv_int(1), false);           // NAVIGATION_NONAV
    jclass_def_field_int(config, "navigationHidden", "I", jv_int(2), false);
    jclass_def_field_int(config, "screenLayout", "I", jv_int(0x23), false);      // LARGE | LONG_YES
    jclass_def_field_int(config, "uiMode", "I", jv_int(0x11), false);            // NORMAL | NIGHT_NO
    jclass_def_field_int(config, "screenWidthDp", "I", jv_int(wdp), false);
    jclass_def_field_int(config, "screenHeightDp", "I", jv_int(hdp), false);
    jclass_def_field_int(config, "smallestScreenWidthDp", "I", jv_int(wdp < hdp ? wdp : hdp), false);
    jclass_def_field_int(config, "densityDpi", "I", jv_int(DISPLAY_DPI), false);
    jclass_def_field_int(config, "fontScale", "F", jv_float(1.0f), false);
    jclass_def_field_int(config, "fontWeightAdjustment", "I", jv_int(0), false);
    jclass_def(config, "getLocales", "()Landroid/os/LocaleList;", false, Configuration_getLocales);

    JClass* insets = jclass_get("androidx/core/graphics/Insets");
    jclass_def_field_int(insets, "left", "I", jv_int(0), false);
    jclass_def_field_int(insets, "top", "I", jv_int(0), false);
    jclass_def_field_int(insets, "right", "I", jv_int(0), false);
    jclass_def_field_int(insets, "bottom", "I", jv_int(0), false);

    // The activity: MainActivity, a GameActivity.
    JClass* activity = jclass_get("android/app/Activity");
    JClass* game_activity = jclass_get("com/google/androidgamesdk/GameActivity");
    JClass* main_activity = jclass_get("com/jagex/android/MainActivity");
    jclass_set_super(game_activity, activity);
    jclass_set_super(main_activity, game_activity);
    jclass_def(activity, "getClassLoader", "()Ljava/lang/ClassLoader;", false, Activity_getClassLoader);
    jclass_def(activity, "getAssets", "()Landroid/content/res/AssetManager;", false, Activity_getAssets);
    jclass_def(activity, "finish", "()V", false, Activity_finish);
    jclass_def(game_activity, "getWindowInsets", "(I)Landroidx/core/graphics/Insets;", false, Activity_getInsets);
    jclass_def(game_activity, "getWaterfallInsets", "()Landroidx/core/graphics/Insets;", false, Activity_getInsets);
    jclass_def(game_activity, "getDlError", "()Ljava/lang/String;", false, Activity_getDlError);
    jclass_def(main_activity, "getAndroidApplicationContext", "()Lcom/jagex/android/ApplicationContext;", false, Activity_getAndroidApplicationContext);
    jclass_def(main_activity, "getJagexMobileSDKWrapper", "()Lcom/jagex/android/JagexMobileSDKWrapper;", false, Activity_getJagexMobileSDKWrapper);

    JClass* ac = jclass_get("com/jagex/android/ApplicationContext");
    jclass_def(ac, "getBuildBrand", "()Ljava/lang/String;", false, AC_getBuildBrand);
    jclass_def(ac, "getBuildDevice", "()Ljava/lang/String;", false, AC_getBuildDevice);
    jclass_def(ac, "getBuildModel", "()Ljava/lang/String;", false, AC_getBuildModel);
    jclass_def(ac, "getBuildProduct", "()Ljava/lang/String;", false, AC_getBuildProduct);
    jclass_def(ac, "getBuildVersionRelease", "()Ljava/lang/String;", false, AC_getBuildVersionRelease);
    jclass_def(ac, "getBuildVersionSDK", "()I", false, AC_getBuildVersionSDK);
    jclass_def(ac, "getDPIDensity", "()I", false, AC_getDPIDensity);
    jclass_def(ac, "getDPIX", "()F", false, AC_getDPI);
    jclass_def(ac, "getDPIY", "()F", false, AC_getDPI);
    jclass_def(ac, "getPhysicalScreenWidth", "()F", false, AC_getPhysicalScreenWidth);
    jclass_def(ac, "getPhysicalScreenHeight", "()F", false, AC_getPhysicalScreenHeight);
    jclass_def(ac, "getScreenOrientation", "()I", false, AC_getScreenOrientation);
    jclass_def(ac, "getPublicStorage", "()Ljava/lang/String;", false, AC_getPublicStorage);
    jclass_def(ac, "getPictureStorage", "()Ljava/lang/String;", false, AC_getPictureStorage);
    jclass_def(ac, "getRuntimeMaxMemory", "()I", false, AC_getRuntimeMaxMemory);
    jclass_def(ac, "getRuntimeHeapSize", "()I", false, AC_getRuntimeHeapSize);
    jclass_def(ac, "getRuntimeFreeHeapSize", "()I", false, AC_getRuntimeFreeHeapSize);
    jclass_def(ac, "getBatteryLevelPercent", "()I", false, AC_getBatteryLevelPercent);
    jclass_def(ac, "isBatteryCharging", "()Z", false, AC_isBatteryCharging);
    jclass_def(ac, "isWifiAvailable", "()Z", false, AC_isWifiAvailable);
    jclass_def(ac, "getClipboardTextContents", "()Ljava/lang/String;", false, AC_getClipboardTextContents);
    jclass_def(ac, "setClipboardTextContents", "(Ljava/lang/String;)V", false, AC_setClipboardTextContents);
    jclass_def(ac, "openBrowser", "(Ljava/lang/String;)V", false, AC_openBrowser);
    jclass_def(ac, "openOverlaidBrowser", "(Ljava/lang/String;)V", false, AC_openBrowser);
    jclass_def(ac, "keepScreenOn", "(Z)V", false, AC_keepScreenOn);
    jclass_def(ac, "addCrashlyticsLog", "(Ljava/lang/String;)V", false, AC_addCrashlyticsLog);

    JClass* sdk = jclass_get("com/jagex/android/JagexMobileSDKWrapper");
    jclass_def(sdk, "init", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;"
                            "Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
               false, SDK_init);
    jclass_def(sdk, "loadPreferenceFromDevice", "(Ljava/lang/String;I)I", false, SDK_loadInt);
    jclass_def(sdk, "loadPreferenceFromDevice", "(Ljava/lang/String;Z)Z", false, SDK_loadBool);
    jclass_def(sdk, "loadPreferenceFromDevice", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", false, SDK_loadString);
    jclass_def(sdk, "storePreferenceOnDevice", "(Ljava/lang/String;I)Z", false, SDK_storeInt);
    jclass_def(sdk, "storePreferenceOnDevice", "(Ljava/lang/String;Z)Z", false, SDK_storeBool);
    jclass_def(sdk, "storePreferenceOnDevice", "(Ljava/lang/String;Ljava/lang/String;)Z", false, SDK_storeString);
    jclass_def(sdk, "removePreferenceFromDevice", "(Ljava/lang/String;)Z", false, SDK_removePref);
    jclass_def(sdk, "isMobileCMPReady", "()Z", false, SDK_isMobileCMPReady);
    jclass_def(sdk, "getNotificationEnabled", "()I", false, SDK_getNotificationEnabled);
    jclass_def(sdk, "getResultCode", "()I", false, SDK_getResultCode);
    jclass_def(sdk, "setResultCode", "(I)V", false, SDK_setResultCode);
    jclass_def(sdk, "getSessionId", "()Ljava/lang/String;", false, SDK_getSessionId);
    jclass_def(sdk, "setSessionId", "(Ljava/lang/String;)V", false, SDK_setSessionId);
    jclass_def(sdk, "getSSOToken", "()Ljava/lang/String;", false, SDK_getSSOToken);
    jclass_def(sdk, "setSSOTokenState", "(Ljava/lang/String;I)V", false, SDK_setSSOTokenState);
    jclass_def(sdk, "authenticateWithJagexWeb", "()V", false, SDK_authenticateWithJagexWeb);
    jclass_def(sdk, "isJagexWebSignInInProgress", "()Z", false, SDK_isJagexWebSignInInProgress);
    jclass_def(sdk, "checkForPendingTransactions", "()V", false, SDK_checkForPendingTransactions);
    jclass_def(sdk, "getPendingTransactionCheckState", "()I", false, SDK_getPendingTransactionCheckState);
    jclass_def(sdk, "applyPendingTransactions", "()V", false, SDK_applyPendingTransactions);
    jclass_def(sdk, "getPendingTransactionApplicationState", "()I", false, SDK_getPendingTransactionApplicationState);
    jclass_def(sdk, "beginFetchPurchaseHistory", "()V", false, SDK_beginFetchPurchaseHistory);
    jclass_def(sdk, "getPurchaseHistoryStatus", "()I", false, SDK_getPurchaseHistoryStatus);
    jclass_def(sdk, "getPurchaseStatus", "()I", false, SDK_getPurchaseStatus);
    jclass_def(sdk, "setCurrentCharacterAccountId", "(Ljava/lang/String;)V", false, SDK_setCurrentCharacterAccountId);
    jclass_def(sdk, "initialiseMobileCMP", "()V", false, SDK_noop);
    jclass_def(sdk, "initialiseAnalyticsService", "()V", false, SDK_noop);
    jclass_def(sdk, "initialiseAttributionService", "()V", false, SDK_noop);
    jclass_def(sdk, "initialiseNotificationService", "()V", false, SDK_noop);
    jclass_def(sdk, "isUserAuthenticated", "()Z", false, SDK_isUserAuthenticated);
    jclass_def(sdk, "claimEarlyJagexWebResult", "()Z", false, SDK_claimEarlyJagexWebResult);
    jclass_def(sdk, "revokeOAuth2Credentials", "()V", false, SDK_revokeOAuth2Credentials);
    jclass_def(sdk, "clearAccessAndRefreshTokens", "()V", false, SDK_clearTokens);
    jclass_def(sdk, "requestGameToken", "()V", false, SDK_requestGameToken);
    jclass_def(sdk, "requestOAuth2Tokens", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V", false, SDK_requestOAuth2Tokens);

    JClass* kb = jclass_get("com/jagex/android/AndroidKeyboard");
    jclass_def(kb, "isVisible", "()Z", true, KB_isVisible);
    jclass_def(kb, "show", "(ILjava/lang/String;IZZI)V", true, KB_show);
    jclass_def(kb, "hide", "()V", true, KB_hide);
    jclass_def(kb, "keyCodeToUnicodeCharacter", "(II)I", true, KB_keyCodeToUnicode);
    jclass_def(kb, "keyCodeToUnicodeCharacter", "(III)I", true, KB_keyCodeToUnicode);

    JClass* ci = jclass_get("com/jagex/android/CacheInitialiser");
    jclass_def(ci, "setTargetDir", "(Ljava/lang/String;)V", true, CI_setTargetDir);
    jclass_def(ci, "requestTargetDirectoryWritable", "()Z", true, CI_requestTargetDirectoryWritable);

    JClass* sa = jclass_get("com/jagex/bootstrap/StartupArguments");
    jclass_def(sa, "GetArgumentCount", "()I", false, SA_getArgumentCount);
}

void java_init(void) {
    mutexInit(&g_sso_lock);
    define_classes();
    g_class_loader = jobj_pin(jobj_new(jclass_get("dalvik/system/PathClassLoader"), NULL));
    jclass_set_super(jclass_get("dalvik/system/PathClassLoader"), jclass_get("java/lang/ClassLoader"));
    g_locale = jobj_pin(jobj_new(jclass_get("java/util/Locale"), NULL));
    g_locale_list = jobj_pin(jobj_new(jclass_get("android/os/LocaleList"), NULL));
    g_zero_insets = jobj_pin(jobj_new(jclass_get("androidx/core/graphics/Insets"), NULL));
    g_asset_manager = jobj_pin(jobj_new(jclass_get("android/content/res/AssetManager"), NULL));
    g_configuration = jobj_pin(jobj_new(jclass_get("android/content/res/Configuration"), NULL));
    g_app_context = jobj_pin(jobj_new(jclass_get("com/jagex/android/ApplicationContext"), NULL));
    g_sdk = jobj_pin(jobj_new(jclass_get("com/jagex/android/JagexMobileSDKWrapper"), NULL));
    g_activity = jobj_pin(jobj_new(jclass_get("com/jagex/android/MainActivity"), NULL));
}
