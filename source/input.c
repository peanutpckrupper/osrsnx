/* SPDX-License-Identifier: MIT
 * osrsnx: the touch screen, as Android MotionEvents.
 *
 * GameActivity's onTouchEventNative takes the event's scalar fields as
 * arguments and reads each pointer back through the MotionEvent's Java
 * methods (getPointerId, getToolType, getRawX/Y, getAxisValue) before it
 * returns, so one pinned MotionEvent object serves every event: its methods
 * read the event being delivered.
 *
 * Horizon reports the fingers on the screen each frame; this turns changes
 * into Android's sequence: ACTION_DOWN for the first finger, POINTER_DOWN /
 * POINTER_UP (with the pointer's index) for others, MOVE while fingers move,
 * ACTION_UP when the last one lifts.
 */
#include <string.h>
#include <switch.h>

#include "jvm.h"
#include "osrsnx.h"

void ndk_window_size(int* w, int* h);
jobject java_activity(void);
void textinput_touch(void);

#define MAX_POINTERS 10

enum {
    ACTION_DOWN = 0,
    ACTION_UP = 1,
    ACTION_MOVE = 2,
    ACTION_POINTER_DOWN = 5,
    ACTION_POINTER_UP = 6,
    ACTION_POINTER_INDEX_SHIFT = 8,
    SOURCE_TOUCHSCREEN = 0x1002,
    TOOL_TYPE_FINGER = 1,
    TOUCH_DEVICE_ID = 1,
};

typedef struct {
    int id;
    float x, y, major, minor;
} Pointer;

static struct {
    int action;
    int count;
    Pointer p[MAX_POINTERS];
    jlong event_ms, down_ms;
} g_ev;

static jobject g_motion_event;
static Pointer g_down[MAX_POINTERS];   // fingers down after the last event
static int g_ndown;
static jlong g_down_ms;
static float g_touch_w = 1280.0f, g_touch_h = 720.0f;   // Horizon's touch space

static const Pointer* ptr_at(const jvalue* a) {
    const int i = a[0].i;
    return i >= 0 && i < g_ev.count ? &g_ev.p[i] : &g_ev.p[0];
}

static jvalue ME_getDeviceId(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(TOUCH_DEVICE_ID); }
static jvalue ME_getSource(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(SOURCE_TOUCHSCREEN); }
static jvalue ME_getAction(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(g_ev.action); }
static jvalue ME_getEventTime(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_long(g_ev.event_ms); }
static jvalue ME_getDownTime(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_long(g_ev.down_ms); }
static jvalue ME_zero(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(0); }
static jvalue ME_zero_long(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_long(0); }
static jvalue ME_one_float(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_float(1.0f); }
static jvalue ME_zero_float(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_float(0.0f); }
static jvalue ME_getPointerCount(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(g_ev.count); }
static jvalue ME_getPointerId(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; return jv_int(ptr_at(a)->id); }
static jvalue ME_getToolType(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_int(TOOL_TYPE_FINGER); }
static jvalue ME_getRawX(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; return jv_float(ptr_at(a)->x); }
static jvalue ME_getRawY(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; return jv_float(ptr_at(a)->y); }
static jvalue ME_getX(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_float(g_ev.p[0].x); }
static jvalue ME_getY(JNIEnv* e, jobject s, const jvalue* a) { (void)e; (void)s; (void)a; return jv_float(g_ev.p[0].y); }

static float axis(const Pointer* p, int axis) {
    switch (axis) {
    case 0: return p->x;            // AXIS_X
    case 1: return p->y;            // AXIS_Y
    case 2: return 1.0f;            // AXIS_PRESSURE
    case 3: return 0.1f;            // AXIS_SIZE
    case 4: case 6: return p->major; // AXIS_TOUCH_MAJOR, AXIS_TOOL_MAJOR
    case 5: case 7: return p->minor; // AXIS_TOUCH_MINOR, AXIS_TOOL_MINOR
    default: return 0.0f;
    }
}
// getAxisValue(int axis, int pointerIndex)
static jvalue ME_getAxisValue(JNIEnv* e, jobject s, const jvalue* a) {
    (void)e; (void)s;
    jvalue idx = a[1];
    return jv_float(axis(ptr_at(&idx), a[0].i));
}
// getHistoricalAxisValue(int axis, int pointerIndex, int pos): no history is
// ever reported (historySize 0), so this is the current value.
static jvalue ME_getHistoricalAxisValue(JNIEnv* e, jobject s, const jvalue* a) { return ME_getAxisValue(e, s, a); }

