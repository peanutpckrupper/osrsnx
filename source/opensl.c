/* SPDX-License-Identifier: MIT
 * osrsnx: OpenSL ES, as much of it as the engine uses: an engine object, an
 * output mix, and audio players fed by a buffer queue, with play and volume
 * interfaces.
 *
 * Players are mixed into the console's audio output (audout, 48 kHz stereo
 * 16-bit) on one thread. When a player finishes a buffer the engine queued,
 * its buffer queue callback runs on that thread, as Android runs it on its
 * audio thread. If audout cannot start, the same thread paces the players
 * in silence so the engine's callbacks still come on time.
 */
#include <math.h>
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "osrsnx.h"
#include "shim.h"

typedef uint32_t SLuint32;
typedef int32_t SLint32;
typedef int16_t SLint16;
typedef uint32_t SLboolean;
typedef uint32_t SLresult;
typedef int16_t SLmillibel;
typedef uint32_t SLmillisecond;
typedef int16_t SLpermille;

#define SL_RESULT_SUCCESS              0
#define SL_RESULT_PRECONDITIONS_VIOLATED 1
#define SL_RESULT_PARAMETER_INVALID    2
#define SL_RESULT_MEMORY_FAILURE       3
#define SL_RESULT_BUFFER_INSUFFICIENT  7
#define SL_RESULT_CONTENT_UNSUPPORTED  9
#define SL_RESULT_FEATURE_UNSUPPORTED  12

#define SL_OBJECT_STATE_UNREALIZED 1
#define SL_OBJECT_STATE_REALIZED   2

#define SL_PLAYSTATE_STOPPED 1
#define SL_PLAYSTATE_PAUSED  2
#define SL_PLAYSTATE_PLAYING 3

#define SL_DATALOCATOR_BUFFERQUEUE 0x00000006
#define SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE 0x800007BD
#define SL_DATAFORMAT_PCM 0x00000002

typedef struct SLInterfaceID_ {
    SLuint32 time_low;
    uint16_t time_mid;
    uint16_t time_hi_and_version;
    uint16_t clock_seq;
    uint8_t node[6];
} SLInterfaceID_;
typedef const SLInterfaceID_* SLInterfaceID;

/* The interface IDs the engine names; it compares them by address. */
static const SLInterfaceID_ g_iid_engine = {0x8d97c260, 0xddd4, 0x11db, 0x958f, {0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b}};
static const SLInterfaceID_ g_iid_bufferqueue = {0x2bc99cc0, 0xddd4, 0x11db, 0x8d99, {0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b}};
static const SLInterfaceID_ g_iid_play = {0xef0bd9c0, 0xddd7, 0x11db, 0xbf49, {0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b}};
static const SLInterfaceID_ g_iid_volume = {0x6a9b81e0, 0xddd7, 0x11db, 0x8f80, {0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b}};
const SLInterfaceID b_SL_IID_ENGINE = &g_iid_engine;
const SLInterfaceID b_SL_IID_BUFFERQUEUE = &g_iid_bufferqueue;
const SLInterfaceID b_SL_IID_PLAY = &g_iid_play;
const SLInterfaceID b_SL_IID_VOLUME = &g_iid_volume;

static bool iid_is(SLInterfaceID a, SLInterfaceID b) {
    return a == b || (a && b && memcmp(a, b, sizeof(*a)) == 0);
}

typedef struct { void* pLocator; void* pFormat; } SLDataSource;
typedef struct { void* pLocator; void* pFormat; } SLDataSink;
typedef struct { SLuint32 locatorType; SLuint32 numBuffers; } SLDataLocator_BufferQueue;
typedef struct {
    SLuint32 formatType;
    SLuint32 numChannels;
    SLuint32 samplesPerSec;   // milliHertz
    SLuint32 bitsPerSample;
    SLuint32 containerSize;
    SLuint32 channelMask;
    SLuint32 endianness;
} SLDataFormat_PCM;
typedef struct { SLuint32 count; SLuint32 playIndex; } SLBufferQueueState;

/* ---- interface tables ---- */

typedef const struct SLObjectItf_* const* SLObjectItf;
typedef const struct SLEngineItf_* const* SLEngineItf;
typedef const struct SLPlayItf_* const* SLPlayItf;
typedef const struct SLBufferQueueItf_* const* SLBufferQueueItf;
typedef const struct SLVolumeItf_* const* SLVolumeItf;

typedef void (*slBufferQueueCallback)(SLBufferQueueItf caller, void* context);
typedef void (*slPlayCallback)(SLPlayItf caller, void* context, SLuint32 event);
typedef void (*slObjectCallback)(SLObjectItf caller, const void* context, SLuint32 event, SLresult result,
                                 SLuint32 param, void* interface);

