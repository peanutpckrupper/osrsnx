/* osrsnx host harness: the subset of libnx/libounce that osrsnx uses, on
 * aarch64 Linux (glibc), so the engine can run under qemu-aarch64 + gdb.
 * Kernel objects become futexes and pthreads; the RO JIT image mapping
 * becomes mmap/mprotect; services are stubs. */
#pragma once
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef u32 Result;
typedef u32 Handle;
typedef void (*ThreadFunc)(void*);

#define BIT(n) (1U << (n))
#define NX_INLINE static inline
#define R_SUCCEEDED(r) ((r) == 0)
#define R_FAILED(r) ((r) != 0)
#define MAKERESULT(module, desc) ((((module)&0x1FF)) | ((desc) << 9))
#define KERNELRESULT(desc) MAKERESULT(1, KernelError_##desc)
enum { KernelError_TimedOut = 117 };
enum { Module_Libnx = 345 };
enum { LibnxError_BadInput = 11, LibnxError_NotFound = 9, LibnxError_LibAppletBadExit = 90 };
#define CUR_PROCESS_HANDLE 0xFFFF8001
#define INVALID_HANDLE 0

/* ---- synchronization: 4-byte objects, as libnx's, built on futexes ---- */
typedef u32 Mutex;
typedef u32 CondVar;
void mutexInit(Mutex* m);
void mutexLock(Mutex* m);
bool mutexTryLock(Mutex* m);
void mutexUnlock(Mutex* m);
bool mutexIsLockedByCurrentThread(const Mutex* m);
void condvarInit(CondVar* c);
Result condvarWait(CondVar* c, Mutex* m);
Result condvarWaitTimeout(CondVar* c, Mutex* m, u64 timeout_ns);
Result condvarWakeOne(CondVar* c);
Result condvarWakeAll(CondVar* c);

/* ---- threads ---- */
typedef struct {
    Handle handle;
    pthread_t pt;
    ThreadFunc entry;
    void* arg;
    size_t stack_sz;
    volatile int started;
} Thread;
Result threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem, size_t stack_sz, int prio, int cpuid);
Result threadStart(Thread* t);
Result threadWaitForExit(Thread* t);
Result threadClose(Thread* t);
Handle threadGetCurHandle(void);

/* ---- svc ---- */
typedef enum {
    InfoType_CoreMask = 0,
    InfoType_TotalMemorySize = 6,
    InfoType_UsedMemorySize = 7,
    InfoType_RandomEntropy = 11,
} InfoType;
typedef enum { Perm_None = 0, Perm_R = 1, Perm_W = 2, Perm_X = 4, Perm_Rw = 3, Perm_Rx = 5 } Permission;
typedef enum { MemType_Unmapped = 0, MemType_Normal = 1 } MemoryType;
typedef struct {
    u64 addr;
    u64 size;
    u32 type;
    u32 attr;
    u32 perm;
    u32 ipc_refcount;
    u32 device_refcount;
    u32 padding;
} MemoryInfo;
typedef union {
    u64 x;
    u32 w;
} CpuRegister;
typedef union {
    u64 d[2];
} FpuRegister;
typedef struct {
    CpuRegister cpu_gprs[29];
    u64 fp, lr, sp;
    CpuRegister pc;
    u32 psr;
    FpuRegister fpu_gprs[32];
    u32 fpcr, fpsr;
    u64 tpidr;
} ThreadContext;
typedef enum { ThreadActivity_Runnable = 0, ThreadActivity_Paused = 1 } ThreadActivity;
typedef enum {
    ThreadExceptionDesc_InstructionAbort = 0x100,
    ThreadExceptionDesc_MisalignedPC = 0x102,
    ThreadExceptionDesc_MisalignedSP = 0x103,
    ThreadExceptionDesc_SError = 0x106,
    ThreadExceptionDesc_BadSVC = 0x301,
    ThreadExceptionDesc_Trap = 0x104,
    ThreadExceptionDesc_Other = 0x101,
} ThreadExceptionDesc;
typedef struct {
    u32 error_desc;
    u32 pad[3];
    CpuRegister cpu_gprs[29];
    CpuRegister fp, lr, sp, pc;
    u64 padding;
    FpuRegister fpu_gprs[32];
    u32 pstate, afsr0, afsr1, esr;
    CpuRegister far;
} ThreadExceptionDump;

Result svcGetInfo(u64* out, u32 type, Handle h, u64 sub);
Result svcQueryMemory(MemoryInfo* mi, u32* pageinfo, u64 addr);
void svcSleepThread(s64 ns);
void __attribute__((noreturn)) svcExitProcess(void);
Result svcGetProcessId(u64* pid, Handle h);
Result svcSetThreadActivity(Handle h, ThreadActivity a);
Result svcGetThreadContext3(ThreadContext* ctx, Handle h);