void input_define_classes(void) {
    JClass* me = jclass_get("android/view/MotionEvent");
    jclass_def(me, "getDeviceId", "()I", false, ME_getDeviceId);
    jclass_def(me, "getSource", "()I", false, ME_getSource);
    jclass_def(me, "getAction", "()I", false, ME_getAction);
    jclass_def(me, "getActionMasked", "()I", false, ME_getAction);
    jclass_def(me, "getEventTime", "()J", false, ME_getEventTime);
    jclass_def(me, "getDownTime", "()J", false, ME_getDownTime);
    jclass_def(me, "getFlags", "()I", false, ME_zero);
    jclass_def(me, "getMetaState", "()I", false, ME_zero);
    jclass_def(me, "getActionButton", "()I", false, ME_zero);
    jclass_def(me, "getButtonState", "()I", false, ME_zero);
    jclass_def(me, "getClassification", "()I", false, ME_zero);
    jclass_def(me, "getEdgeFlags", "()I", false, ME_zero);
    jclass_def(me, "getHistorySize", "()I", false, ME_zero);
    jclass_def(me, "getHistoricalEventTime", "(I)J", false, ME_zero_long);
    jclass_def(me, "getPointerCount", "()I", false, ME_getPointerCount);
    jclass_def(me, "getPointerId", "(I)I", false, ME_getPointerId);
    jclass_def(me, "getToolType", "(I)I", false, ME_getToolType);
    jclass_def(me, "getRawX", "(I)F", false, ME_getRawX);
    jclass_def(me, "getRawY", "(I)F", false, ME_getRawY);
    jclass_def(me, "getRawX", "()F", false, ME_getX);
    jclass_def(me, "getRawY", "()F", false, ME_getY);
    jclass_def(me, "getX", "()F", false, ME_getX);
    jclass_def(me, "getY", "()F", false, ME_getY);
    jclass_def(me, "getX", "(I)F", false, ME_getRawX);
    jclass_def(me, "getY", "(I)F", false, ME_getRawY);
    jclass_def(me, "getXPrecision", "()F", false, ME_one_float);
    jclass_def(me, "getYPrecision", "()F", false, ME_one_float);
    jclass_def(me, "getPressure", "(I)F", false, ME_one_float);
    jclass_def(me, "getSize", "(I)F", false, ME_zero_float);
    jclass_def(me, "getAxisValue", "(II)F", false, ME_getAxisValue);
    jclass_def(me, "getHistoricalAxisValue", "(III)F", false, ME_getHistoricalAxisValue);
}

typedef jboolean (*TouchFn)(JNIEnv*, jobject, jlong, jobject, jint, jint, jint, jint, jint, jlong, jlong, jint, jint,
                            jint, jint, jint, jint, jfloat, jfloat);
static TouchFn g_touch;
static jlong g_handle;
static int g_window_w, g_window_h;

void input_init(void* on_touch_native, jlong handle) {
    g_touch = (TouchFn)on_touch_native;
    g_handle = handle;
    ndk_window_size(&g_window_w, &g_window_h);
    g_motion_event = jobj_pin(jobj_new(jclass_get("android/view/MotionEvent"), NULL));
    hidInitializeTouchScreen();
    LOGI("input: touch screen %s, window %dx%d", g_touch ? "on" : "off (no onTouchEventNative)", g_window_w,
         g_window_h);
}

static jlong now_ms(void) { return (jlong)(armTicksToNs(armGetSystemTick()) / 1000000ULL); }