struct SLObjectItf_ {
    SLresult (*Realize)(SLObjectItf self, SLboolean async);
    SLresult (*Resume)(SLObjectItf self, SLboolean async);
    SLresult (*GetState)(SLObjectItf self, SLuint32* state);
    SLresult (*GetInterface)(SLObjectItf self, SLInterfaceID iid, void* itf);
    SLresult (*RegisterCallback)(SLObjectItf self, slObjectCallback cb, void* context);
    void (*AbortAsyncOperation)(SLObjectItf self);
    void (*Destroy)(SLObjectItf self);
    SLresult (*SetPriority)(SLObjectItf self, SLint32 priority, SLboolean preemptable);
    SLresult (*GetPriority)(SLObjectItf self, SLint32* priority, SLboolean* preemptable);
    SLresult (*SetLossOfControlInterfaces)(SLObjectItf self, SLint16 n, SLInterfaceID* ids, SLboolean enabled);
};

struct SLEngineItf_ {
    SLresult (*CreateLEDDevice)(SLEngineItf, SLObjectItf*, SLuint32, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*CreateVibraDevice)(SLEngineItf, SLObjectItf*, SLuint32, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*CreateAudioPlayer)(SLEngineItf, SLObjectItf*, SLDataSource*, SLDataSink*, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*CreateAudioRecorder)(SLEngineItf, SLObjectItf*, SLDataSource*, SLDataSink*, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*CreateMidiPlayer)(SLEngineItf, SLObjectItf*, SLDataSource*, SLDataSource*, SLDataSink*, SLDataSink*, SLDataSink*, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*CreateListener)(SLEngineItf, SLObjectItf*, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*Create3DGroup)(SLEngineItf, SLObjectItf*, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*CreateOutputMix)(SLEngineItf, SLObjectItf*, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*CreateMetadataExtractor)(SLEngineItf, SLObjectItf*, SLDataSource*, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*CreateExtensionObject)(SLEngineItf, SLObjectItf*, void*, SLuint32, SLuint32, const SLInterfaceID*, const SLboolean*);
    SLresult (*QueryNumSupportedInterfaces)(SLEngineItf, SLuint32, SLuint32*);
    SLresult (*QuerySupportedInterfaces)(SLEngineItf, SLuint32, SLuint32, SLInterfaceID*);
    SLresult (*QueryNumSupportedExtensions)(SLEngineItf, SLuint32*);
    SLresult (*QuerySupportedExtension)(SLEngineItf, SLuint32, char*, SLint16*);
    SLresult (*IsExtensionSupported)(SLEngineItf, const char*, SLboolean*);
};

struct SLPlayItf_ {
    SLresult (*SetPlayState)(SLPlayItf, SLuint32);
    SLresult (*GetPlayState)(SLPlayItf, SLuint32*);
    SLresult (*GetDuration)(SLPlayItf, SLmillisecond*);
    SLresult (*GetPosition)(SLPlayItf, SLmillisecond*);
    SLresult (*RegisterCallback)(SLPlayItf, slPlayCallback, void*);
    SLresult (*SetCallbackEventsMask)(SLPlayItf, SLuint32);
    SLresult (*GetCallbackEventsMask)(SLPlayItf, SLuint32*);
    SLresult (*SetMarkerPosition)(SLPlayItf, SLmillisecond);
    SLresult (*ClearMarkerPosition)(SLPlayItf);
    SLresult (*GetMarkerPosition)(SLPlayItf, SLmillisecond*);
    SLresult (*SetPositionUpdatePeriod)(SLPlayItf, SLmillisecond);
    SLresult (*GetPositionUpdatePeriod)(SLPlayItf, SLmillisecond*);
};

struct SLBufferQueueItf_ {
    SLresult (*Enqueue)(SLBufferQueueItf, const void*, SLuint32);
    SLresult (*Clear)(SLBufferQueueItf);
    SLresult (*GetState)(SLBufferQueueItf, SLBufferQueueState*);
    SLresult (*RegisterCallback)(SLBufferQueueItf, slBufferQueueCallback, void*);
};

