/* SPDX-License-Identifier: MIT
 * osrsnx: runs the Old School RuneScape Android engine natively on a
 * Switch 2 with kaiHEN.
 *
 * main() does what Android does for the app: it loads the engine library
 * from the APK, runs its constructors, and then plays the part of the Java
 * activity (MainActivity, a GameActivity): onCreate's initializeNativeCode,
 * onStart, onResume, the surface callbacks and window focus. The engine's
 * own thread (android_main) runs the game; this thread is the UI thread.
 */
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "apk.h"
#include "elf_loader.h"
#include "jvm.h"
#include "osrsnx.h"
#include "prefs.h"
#include "shim.h"

#define OSRSNX_VERSION "0.4.1"

SoModule g_engine;

void fd_init(void);
void stdio_init(void);
void pthread_shim_init(void);
void mem_init(void);
void opensl_init(void);
void java_init(void);
void ndk_load_language(void);
void ndk_window_size(int* w, int* h);
jobject java_activity(void);
jobject java_asset_manager(void);
jobject java_configuration(void);
bool java_finish_requested(void);
void* b_ALooper_prepare(int opts);
int b_ALooper_pollOnce(int timeout_ms, int* out_fd, int* out_events, void** out_data);

/// Shows a message on the console's screen and waits for + (only before the
/// engine owns the screen).
static void __attribute__((noreturn)) fail(const char* fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    LOGE("%s", msg);
    log_flush();
    consoleInit(NULL);
    printf("osrsnx " OSRSNX_VERSION "\n\n%s\n\nThe log is " OSRSNX_LOG "\n\nPress + to exit.\n", msg);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus)
            break;
        consoleUpdate(NULL);
    }
    consoleExit(NULL);
    log_close();
    exit(1);
}

static void log_environment(void) {
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    const AppletType at = appletGetAppletType();
    LOGI("applet type %d (%s), memory %llu MiB of which %llu MiB used, %d cores", (int)at,
         at == AppletType_Application || at == AppletType_SystemApplication ? "title mode" : "applet mode",
         (unsigned long long)(total >> 20), (unsigned long long)(used >> 20), cpu_core_count());
    if (at != AppletType_Application && at != AppletType_SystemApplication)
        LOGW("osrsnx is running in applet mode, with little memory: start it by holding R while opening a game");
    int w, h;
    ndk_window_size(&w, &h);
    LOGI("window %dx%d", w, h);
}

static void make_dirs(void) {
    // The engine keeps its preferences (preferences_client.dat and others) in
    // files/Old School Runescape and creates them with O_CREAT only, so the
    // directory has to be there before its first save; the game cache under
    // it (data/) it asks for through CacheInitialiser.
    const char* dirs[] = {OSRSNX_FILES_DIR, OSRSNX_FILES_DIR "/Old School Runescape", OSRSNX_CACHE_DIR, OSRSNX_OBB_DIR,
                          OSRSNX_EXT_DIR, OSRSNX_DATA_DIR "/pictures"};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        if (mkdirs(dirs[i]) != 0)
            fail("Cannot create %s.", dirs[i]);
}

/// Paths as the engine sees them: absolute, on the current device (sdmc:).
static const char* engine_path(const char* sdmc_path) {
    return strncmp(sdmc_path, "sdmc:", 5) == 0 ? sdmc_path + 5 : sdmc_path;
}

static void* load_engine_image(size_t* size) {
    Apk* split = apk_open(OSRSNX_SPLIT_APK);
    if (!split)
        fail("Cannot open " OSRSNX_SPLIT_APK ".\nCopy split_config.arm64_v8a.apk from your phone there.");
    const ApkEntry* e = apk_find(split, ENGINE_LIB_PATH);
    if (!e)
        fail("%s has no %s.", OSRSNX_SPLIT_APK, ENGINE_LIB_PATH);
    void* data = apk_read(split, e, size);
    apk_close(split);
    if (!data)
        fail("Cannot read %s from the APK.", ENGINE_LIB_PATH);
    LOGI("engine library: %zu bytes", *size);
    return data;
}

