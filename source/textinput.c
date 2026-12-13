/* SPDX-License-Identifier: MIT
 * osrsnx: text input, as the app's com.jagex.android.AndroidKeyboard with
 * the console's software keyboard.
 *
 * On Android the engine opens the keyboard with the static
 * AndroidKeyboard.show(type, text, maxLength, setTextMode, editMenu,
 * textAssist). That puts a hidden EditText (com.jagex.android.a) over the
 * game with the field's text, input type and IME options (from the type, enum
 * com.jagex.android.c0), and shows the IME. The EditText feeds every change
 * back to the engine through com.jagex.android.b0, which calls the engine's
 * exported natives on com.jagex.android.ru:
 *   - text changed: the common prefix of the old and new text is kept, each
 *     removed character is a Backspace key (hx(67) down, wv(67, 0) up), each
 *     added UTF-16 unit is typed with bu(c). In setTextMode the whole text
 *     goes first to ax(text, cursor), and the keys only if it returns false.
 *   - the IME's Done action (every type but the multi-line one): Enter, hx(66)
 *     then wv(66, '\n').
 * AndroidKeyboard.hide() closes it; isVisible() reports show/hide, and Back
 * on the IME counts as hide().
 *
 * Here the keyboard is Horizon's software keyboard applet, which is modal: a
 * show() (or setCurrentText(..., reopen)) from the engine's thread is opened
 * on the UI thread's loop (textinput_poll). Its starting text is the field's;
 * OK reports the edit as above and then presses Done, as tapping Done on a
 * phone keyboard after typing; Cancel is Back.
 *
 * A request opens the keyboard only after a touch: once it has closed, a
 * request that comes before the player touches the screen again is dropped,
 * so a field that asks again on its own cannot reopen it in a loop.
 */
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "jvm.h"
#include "osrsnx.h"

/* com.jagex.android.c0: the keyboard types the engine passes to show() */
enum {
    KB_ALPHA = 0,
    KB_NUMBER = 1,
    KB_PASSWORD = 2,
    KB_AUTHENTICATOR = 3,
    KB_EMAIL = 4,
    KB_CONSOLE = 5,
    KB_DOB = 6,
    KB_ALPHA_MULTILINE = 7,
};
static const char* const kTypeNames[] = {"alpha", "number", "password", "authenticator",
                                         "email", "console", "date of birth", "multi-line"};

enum { KEYCODE_ENTER = 66, KEYCODE_DEL = 67 };

#define TEXT_MAX 0x1000   // bytes of UTF-8 from the keyboard

static Mutex g_lock;
static struct {
    bool pending;          // show() / setCurrentText(reopen) since the last poll
    int type, max_length;  // as show() gave them; max_length < 0: none
    bool set_text_mode;
} g_req;
static char* g_text;       // the EditText's text, UTF-8
static int g_type = KB_ALPHA, g_max_length = -1;
static bool g_set_text_mode;
static bool g_visible;     // AndroidKeyboard.isVisible()
static bool g_armed = true;

/* the engine's natives (exported Java_com_jagex_android_ru_*) */
static void (*g_type_char)(JNIEnv*, jclass, jint);              // bu
static void (*g_key_down)(JNIEnv*, jclass, jint);               // hx
static void (*g_key_up)(JNIEnv*, jclass, jint, jint);           // wv
static jboolean (*g_set_text)(JNIEnv*, jclass, jstring, jint);  // ax
static jclass g_ru;

static void set_text(const char* t) {
    free(g_text);
    g_text = strdup(t ? t : "");
}

/// The UTF-16 units of UTF-8 text, as Java's String holds it; returns the
/// count (out may be NULL).
static int to_utf16(const char* s, uint16_t* out, int max) {
    int n = 0;
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        uint32_t c;
        int len;
        if (*p < 0x80) {
            c = *p;
            len = 1;
        } else if ((*p & 0xe0) == 0xc0) {
            c = *p & 0x1f;
            len = 2;
        } else if ((*p & 0xf0) == 0xe0) {
            c = *p & 0x0f;
            len = 3;
        } else if ((*p & 0xf8) == 0xf0) {
            c = *p & 0x07;
            len = 4;
        } else {
            p++;   // a stray continuation byte
            continue;
        }
        int i = 1;
        for (; i < len && (p[i] & 0xc0) == 0x80; i++)
            c = (c << 6) | (p[i] & 0x3f);
        p += i;
        if (i < len)
            continue;   // a truncated sequence
        if (c >= 0x10000) {
            c -= 0x10000;
            if (out && n + 1 < max) {
                out[n] = (uint16_t)(0xd800 | (c >> 10));
                out[n + 1] = (uint16_t)(0xdc00 | (c & 0x3ff));
            }
            n += 2;
        } else {
            if (out && n < max)
                out[n] = (uint16_t)c;
            n++;
        }
    }
    return n;
}

/* ---- com.jagex.android.AndroidKeyboard (static methods) ---- */