struct SLVolumeItf_ {
    SLresult (*SetVolumeLevel)(SLVolumeItf, SLmillibel);
    SLresult (*GetVolumeLevel)(SLVolumeItf, SLmillibel*);
    SLresult (*GetMaxVolumeLevel)(SLVolumeItf, SLmillibel*);
    SLresult (*SetMute)(SLVolumeItf, SLboolean);
    SLresult (*GetMute)(SLVolumeItf, SLboolean*);
    SLresult (*EnableStereoPosition)(SLVolumeItf, SLboolean);
    SLresult (*IsEnabledStereoPosition)(SLVolumeItf, SLboolean*);
    SLresult (*SetStereoPosition)(SLVolumeItf, SLpermille);
    SLresult (*GetStereoPosition)(SLVolumeItf, SLpermille*);
};

/* ---- objects ---- */

enum { OBJ_ENGINE = 1, OBJ_MIX, OBJ_PLAYER };

#define MAX_QUEUE 16
#define OUT_RATE 48000
#define OUT_FRAMES 1024           // frames per audout buffer (4096 bytes)
#define OUT_BUFFERS 4

typedef struct QueuedBuffer {
    const uint8_t* data;
    uint32_t size;
} QueuedBuffer;

/* Every object starts with its object interface pointer, so an SLObjectItf
 * (a pointer to that member) is a pointer to the object. Each other interface
 * is a member too; container_of finds the object. */
typedef struct SLObj {
    const struct SLObjectItf_* obj_itf;
    const struct SLEngineItf_* engine_itf;
    const struct SLPlayItf_* play_itf;
    const struct SLBufferQueueItf_* bq_itf;
    const struct SLVolumeItf_* vol_itf;
    int kind;
    SLuint32 state;

    /* players */
    SLuint32 play_state;
    unsigned channels;
    unsigned rate;
    unsigned bits;
    unsigned max_queue;
    QueuedBuffer queue[MAX_QUEUE];
    unsigned qhead, qcount;
    double pos;              // frame position in the head buffer (fractional, for resampling)
    uint64_t frames_played;  // output frames, for GetPosition
    unsigned callbacks_due;  // buffers finished whose callback has not run
    slBufferQueueCallback bq_cb;
    void* bq_ctx;
    SLmillibel volume_mb;
    bool muted;
    struct SLObj* next_player;
} SLObj;

#define OBJ_FROM(itf, member) ((SLObj*)((uint8_t*)(itf) - offsetof(SLObj, member)))

static Mutex g_audio_lock;
static SLObj* g_players;
static Thread g_audio_thread;
static bool g_audio_running;
static bool g_audout_ok;

/* ---- object interface ---- */

static SLresult obj_Realize(SLObjectItf self, SLboolean async) {
    (void)async;
    OBJ_FROM(self, obj_itf)->state = SL_OBJECT_STATE_REALIZED;
    return SL_RESULT_SUCCESS;
}
static SLresult obj_Resume(SLObjectItf self, SLboolean async) { (void)self; (void)async; return SL_RESULT_SUCCESS; }
static SLresult obj_GetState(SLObjectItf self, SLuint32* st) { *st = OBJ_FROM(self, obj_itf)->state; return SL_RESULT_SUCCESS; }

static SLresult obj_GetInterface(SLObjectItf self, SLInterfaceID iid, void* out) {
    SLObj* o = OBJ_FROM(self, obj_itf);
    if (o->kind == OBJ_ENGINE && iid_is(iid, b_SL_IID_ENGINE)) {
        *(void**)out = &o->engine_itf;
        return SL_RESULT_SUCCESS;
    }
    if (o->kind == OBJ_PLAYER) {
        if (iid_is(iid, b_SL_IID_PLAY)) { *(void**)out = &o->play_itf; return SL_RESULT_SUCCESS; }
        if (iid_is(iid, b_SL_IID_BUFFERQUEUE)) { *(void**)out = &o->bq_itf; return SL_RESULT_SUCCESS; }
        if (iid_is(iid, b_SL_IID_VOLUME)) { *(void**)out = &o->vol_itf; return SL_RESULT_SUCCESS; }
    }
    LOGW("OpenSL: object kind %d has no interface %08x", o->kind, iid ? iid->time_low : 0);
    return SL_RESULT_FEATURE_UNSUPPORTED;
}

static SLresult obj_RegisterCallback(SLObjectItf self, slObjectCallback cb, void* ctx) { (void)self; (void)cb; (void)ctx; return SL_RESULT_SUCCESS; }
static void obj_AbortAsyncOperation(SLObjectItf self) { (void)self; }

static void obj_Destroy(SLObjectItf self) {
    SLObj* o = OBJ_FROM(self, obj_itf);
    if (o->kind == OBJ_PLAYER) {
        mutexLock(&g_audio_lock);
        for (SLObj** p = &g_players; *p; p = &(*p)->next_player)
            if (*p == o) {
                *p = o->next_player;
                break;
            }
        mutexUnlock(&g_audio_lock);
    }
    free(o);
}