/* ---- arm ---- */
u64 armGetSystemTick(void);
static inline u64 armTicksToNs(u64 t) { return t; }   // ticks are ns here
void armDCacheFlush(void* addr, size_t size);
void armICacheInvalidate(void* addr, size_t size);

/* ---- virtual memory and the RO JIT image ---- */
void virtmemLock(void);
void virtmemUnlock(void);
void* virtmemFindCodeMemory(size_t size, size_t guard);

/* ---- env, heap, applet ---- */
bool envIsSyscallHinted(unsigned svc);
u64 heapGetTotalSize(void);
u64 heapGetFreeSize(void);
typedef enum { AppletType_Application = 0, AppletType_SystemApplication = 1, AppletType_LibraryApplet = 2 } AppletType;
AppletType appletGetAppletType(void);
bool appletMainLoop(void);
Result appletSetIdleTimeDetectionExtension(int ext);
extern struct in_addr __nxlink_host;
#define NXLINK_CLIENT_PORT 28771

/* ---- input ---- */
typedef struct {
    u64 buttons_cur, buttons_old;
} PadState;
enum { HidNpadButton_Plus = BIT(10), HidNpadButton_Minus = BIT(11) };
enum { HidNpadStyleSet_NpadStandard = 0x1f };
void padConfigureInput(u32 max_players, u32 style_set);
void padInitializeDefault(PadState* pad);
void padUpdate(PadState* pad);
u64 padGetButtonsDown(const PadState* pad);
u64 padGetButtons(const PadState* pad);

/* ---- console (the failure screen) ---- */
void* consoleInit(void* c);
void consoleUpdate(void* c);
void consoleExit(void* c);

/* ---- sockets, psm, set, time ---- */
Result socketInitializeDefault(void);
typedef enum { PsmChargerType_Unconnected = 0, PsmChargerType_EnoughPower = 1 } PsmChargerType;
Result psmInitialize(void);
Result psmGetBatteryChargePercentage(u32* out);
Result psmGetChargerType(PsmChargerType* out);
typedef s32 SetLanguage;
Result setInitialize(void);
void setExit(void);
Result setGetSystemLanguage(u64* code);
Result setMakeLanguage(u64 code, SetLanguage* out);
typedef struct {
    u16 year;
    u8 month, day, hour, minute, second, pad;
} TimeCalendarTime;
typedef struct {
    u32 wday, yday;
    char timezoneName[8];
    u32 DST;
    s32 offset;
} TimeCalendarAdditionalInfo;
Result timeToCalendarTimeWithMyRule(u64 timestamp, TimeCalendarTime* cal, TimeCalendarAdditionalInfo* info);

/* ---- audio out (fails: opensl then paces itself without a device) ---- */
typedef enum { PcmFormat_Int16 = 2 } PcmFormat;
typedef struct AudioOutBuffer {
    struct AudioOutBuffer* next;
    void* buffer;
    u64 buffer_size, data_size, data_offset;
} AudioOutBuffer;
Result audoutInitialize(void);
void audoutExit(void);
Result audoutStartAudioOut(void);
Result audoutStopAudioOut(void);
u32 audoutGetSampleRate(void);
u32 audoutGetChannelCount(void);
PcmFormat audoutGetPcmFormat(void);
Result audoutAppendAudioOutBuffer(AudioOutBuffer* b);
Result audoutWaitPlayFinish(AudioOutBuffer** released, u32* count, u64 timeout);

/* ---- the window ---- */
typedef struct NWindow {
    u32 magic;
} NWindow;
NWindow* nwindowGetDefault(void);
Result nwindowGetDimensions(NWindow* nw, u32* w, u32* h);

/* ---- file system (flight.txt) ---- */
typedef struct {
    int dummy;
} FsFileSystem;
typedef struct {
    int fd;
} FsFile;
enum { FsOpenMode_Read = 1, FsOpenMode_Write = 2, FsOpenMode_Append = 4 };
enum { FsWriteOption_None = 0, FsWriteOption_Flush = 1 };
FsFileSystem* fsdevGetDeviceFileSystem(const char* name);
Result fsFsDeleteFile(FsFileSystem* fs, const char* path);
Result fsFsCreateFile(FsFileSystem* fs, const char* path, s64 size, u32 option);
Result fsFsOpenFile(FsFileSystem* fs, const char* path, u32 mode, FsFile* out);
Result fsFileWrite(FsFile* f, s64 off, const void* buf, u64 size, u32 option);