static void request(int type, const char* text, int max_length, bool set_text_mode) {
    mutexLock(&g_lock);
    set_text(text);
    g_req.pending = true;
    g_req.type = type;
    g_req.max_length = max_length;
    g_req.set_text_mode = set_text_mode;
    g_visible = true;
    mutexUnlock(&g_lock);
}

// show(int type, String text, int maxLength, boolean setTextMode, boolean editMenu, int textAssist)
static jvalue AK_show(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e;
    (void)s;
    const int type = (a[0].i >= KB_ALPHA && a[0].i <= KB_ALPHA_MULTILINE) ? a[0].i : KB_ALPHA;
    const char* text = a[1].l ? jstr_utf8((jstring)a[1].l) : "";
    LOGI("textinput: show(%s, %d characters, max length %d%s%s)", kTypeNames[type], to_utf16(text, NULL, 0), a[2].i,
         a[3].z ? ", set-text mode" : "", a[4].z ? ", edit menu" : "");
    request(type, text, a[2].i, a[3].z);
    return jv_void();
}

static jvalue AK_hide(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e;
    (void)s;
    (void)a;
    mutexLock(&g_lock);
    if (g_visible)
        LOGI("textinput: hide()");
    g_visible = false;
    g_req.pending = false;
    g_armed = true;
    mutexUnlock(&g_lock);
    return jv_void();
}

static jvalue AK_isVisible(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e;
    (void)s;
    (void)a;
    mutexLock(&g_lock);
    const bool v = g_visible;
    mutexUnlock(&g_lock);
    return jv_bool(v);
}

// setCurrentText(String text, int maxLength, boolean reopen): the EditText's
// text replaced (not reported back); reopen shows the IME again.
static jvalue AK_setCurrentText(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e;
    (void)s;
    const char* t = a[0].l ? jstr_utf8((jstring)a[0].l) : "";
    mutexLock(&g_lock);
    if (a[1].i >= 0)
        g_max_length = a[1].i;
    const int type = g_type, max_length = g_max_length;
    const bool mode = g_set_text_mode;
    set_text(t);
    mutexUnlock(&g_lock);
    if (a[2].z)
        request(type, t, max_length, mode);
    return jv_void();
}

static jvalue AK_nothing(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e;
    (void)s;
    (void)a;
    return jv_void();
}

/// KeyCharacterMap.get(keyCode, metaState) of a virtual US keyboard.
static jint key_char(jint code, jint meta) {
    const bool shift = meta & 0x1;   // META_SHIFT_ON
    if (code >= 29 && code <= 54)    // KEYCODE_A..Z
        return (shift ? 'A' : 'a') + (code - 29);
    if (code >= 7 && code <= 16)     // KEYCODE_0..9
        return shift ? ")!@#$%^&*("[code - 7] : '0' + (code - 7);
    switch (code) {
    case 62: return ' ';
    case KEYCODE_ENTER: return '\n';
    case 61: return '\t';
    case 55: return shift ? '<' : ',';
    case 56: return shift ? '>' : '.';
    case 76: return shift ? '?' : '/';
    case 69: return shift ? '_' : '-';
    case 70: return shift ? '+' : '=';
    case 74: return shift ? ':' : ';';
    case 75: return shift ? '"' : '\'';
    case 71: return shift ? '{' : '[';
    case 72: return shift ? '}' : ']';
    case 73: return shift ? '|' : '\\';
    case 68: return shift ? '~' : '`';
    case 77: return '@';
    case 81: return '+';
    case 18: return '#';
    case 17: return '*';
    default: return 0;
    }
}
static jvalue AK_keyChar(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e;
    (void)s;
    return jv_int(key_char(a[0].i, a[1].i));
}

void textinput_define_classes(void) {
    mutexInit(&g_lock);
    JClass* ak = jclass_get("com/jagex/android/AndroidKeyboard");
    jclass_def(ak, "show", "(ILjava/lang/String;IZZI)V", true, AK_show);
    jclass_def(ak, "hide", "()V", true, AK_hide);
    jclass_def(ak, "isVisible", "()Z", true, AK_isVisible);
    jclass_def(ak, "setCurrentText", "(Ljava/lang/String;IZ)V", true, AK_setCurrentText);
    jclass_def(ak, "SetCurrentSelection", "(II)V", true, AK_nothing);   // the cursor stays at the end
    jclass_def(ak, "showEditMenu", "(II)V", true, AK_nothing);          // the copy/paste menu: none here
    jclass_def(ak, "hideEditMenu", "()V", true, AK_nothing);
    jclass_def(ak, "setupMainActivity", "(Lcom/google/androidgamesdk/GameActivity;)V", true, AK_nothing);
    jclass_def(ak, "setIsPhysicalKeyboardPresent", "(Z)V", true, AK_nothing);
    jclass_def(ak, "keyCodeToUnicodeCharacter", "(II)I", true, AK_keyChar);
    jclass_def(ak, "keyCodeToUnicodeCharacter", "(III)I", true, AK_keyChar);
}