static SLresult obj_SetPriority(SLObjectItf self, SLint32 p, SLboolean pre) { (void)self; (void)p; (void)pre; return SL_RESULT_SUCCESS; }
static SLresult obj_GetPriority(SLObjectItf self, SLint32* p, SLboolean* pre) { (void)self; *p = 0; *pre = 0; return SL_RESULT_SUCCESS; }
static SLresult obj_SetLossOfControlInterfaces(SLObjectItf self, SLint16 n, SLInterfaceID* ids, SLboolean e) { (void)self; (void)n; (void)ids; (void)e; return SL_RESULT_SUCCESS; }

static const struct SLObjectItf_ g_object_vtbl = {
    obj_Realize, obj_Resume, obj_GetState, obj_GetInterface, obj_RegisterCallback,
    obj_AbortAsyncOperation, obj_Destroy, obj_SetPriority, obj_GetPriority, obj_SetLossOfControlInterfaces,
};

/* ---- play interface ---- */

static SLresult play_SetPlayState(SLPlayItf self, SLuint32 st) {
    SLObj* o = OBJ_FROM(self, play_itf);
    mutexLock(&g_audio_lock);
    o->play_state = st;
    if (st == SL_PLAYSTATE_STOPPED) {
        // Stopping returns every queued buffer, without callbacks, as Android does.
        o->qhead = o->qcount = 0;
        o->pos = 0;
        o->frames_played = 0;
    }
    mutexUnlock(&g_audio_lock);
    return SL_RESULT_SUCCESS;
}
static SLresult play_GetPlayState(SLPlayItf self, SLuint32* st) { *st = OBJ_FROM(self, play_itf)->play_state; return SL_RESULT_SUCCESS; }
static SLresult play_GetDuration(SLPlayItf self, SLmillisecond* d) { (void)self; *d = 0xFFFFFFFF; return SL_RESULT_SUCCESS; }
static SLresult play_GetPosition(SLPlayItf self, SLmillisecond* p) {
    SLObj* o = OBJ_FROM(self, play_itf);
    *p = (SLmillisecond)(o->frames_played * 1000 / OUT_RATE);
    return SL_RESULT_SUCCESS;
}
static SLresult play_RegisterCallback(SLPlayItf self, slPlayCallback cb, void* ctx) {
    (void)self; (void)ctx;
    if (cb)
        LOGW("OpenSL: play callbacks are not delivered");
    return SL_RESULT_SUCCESS;
}
static SLresult play_SetCallbackEventsMask(SLPlayItf self, SLuint32 m) { (void)self; (void)m; return SL_RESULT_SUCCESS; }
static SLresult play_GetCallbackEventsMask(SLPlayItf self, SLuint32* m) { (void)self; *m = 0; return SL_RESULT_SUCCESS; }
static SLresult play_SetMarkerPosition(SLPlayItf self, SLmillisecond m) { (void)self; (void)m; return SL_RESULT_SUCCESS; }
static SLresult play_ClearMarkerPosition(SLPlayItf self) { (void)self; return SL_RESULT_SUCCESS; }
static SLresult play_GetMarkerPosition(SLPlayItf self, SLmillisecond* m) { (void)self; *m = 0; return SL_RESULT_SUCCESS; }
static SLresult play_SetPositionUpdatePeriod(SLPlayItf self, SLmillisecond m) { (void)self; (void)m; return SL_RESULT_SUCCESS; }
static SLresult play_GetPositionUpdatePeriod(SLPlayItf self, SLmillisecond* m) { (void)self; *m = 1000; return SL_RESULT_SUCCESS; }

static const struct SLPlayItf_ g_play_vtbl = {
    play_SetPlayState, play_GetPlayState, play_GetDuration, play_GetPosition, play_RegisterCallback,
    play_SetCallbackEventsMask, play_GetCallbackEventsMask, play_SetMarkerPosition, play_ClearMarkerPosition,
    play_GetMarkerPosition, play_SetPositionUpdatePeriod, play_GetPositionUpdatePeriod,
};

/* ---- buffer queue interface ---- */

static SLresult bq_Enqueue(SLBufferQueueItf self, const void* buf, SLuint32 size) {
    SLObj* o = OBJ_FROM(self, bq_itf);
    if (!buf || !size)
        return SL_RESULT_PARAMETER_INVALID;
    mutexLock(&g_audio_lock);
    if (o->qcount >= o->max_queue) {
        mutexUnlock(&g_audio_lock);
        return SL_RESULT_BUFFER_INSUFFICIENT;
    }
    o->queue[(o->qhead + o->qcount) % MAX_QUEUE] = (QueuedBuffer){buf, size};
    o->qcount++;
    mutexUnlock(&g_audio_lock);
    return SL_RESULT_SUCCESS;
}