static void deliver(JNIEnv* env, int action, const Pointer* p, int count) {
    g_ev.action = action;
    g_ev.count = count;
    memcpy(g_ev.p, p, (size_t)count * sizeof(Pointer));
    g_ev.event_ms = now_ms();
    g_ev.down_ms = g_down_ms;
    const jboolean handled = g_touch(env, java_activity(), g_handle, g_motion_event, count, 0, TOUCH_DEVICE_ID,
                                     SOURCE_TOUCHSCREEN, action, g_ev.event_ms, g_ev.down_ms, 0, 0, 0, 0, 0, 0, 1.0f, 1.0f);
    static int logged;
    if (logged < 16) {
        logged++;
        LOGI("input: action 0x%x, %d pointer(s), first id %d at %.0f,%.0f: %s", action, count, p[0].id, p[0].x, p[0].y,
             handled ? "handled" : "not handled");
    }
}

static int find(const Pointer* p, int n, int id) {
    for (int i = 0; i < n; i++)
        if (p[i].id == id)
            return i;
    return -1;
}

void input_poll(JNIEnv* env) {
    if (!g_touch)
        return;
    HidTouchScreenState st;
    if (hidGetTouchScreenStates(&st, 1) == 0)
        return;
    // Horizon's touch space is 1280x720; a reading past it means the screen
    // reports in its panel's 1920x1080.
    Pointer now[MAX_POINTERS];
    int n = 0;
    for (int i = 0; i < st.count && n < MAX_POINTERS; i++) {
        const HidTouchState* t = &st.touches[i];
        if ((t->x > 1280 || t->y > 720) && g_touch_w < 1920.0f) {
            g_touch_w = 1920.0f;
            g_touch_h = 1080.0f;
            LOGI("input: touch reports 1920x1080 (x %u, y %u)", t->x, t->y);
        }
        now[n].id = (int)t->finger_id;
        now[n].x = (float)t->x * (float)g_window_w / g_touch_w;
        now[n].y = (float)t->y * (float)g_window_h / g_touch_h;
        now[n].major = (float)(t->diameter_x > t->diameter_y ? t->diameter_x : t->diameter_y);
        now[n].minor = (float)(t->diameter_x < t->diameter_y ? t->diameter_x : t->diameter_y);
        n++;
    }
    static bool logged;
    if (n && !logged) {
        logged = true;
        LOGI("input: first touch at %u,%u -> %.0f,%.0f", st.touches[0].x, st.touches[0].y, now[0].x, now[0].y);
    }

    // Lifted fingers, one event each, the lifted one still in the list.
    for (int i = g_ndown - 1; i >= 0; i--) {
        if (find(now, n, g_down[i].id) >= 0)
            continue;
        const int action = g_ndown == 1 ? ACTION_UP : (ACTION_POINTER_UP | (i << ACTION_POINTER_INDEX_SHIFT));
        deliver(env, action, g_down, g_ndown);
        memmove(&g_down[i], &g_down[i + 1], (size_t)(g_ndown - i - 1) * sizeof(Pointer));
        g_ndown--;
    }
    // Moves of fingers still down.
    bool moved = false;
    for (int i = 0; i < g_ndown; i++) {
        const int j = find(now, n, g_down[i].id);
        if (now[j].x != g_down[i].x || now[j].y != g_down[i].y) {
            g_down[i] = now[j];
            moved = true;
        }
    }
    if (moved)
        deliver(env, ACTION_MOVE, g_down, g_ndown);
    // New fingers, one event each, added at the end.
    for (int j = 0; j < n; j++) {
        if (find(g_down, g_ndown, now[j].id) >= 0)
            continue;
        if (g_ndown == 0)
            g_down_ms = now_ms();
        textinput_touch();   // a tap may open the keyboard (textinput.c)
        g_down[g_ndown++] = now[j];
        const int action =
            g_ndown == 1 ? ACTION_DOWN : (ACTION_POINTER_DOWN | ((g_ndown - 1) << ACTION_POINTER_INDEX_SHIFT));
        deliver(env, action, g_down, g_ndown);
    }
}