/* ---- recursive mutex, rwlock, yield ---- */
typedef struct {
    Mutex lock;
    u32 thread_tag;
    u32 counter;
} RMutex;
void rmutexInit(RMutex* m);
void rmutexLock(RMutex* m);
bool rmutexTryLock(RMutex* m);
void rmutexUnlock(RMutex* m);
typedef struct {
    Mutex m;
    CondVar c;
    u32 readers;
    u32 writer;        // owner tid
    u32 write_count;   // recursion depth of the writer
} RwLock;
void rwlockInit(RwLock* r);
void rwlockReadLock(RwLock* r);
void rwlockReadUnlock(RwLock* r);
void rwlockWriteLock(RwLock* r);
void rwlockWriteUnlock(RwLock* r);
bool rwlockIsWriteLockHeldByCurrentThread(RwLock* r);
enum { YieldType_WithoutCoreMigration = 0, YieldType_WithCoreMigration = -1, YieldType_ToAnyThread = -2 };
typedef enum {
    AppletIdleTimeDetectionExtension_None = 0,
    AppletIdleTimeDetectionExtension_Extended = 1,
    AppletIdleTimeDetectionExtension_ExtendedUnsafe = 2,
} AppletIdleTimeDetectionExtension;
void randomGet(void* buf, size_t len);
u64 randomGet64(void);
void __attribute__((noreturn)) svcBreak(u32 reason, uintptr_t address, uintptr_t size);
void __attribute__((noreturn)) diagAbortWithResult(Result res);
typedef struct HidTouchState {
    u64 delta_time;
    u32 attributes, finger_id, x, y, diameter_x, diameter_y, rotation_angle, reserved;
} HidTouchState;
typedef struct HidTouchScreenState {
    u64 sampling_number;
    s32 count;
    u32 reserved;
    HidTouchState touches[16];
} HidTouchScreenState;
void hidInitializeTouchScreen(void);
size_t hidGetTouchScreenStates(HidTouchScreenState* states, size_t count);

/* ---- ssl and the web applet: absent on the host (the sign-in fails cleanly) ---- */
typedef struct { u32 s; } SslContext;
typedef struct { u32 s; } SslConnection;
enum { SslVersion_Auto = 1, SslVerifyOption_PeerCa = 1, SslVerifyOption_HostName = 2 };
Result sslInitialize(u32 n); Result sslCreateContext(SslContext* c, u32 v);
Result sslContextCreateConnection(SslContext* c, SslConnection* k);
int socketSslConnectionSetSocketDescriptor(SslConnection* c, int fd);
Result sslConnectionSetHostName(SslConnection* c, const char* s, u32 n);
Result sslConnectionSetVerifyOption(SslConnection* c, u32 v);
Result sslConnectionDoHandshake(SslConnection* c, u32* a, u32* b, void* d, u32 n);
Result sslConnectionWrite(SslConnection* c, const void* b, u32 n, u32* o);
Result sslConnectionRead(SslConnection* c, void* b, u32 n, u32* o);
Result sslConnectionClose(SslConnection* c);
typedef struct { u8 d[0x8000]; } WebCommonConfig;
typedef struct { u8 d[0x1010]; } WebCommonReply;
typedef int WebExitReason;
Result webPageCreate(WebCommonConfig*, const char*); Result webConfigSetCallbackUrl(WebCommonConfig*, const char*);
Result webConfigSetDisplayUrlKind(WebCommonConfig*, bool); Result webConfigSetTouchEnabledOnContents(WebCommonConfig*, bool);
Result webConfigShow(WebCommonConfig*, WebCommonReply*); Result webReplyGetExitReason(WebCommonReply*, WebExitReason*);
Result webReplyGetLastUrl(WebCommonReply*, char*, size_t, size_t*);
void sha256CalculateHash(void* dst, const void* src, size_t n);

/* ---- software keyboard (host: answers from OSRSNX_HOST_KBD, else cancels) ---- */
typedef enum { SwkbdType_Normal = 0, SwkbdType_NumPad = 1 } SwkbdType;
typedef struct { int type; char initial[512]; } SwkbdConfig;
Result swkbdCreate(SwkbdConfig* c, s32 max_dictwords);
void swkbdClose(SwkbdConfig* c);
void swkbdConfigMakePresetDefault(SwkbdConfig* c);
void swkbdConfigMakePresetPassword(SwkbdConfig* c);
void swkbdConfigSetInitialText(SwkbdConfig* c, const char* str);
static inline void swkbdConfigSetType(SwkbdConfig* c, SwkbdType t) { c->type = t; }
static inline void swkbdConfigSetReturnButtonFlag(SwkbdConfig* c, u16 f) { (void)c; (void)f; }
static inline void swkbdConfigSetStringLenMax(SwkbdConfig* c, u32 n) { (void)c; (void)n; }
static inline void swkbdConfigSetInitialCursorPos(SwkbdConfig* c, u32 p) { (void)c; (void)p; }
Result swkbdShow(SwkbdConfig* c, char* out, size_t size);