static SLresult bq_Clear(SLBufferQueueItf self) {
    SLObj* o = OBJ_FROM(self, bq_itf);
    mutexLock(&g_audio_lock);
    o->qhead = o->qcount = 0;
    o->pos = 0;
    mutexUnlock(&g_audio_lock);
    return SL_RESULT_SUCCESS;
}

static SLresult bq_GetState(SLBufferQueueItf self, SLBufferQueueState* st) {
    SLObj* o = OBJ_FROM(self, bq_itf);
    mutexLock(&g_audio_lock);
    st->count = o->qcount;
    st->playIndex = o->qhead;
    mutexUnlock(&g_audio_lock);
    return SL_RESULT_SUCCESS;
}

static SLresult bq_RegisterCallback(SLBufferQueueItf self, slBufferQueueCallback cb, void* ctx) {
    SLObj* o = OBJ_FROM(self, bq_itf);
    mutexLock(&g_audio_lock);
    o->bq_cb = cb;
    o->bq_ctx = ctx;
    mutexUnlock(&g_audio_lock);
    return SL_RESULT_SUCCESS;
}

static const struct SLBufferQueueItf_ g_bq_vtbl = {bq_Enqueue, bq_Clear, bq_GetState, bq_RegisterCallback};

/* ---- volume interface ---- */

static SLresult vol_SetVolumeLevel(SLVolumeItf self, SLmillibel l) { OBJ_FROM(self, vol_itf)->volume_mb = l; return SL_RESULT_SUCCESS; }
static SLresult vol_GetVolumeLevel(SLVolumeItf self, SLmillibel* l) { *l = OBJ_FROM(self, vol_itf)->volume_mb; return SL_RESULT_SUCCESS; }
static SLresult vol_GetMaxVolumeLevel(SLVolumeItf self, SLmillibel* l) { (void)self; *l = 0; return SL_RESULT_SUCCESS; }
static SLresult vol_SetMute(SLVolumeItf self, SLboolean m) { OBJ_FROM(self, vol_itf)->muted = m; return SL_RESULT_SUCCESS; }
static SLresult vol_GetMute(SLVolumeItf self, SLboolean* m) { *m = OBJ_FROM(self, vol_itf)->muted; return SL_RESULT_SUCCESS; }
static SLresult vol_EnableStereoPosition(SLVolumeItf self, SLboolean e) { (void)self; (void)e; return SL_RESULT_SUCCESS; }
static SLresult vol_IsEnabledStereoPosition(SLVolumeItf self, SLboolean* e) { (void)self; *e = 0; return SL_RESULT_SUCCESS; }
static SLresult vol_SetStereoPosition(SLVolumeItf self, SLpermille p) { (void)self; (void)p; return SL_RESULT_SUCCESS; }
static SLresult vol_GetStereoPosition(SLVolumeItf self, SLpermille* p) { (void)self; *p = 0; return SL_RESULT_SUCCESS; }

static const struct SLVolumeItf_ g_vol_vtbl = {
    vol_SetVolumeLevel, vol_GetVolumeLevel, vol_GetMaxVolumeLevel, vol_SetMute, vol_GetMute,
    vol_EnableStereoPosition, vol_IsEnabledStereoPosition, vol_SetStereoPosition, vol_GetStereoPosition,
};

/* ---- engine interface ---- */

static SLObj* obj_new(int kind) {
    SLObj* o = calloc(1, sizeof(*o));
    if (!o)
        return NULL;
    o->obj_itf = &g_object_vtbl;
    o->kind = kind;
    o->state = SL_OBJECT_STATE_UNREALIZED;
    return o;
}

static SLresult eng_unsupported(void) { return SL_RESULT_FEATURE_UNSUPPORTED; }

static SLresult eng_CreateLEDDevice(SLEngineItf s, SLObjectItf* o, SLuint32 d, SLuint32 n, const SLInterfaceID* i, const SLboolean* r) { (void)s; (void)o; (void)d; (void)n; (void)i; (void)r; return eng_unsupported(); }
static SLresult eng_CreateVibraDevice(SLEngineItf s, SLObjectItf* o, SLuint32 d, SLuint32 n, const SLInterfaceID* i, const SLboolean* r) { (void)s; (void)o; (void)d; (void)n; (void)i; (void)r; return eng_unsupported(); }