/// After the engine is loaded: its keyboard natives, by their exported names.
void textinput_init(void* (*engine_sym)(const char* name)) {
    g_type_char = engine_sym("Java_com_jagex_android_ru_bu");
    g_key_down = engine_sym("Java_com_jagex_android_ru_hx");
    g_key_up = engine_sym("Java_com_jagex_android_ru_wv");
    g_set_text = engine_sym("Java_com_jagex_android_ru_ax");
    g_ru = jclass_object(jclass_get("com/jagex/android/ru"));
    if (g_type_char && g_key_down && g_key_up)
        LOGI("textinput: the software keyboard is ready");
    else
        LOGE("textinput: the engine has no keyboard natives (ru.bu/hx/wv)");
}

/// A finger went down: the next request for the keyboard may open it.
void textinput_touch(void) {
    mutexLock(&g_lock);
    g_armed = true;
    mutexUnlock(&g_lock);
}

static void press(JNIEnv* env, int code, int ch) {
    g_key_down(env, g_ru, code);
    g_key_up(env, g_ru, code, ch);
}

/// b0.b: the change from the old text to the new as Backspaces and typed
/// characters.
static void report_edit(JNIEnv* env, const char* old_text, const char* new_text) {
    const int on = to_utf16(old_text, NULL, 0), nn = to_utf16(new_text, NULL, 0);
    uint16_t* o = calloc((size_t)on + 1, sizeof(uint16_t));
    uint16_t* n = calloc((size_t)nn + 1, sizeof(uint16_t));
    to_utf16(old_text, o, on);
    to_utf16(new_text, n, nn);
    int same = 0;
    while (same < on && same < nn && o[same] == n[same])
        same++;
    for (int i = same; i < on; i++)
        press(env, KEYCODE_DEL, 0);
    for (int i = same; i < nn; i++)
        g_type_char(env, g_ru, n[i]);
    LOGI("textinput: %d deleted, %d typed", on - same, nn - same);
    free(o);
    free(n);
}

/// On the UI thread, after its looper: opens the keyboard the engine asked for.
void textinput_poll(JNIEnv* env) {
    mutexLock(&g_lock);
    if (!g_req.pending) {
        mutexUnlock(&g_lock);
        return;
    }
    g_req.pending = false;
    if (!g_armed || !g_type_char) {
        mutexUnlock(&g_lock);
        return;
    }
    g_armed = false;
    g_type = g_req.type;
    g_max_length = g_req.max_length;
    g_set_text_mode = g_req.set_text_mode;
    const int type = g_type, max_length = g_max_length;
    const bool set_text_mode = g_set_text_mode;
    char* initial = strdup(g_text ? g_text : "");
    mutexUnlock(&g_lock);

    const bool numeric = type == KB_NUMBER || type == KB_AUTHENTICATOR || type == KB_DOB;
    const bool multiline = type == KB_ALPHA_MULTILINE;

    SwkbdConfig kbd;
    char* out = calloc(1, TEXT_MAX);
    Result rc = swkbdCreate(&kbd, 0);
    if (R_SUCCEEDED(rc)) {
        if (type == KB_PASSWORD)
            swkbdConfigMakePresetPassword(&kbd);
        else
            swkbdConfigMakePresetDefault(&kbd);
        if (numeric)
            swkbdConfigSetType(&kbd, SwkbdType_NumPad);
        if (multiline)
            swkbdConfigSetReturnButtonFlag(&kbd, 1);
        if (max_length > 0)
            swkbdConfigSetStringLenMax(&kbd, (u32)max_length);
        swkbdConfigSetInitialText(&kbd, initial);
        swkbdConfigSetInitialCursorPos(&kbd, 1);   // after the text
        rc = swkbdShow(&kbd, out, TEXT_MAX);
        swkbdClose(&kbd);
    }

    if (R_FAILED(rc)) {
        // Cancel is Back on the IME, which the EditText turns into hide().
        if (rc == MAKERESULT(Module_Libnx, LibnxError_LibAppletBadExit))
            LOGI("textinput: keyboard cancelled");
        else
            LOGE("textinput: the software keyboard did not open: 0x%x", rc);
        mutexLock(&g_lock);
        g_visible = false;
        mutexUnlock(&g_lock);
    } else {
        mutexLock(&g_lock);
        set_text(out);
        mutexUnlock(&g_lock);
        bool handled = false;
        if (set_text_mode && g_set_text) {
            jstring s = jstr_new(out);
            handled = g_set_text(env, g_ru, s, to_utf16(out, NULL, 0));
            (*env)->DeleteLocalRef(env, s);
        }
        if (!handled)
            report_edit(env, initial, out);
        // Done (IME action 6) on every type but the multi-line one: Enter.
        if (!multiline)
            press(env, KEYCODE_ENTER, '\n');
    }
    free(out);
    free(initial);
}