static void copy_resources(void) {
    Apk* base = apk_open(OSRSNX_BASE_APK);
    if (!base)
        fail("Cannot open " OSRSNX_BASE_APK ".\nCopy base.apk from your phone there.");
    // MainActivity.onCreate copies res/raw/cacert2023 to <files>/cacert2023.pem
    // for the engine's TLS.
    if (apk_extract(base, "res/raw/cacert2023.pem", OSRSNX_FILES_DIR "/cacert2023.pem") != 0)
        LOGE("cannot extract the CA certificates; the engine's TLS connections will fail");
    apk_close(base);
}

/* ---- the activity lifecycle, through the natives GameActivity registered ---- */

static void* engine_sym(const char* name) { return so_sym(&g_engine, name); }

static void* native(const char* name) {
    void* fn = jvm_find_native("com/google/androidgamesdk/GameActivity", name, NULL);
    if (!fn)
        LOGW("GameActivity native %s is not registered", name);
    return fn;
}

static void call_handle(const char* name, jlong handle) {
    void (*fn)(JNIEnv*, jobject, jlong) = native(name);
    if (fn) {
        LOGI("activity: %s", name);
        fn(jvm_env(), java_activity(), handle);
    }
}

static void __attribute__((noreturn)) quit(int code) {
    LOGI("osrsnx: exiting (%d)", code);
    // The engine's threads are still running: ending the process is the only
    // way to stop them without running its destructors under them.
    log_close();
    svcExitProcess();
    __builtin_unreachable();
}

static void run_activity(void) {
    JNIEnv* env = jvm_env();

    // Android's UI thread has a looper; GameActivity adds its message pipe
    // to it, and this thread runs the callbacks by polling it below.
    b_ALooper_prepare(0);

    // GameActivity.onCreate: initializeNativeCode(filesDir, obbDir,
    // externalFilesDir, assets, savedState, configuration).
    typedef jlong (*InitFn)(JNIEnv*, jobject, jstring, jstring, jstring, jobject, jbyteArray, jobject);
    InitFn init = (InitFn)so_sym(&g_engine, "Java_com_google_androidgamesdk_GameActivity_initializeNativeCode");
    if (!init)
        fail("The engine has no GameActivity initializeNativeCode.");
    LOGI("activity: initializeNativeCode");
    jlong handle = init(env, java_activity(), jstr_new(engine_path(OSRSNX_FILES_DIR)), jstr_new(engine_path(OSRSNX_OBB_DIR)),
                        jstr_new(engine_path(OSRSNX_EXT_DIR)), java_asset_manager(), NULL, java_configuration());
    if (!handle)
        fail("initializeNativeCode failed.");
    LOGI("activity: native handle 0x%llx", (unsigned long long)handle);

    call_handle("onStartNative", handle);
    call_handle("onResumeNative", handle);

    jobject surface = jobj_pin(jobj_new(jclass_get("android/view/Surface"), NULL));
    void (*surface_created)(JNIEnv*, jobject, jlong, jobject) = native("onSurfaceCreatedNative");
    void (*surface_changed)(JNIEnv*, jobject, jlong, jobject, jint, jint, jint) = native("onSurfaceChangedNative");
    void (*focus_changed)(JNIEnv*, jobject, jlong, jboolean) = native("onWindowFocusChangedNative");
    int w, h;
    ndk_window_size(&w, &h);
    if (surface_created) {
        LOGI("activity: onSurfaceCreatedNative");
        surface_created(env, java_activity(), handle, surface);
    }
    if (surface_changed) {
        LOGI("activity: onSurfaceChangedNative %dx%d", w, h);
        surface_changed(env, java_activity(), handle, surface, 1 /* PixelFormat.RGBA_8888 */, w, h);
    }
    if (focus_changed) {
        LOGI("activity: onWindowFocusChangedNative(true)");
        focus_changed(env, java_activity(), handle, JNI_TRUE);
    }

    // The touch screen, as GameActivity's onTouchEvent (input.c).
    extern void input_init(void* on_touch_native, jlong handle);
    extern void input_poll(JNIEnv* env);
    input_init(native("onTouchEventNative"), handle);
    // Text fields: the app's AndroidKeyboard, with the console's software
    // keyboard (textinput.c).
    extern void textinput_init(void* (*engine_sym)(const char* name));
    extern void textinput_poll(JNIEnv* env);
    textinput_init(engine_sym);

    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    LOGI("activity: running; press + to exit");
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus)
            quit(0);
        if (java_finish_requested())
            quit(0);
        input_poll(env);
        // The UI thread's looper: GameActivity's main-thread work runs here.
        b_ALooper_pollOnce(16, NULL, NULL, NULL);
        // A keyboard the engine asked for in that work (modal: runs here).
        textinput_poll(env);
    }
    quit(0);
}