static void audio_start(void);

static SLresult eng_CreateAudioPlayer(SLEngineItf self, SLObjectItf* out, SLDataSource* src, SLDataSink* sink,
                                      SLuint32 n, const SLInterfaceID* ids, const SLboolean* req) {
    (void)self; (void)sink; (void)n; (void)ids; (void)req;
    if (!src || !src->pLocator || !src->pFormat)
        return SL_RESULT_PARAMETER_INVALID;
    const SLDataLocator_BufferQueue* loc = src->pLocator;
    const SLDataFormat_PCM* fmt = src->pFormat;
    if ((loc->locatorType != SL_DATALOCATOR_BUFFERQUEUE && loc->locatorType != SL_DATALOCATOR_ANDROIDSIMPLEBUFFERQUEUE) ||
        fmt->formatType != SL_DATAFORMAT_PCM) {
        LOGE("OpenSL: audio player with locator 0x%x, format %u is not supported", loc->locatorType, fmt->formatType);
        return SL_RESULT_CONTENT_UNSUPPORTED;
    }
    if ((fmt->bitsPerSample != 16 && fmt->bitsPerSample != 8) || fmt->numChannels < 1 || fmt->numChannels > 2) {
        LOGE("OpenSL: %u-bit %u-channel PCM is not supported", fmt->bitsPerSample, fmt->numChannels);
        return SL_RESULT_CONTENT_UNSUPPORTED;
    }
    SLObj* o = obj_new(OBJ_PLAYER);
    if (!o)
        return SL_RESULT_MEMORY_FAILURE;
    o->play_itf = &g_play_vtbl;
    o->bq_itf = &g_bq_vtbl;
    o->vol_itf = &g_vol_vtbl;
    o->play_state = SL_PLAYSTATE_STOPPED;
    o->channels = fmt->numChannels;
    o->rate = fmt->samplesPerSec / 1000;
    o->bits = fmt->bitsPerSample;
    o->max_queue = loc->numBuffers ? (loc->numBuffers < MAX_QUEUE ? loc->numBuffers : MAX_QUEUE) : 2;
    LOGI("OpenSL: audio player %u Hz, %u channels, %u-bit, %u buffers", o->rate, o->channels, o->bits, o->max_queue);
    mutexLock(&g_audio_lock);
    o->next_player = g_players;
    g_players = o;
    mutexUnlock(&g_audio_lock);
    audio_start();
    *out = (SLObjectItf)&o->obj_itf;
    return SL_RESULT_SUCCESS;
}

static SLresult eng_CreateAudioRecorder(SLEngineItf s, SLObjectItf* o, SLDataSource* a, SLDataSink* b, SLuint32 n, const SLInterfaceID* i, const SLboolean* r) { (void)s; (void)o; (void)a; (void)b; (void)n; (void)i; (void)r; return eng_unsupported(); }
static SLresult eng_CreateMidiPlayer(SLEngineItf s, SLObjectItf* o, SLDataSource* a, SLDataSource* b, SLDataSink* c, SLDataSink* d, SLDataSink* e, SLuint32 n, const SLInterfaceID* i, const SLboolean* r) { (void)s; (void)o; (void)a; (void)b; (void)c; (void)d; (void)e; (void)n; (void)i; (void)r; return eng_unsupported(); }
static SLresult eng_CreateListener(SLEngineItf s, SLObjectItf* o, SLuint32 n, const SLInterfaceID* i, const SLboolean* r) { (void)s; (void)o; (void)n; (void)i; (void)r; return eng_unsupported(); }
static SLresult eng_Create3DGroup(SLEngineItf s, SLObjectItf* o, SLuint32 n, const SLInterfaceID* i, const SLboolean* r) { (void)s; (void)o; (void)n; (void)i; (void)r; return eng_unsupported(); }

static SLresult eng_CreateOutputMix(SLEngineItf self, SLObjectItf* out, SLuint32 n, const SLInterfaceID* ids, const SLboolean* req) {
    (void)self; (void)n; (void)ids; (void)req;
    SLObj* o = obj_new(OBJ_MIX);
    if (!o)
        return SL_RESULT_MEMORY_FAILURE;
    *out = (SLObjectItf)&o->obj_itf;
    return SL_RESULT_SUCCESS;
}

static SLresult eng_CreateMetadataExtractor(SLEngineItf s, SLObjectItf* o, SLDataSource* a, SLuint32 n, const SLInterfaceID* i, const SLboolean* r) { (void)s; (void)o; (void)a; (void)n; (void)i; (void)r; return eng_unsupported(); }
static SLresult eng_CreateExtensionObject(SLEngineItf s, SLObjectItf* o, void* p, SLuint32 id, SLuint32 n, const SLInterfaceID* i, const SLboolean* r) { (void)s; (void)o; (void)p; (void)id; (void)n; (void)i; (void)r; return eng_unsupported(); }
static SLresult eng_QueryNumSupportedInterfaces(SLEngineItf s, SLuint32 id, SLuint32* n) { (void)s; (void)id; *n = 0; return SL_RESULT_SUCCESS; }
static SLresult eng_QuerySupportedInterfaces(SLEngineItf s, SLuint32 id, SLuint32 idx, SLInterfaceID* out) { (void)s; (void)id; (void)idx; (void)out; return SL_RESULT_PARAMETER_INVALID; }
static SLresult eng_QueryNumSupportedExtensions(SLEngineItf s, SLuint32* n) { (void)s; *n = 0; return SL_RESULT_SUCCESS; }
static SLresult eng_QuerySupportedExtension(SLEngineItf s, SLuint32 i, char* name, SLint16* len) { (void)s; (void)i; (void)name; (void)len; return SL_RESULT_PARAMETER_INVALID; }
static SLresult eng_IsExtensionSupported(SLEngineItf s, const char* name, SLboolean* sup) { (void)s; (void)name; *sup = 0; return SL_RESULT_SUCCESS; }

static const struct SLEngineItf_ g_engine_vtbl = {
    eng_CreateLEDDevice, eng_CreateVibraDevice, eng_CreateAudioPlayer, eng_CreateAudioRecorder,
    eng_CreateMidiPlayer, eng_CreateListener, eng_Create3DGroup, eng_CreateOutputMix,
    eng_CreateMetadataExtractor, eng_CreateExtensionObject, eng_QueryNumSupportedInterfaces,
    eng_QuerySupportedInterfaces, eng_QueryNumSupportedExtensions, eng_QuerySupportedExtension,
    eng_IsExtensionSupported,
};