extern bool g_crashtest_arg;
extern bool g_gl_compile_serial;

/* Mesa threading, chosen with NetLoader arguments so a crash can be narrowed
 * down without a rebuild:
 *   mesa=serial    (default) no threaded context, no background zink
 *                  compiles, no disk shader cache
 *   mesa=threaded  Mesa's defaults
 *   glcompile=serial (default) / parallel: the engine's shader compile and
 *                  link calls, from its worker contexts, one at a time */
static void mesa_options(int argc, char** argv) {
    bool serial = true;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "mesa=threaded") == 0)
            serial = false;
        else if (strcmp(argv[i], "mesa=serial") == 0)
            serial = true;
        else if (strcmp(argv[i], "glcompile=parallel") == 0)
            g_gl_compile_serial = false;
        else if (strcmp(argv[i], "glcompile=serial") == 0)
            g_gl_compile_serial = true;
    }
    if (serial) {
        setenv("GALLIUM_THREAD", "0", 1);
        setenv("ZINK_DEBUG", "nobgc", 1);
        setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
    }
    LOGI("mesa: %s (GALLIUM_THREAD=%s ZINK_DEBUG=%s MESA_SHADER_CACHE_DISABLE=%s); engine shader compiles %s",
         serial ? "serial" : "threaded", getenv("GALLIUM_THREAD") ? getenv("GALLIUM_THREAD") : "-",
         getenv("ZINK_DEBUG") ? getenv("ZINK_DEBUG") : "-",
         getenv("MESA_SHADER_CACHE_DISABLE") ? getenv("MESA_SHADER_CACHE_DISABLE") : "-",
         g_gl_compile_serial ? "one at a time" : "in parallel");
}

int main(int argc, char** argv) {
    extern bool g_watch_debug;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "crashtest") == 0)
            g_crashtest_arg = true;
        else if (strcmp(argv[i], "debug") == 0)
            g_watch_debug = true;
    }
    netlog_prepare();
    mkdirs(OSRSNX_DIR);
    log_init(OSRSNX_LOG);
    log_capture_stdio();
    watch_init();
    trace_init();
    LOGI("osrsnx " OSRSNX_VERSION);
    for (int i = 0; i < argc; i++)
        LOGI("argv[%d] = %s", i, argv[i]);
    mesa_options(argc, argv);

    fd_init();
    extern void https_init(void);
    https_init();
    stdio_init();
    pthread_shim_init();
    mem_init();
    opensl_init();
    setlocale(LC_ALL, "C.UTF-8");
    Result rc = socketInitializeDefault();
    if (R_FAILED(rc))
        LOGE("socketInitializeDefault failed: 0x%x", rc);
    else
        netlog_init();
    if (R_FAILED(psmInitialize()))
        LOGW("psm is not available; the battery reads 100%%");
    ndk_load_language();
    log_environment();

    make_dirs();
    setenv("TMPDIR", engine_path(OSRSNX_CACHE_DIR), 1);
    setenv("HOME", engine_path(OSRSNX_FILES_DIR), 1);
    setenv("EXTERNAL_STORAGE", engine_path(OSRSNX_EXT_DIR), 1);
    prefs_init(OSRSNX_FILES_DIR "/shared_prefs.txt");
    copy_resources();

    jvm_init();
    java_init();

    size_t size = 0;
    void* image = load_engine_image(&size);
    if (so_load(&g_engine, ENGINE_LIB_NAME, image, size, imports_resolve) != 0)
        fail("Cannot load the engine library. See the log.");
    free(image);
    if (g_engine.unresolved)
        LOGW("%u imports are not resolved; calling one ends the program", g_engine.unresolved);

    // The engine's code reads its stack canary through TPIDR_EL0.
    bionic_tls_setup("main thread");
    // From here the engine runs; the watchdog reports where any thread hangs.
    watch_start();
    crash_selftest_start();
    so_run_init(&g_engine);

    jint (*onload)(JavaVM*, void*) = (jint (*)(JavaVM*, void*))so_sym(&g_engine, "JNI_OnLoad");
    if (onload) {
        LOGI("JNI_OnLoad");
        onload(jvm_vm(), NULL);
    }

    run_activity();
    return 0;
}