SLresult b_slCreateEngine(SLObjectItf* out, SLuint32 nopts, const void* opts, SLuint32 n, const SLInterfaceID* ids,
                          const SLboolean* req) {
    (void)nopts; (void)opts; (void)n; (void)ids; (void)req;
    SLObj* o = obj_new(OBJ_ENGINE);
    if (!o)
        return SL_RESULT_MEMORY_FAILURE;
    o->engine_itf = &g_engine_vtbl;
    *out = (SLObjectItf)&o->obj_itf;
    LOGI("OpenSL: engine created");
    return SL_RESULT_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* The mixer                                                           */
/* ------------------------------------------------------------------ */

static alignas(0x1000) int16_t g_out_mem[OUT_BUFFERS][OUT_FRAMES * 2];
static AudioOutBuffer g_out_buf[OUT_BUFFERS];

static inline float sample_at(const SLObj* o, const QueuedBuffer* b, uint32_t frame, unsigned ch) {
    const unsigned c = o->channels == 1 ? 0 : ch;
    if (o->bits == 16) {
        const int16_t* s = (const int16_t*)b->data;
        return s[frame * o->channels + c] / 32768.0f;
    }
    const uint8_t* s = b->data;
    return ((int)s[frame * o->channels + c] - 128) / 128.0f;
}

/// Mixes every playing player into out (stereo frames, as floats). Under the lock.
static void mix_locked(float* out, unsigned frames) {
    memset(out, 0, frames * 2 * sizeof(float));
    for (SLObj* o = g_players; o; o = o->next_player) {
        if (o->play_state != SL_PLAYSTATE_PLAYING)
            continue;
        const float gain = o->muted ? 0.0f : powf(10.0f, o->volume_mb / 2000.0f);
        const double step = (double)o->rate / OUT_RATE;
        const unsigned bytes_per_frame = o->channels * o->bits / 8;
        for (unsigned f = 0; f < frames && o->qcount; f++) {
            const QueuedBuffer* b = &o->queue[o->qhead];
            const uint32_t nframes = b->size / bytes_per_frame;
            uint32_t i = (uint32_t)o->pos;
            if (i >= nframes) {
                // This buffer is done: the next one continues at the remainder.
                o->pos -= nframes;
                o->qhead = (o->qhead + 1) % MAX_QUEUE;
                o->qcount--;
                o->callbacks_due++;
                f--;
                continue;
            }
            const float t = (float)(o->pos - i);
            for (unsigned ch = 0; ch < 2; ch++) {
                const float a = sample_at(o, b, i, ch);
                const float c = i + 1 < nframes ? sample_at(o, b, i + 1, ch) : a;
                out[f * 2 + ch] += (a + (c - a) * t) * gain;
            }
            o->pos += step;
            o->frames_played++;
        }
        // A buffer exactly used up at the end of this period finishes now.
        if (o->qcount) {
            const QueuedBuffer* b = &o->queue[o->qhead];
            if ((uint32_t)o->pos >= b->size / bytes_per_frame) {
                o->pos -= b->size / bytes_per_frame;
                o->qhead = (o->qhead + 1) % MAX_QUEUE;
                o->qcount--;
                o->callbacks_due++;
            }
        }
    }
}

/// Runs the buffer queue callbacks that are due, with the lock released.
static void run_callbacks(void) {
    for (;;) {
        SLObj* due = NULL;
        slBufferQueueCallback cb = NULL;
        void* ctx = NULL;
        mutexLock(&g_audio_lock);
        for (SLObj* o = g_players; o; o = o->next_player) {
            if (o->callbacks_due) {
                o->callbacks_due--;
                due = o;
                cb = o->bq_cb;
                ctx = o->bq_ctx;
                break;
            }
        }
        mutexUnlock(&g_audio_lock);
        if (!due)
            return;
        if (cb)
            cb((SLBufferQueueItf)&due->bq_itf, ctx);
    }
}

static void fill(int16_t* dst) {
    static float mixbuf[OUT_FRAMES * 2];
    mutexLock(&g_audio_lock);
    mix_locked(mixbuf, OUT_FRAMES);
    mutexUnlock(&g_audio_lock);
    for (unsigned i = 0; i < OUT_FRAMES * 2; i++) {
        float v = mixbuf[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        dst[i] = (int16_t)(v * 32767.0f);
    }
    run_callbacks();
}

static void audio_thread(void* arg) {
    (void)arg;
    if (g_audout_ok) {
        for (int i = 0; i < OUT_BUFFERS; i++) {
            fill(g_out_mem[i]);
            g_out_buf[i].next = NULL;
            g_out_buf[i].buffer = g_out_mem[i];
            g_out_buf[i].buffer_size = sizeof(g_out_mem[i]);
            g_out_buf[i].data_size = sizeof(g_out_mem[i]);
            g_out_buf[i].data_offset = 0;
            audoutAppendAudioOutBuffer(&g_out_buf[i]);
        }
        while (g_audio_running) {
            AudioOutBuffer* released = NULL;
            u32 count = 0;
            if (R_FAILED(audoutWaitPlayFinish(&released, &count, 100000000ULL)) || !released)
                continue;
            fill(released->buffer);
            audoutAppendAudioOutBuffer(released);
        }
    } else {
        static int16_t scratch[OUT_FRAMES * 2];
        const uint64_t period_ns = (uint64_t)OUT_FRAMES * 1000000000ULL / OUT_RATE;
        uint64_t next = now_ns();
        while (g_audio_running) {
            fill(scratch);
            next += period_ns;
            const uint64_t now = now_ns();
            if (next > now)
                svcSleepThread((s64)(next - now));
            else
                next = now;
        }
    }
}

static void audio_start(void) {
    if (g_audio_running)
        return;
    Result rc = audoutInitialize();
    if (R_SUCCEEDED(rc))
        rc = audoutStartAudioOut();
    if (R_SUCCEEDED(rc)) {
        g_audout_ok = true;
        LOGI("audout: %u Hz, %u channels, format %d", audoutGetSampleRate(), audoutGetChannelCount(),
             (int)audoutGetPcmFormat());
        if (audoutGetSampleRate() != OUT_RATE || audoutGetChannelCount() != 2)
            LOGW("audout: not 48 kHz stereo; the sound will be wrong");
    } else {
        LOGE("audout: cannot start (0x%x); audio is silent", rc);
    }
    g_audio_running = true;
    rc = threadCreate(&g_audio_thread, audio_thread, NULL, NULL, 0x8000, 0x2B, -2);
    if (R_SUCCEEDED(rc))
        rc = threadStart(&g_audio_thread);
    if (R_FAILED(rc))
        LOGE("audio thread: cannot start (0x%x)", rc);
}

void opensl_init(void) {
    mutexInit(&g_audio_lock);
}

void opensl_exit(void) {
    if (!g_audio_running)
        return;
    g_audio_running = false;
    threadWaitForExit(&g_audio_thread);
    threadClose(&g_audio_thread);
    if (g_audout_ok) {
        audoutStopAudioOut();
        audoutExit();
    }
}
