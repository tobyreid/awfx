// LightFX.dll replacement for the Alienware AW3418DW monitor.
//
// Implements Dell's LightFX 2.0 game API (LFX2.h) and drives the monitor's lighting
// controller directly, with no Alienware Command Center involved. Put the DLL next to a
// game's executable; the game then loads this copy instead of the one in System32.
//
// Transport and commands are the same as awfx (see ..\cli\Program.cs): HID reports to the
// monitor hub's USB-to-I2C bridge (VID 0424, PID 274A), lighting controller at I2C 0x48.
//
// Set the environment variable AWFX_LOG to a file path to get a call log.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cfgmgr32.h>

#define LFX_SUCCESS        0
#define LFX_FAILURE        1
#define LFX_ERROR_NOINIT   2
#define LFX_ERROR_NODEVS   3
#define LFX_ERROR_NOLIGHTS 4
#define LFX_ERROR_BUFFSIZE 5

#define LFX_DEVTYPE_DISPLAY 0x04
#define LFX_ACTION_MORPH 1
#define LFX_ACTION_PULSE 2
#define LFX_ACTION_COLOR 3

typedef struct { unsigned char red, green, blue, brightness; } LFX_COLOR;
typedef struct { unsigned char x, y, z; } LFX_POSITION;

// ---- lights ------------------------------------------------------------------------

#define NUM_LIGHTS 4

typedef struct {
    const char* name;
    unsigned int location;   // LFX location mask bits this light answers to
    LFX_POSITION position;   // rough position in cm from the lower-left-rear corner
} LightInfo;

// Index = bit number in the controller's zone mask.
static const LightInfo g_lights[NUM_LIGHTS] = {
    { "Rear logo",       0x02400000 /* rear middle+upper centre */, { 40, 25, 0 } },
    { "Stand",           0x00080400 /* rear+middle lower centre */, { 40, 5, 5 } },
    { "Front downlight", 0x00000007 /* front lower left/centre/right */, { 40, 0, 10 } },
    { "Power button",    0x00000004 /* front lower right */, { 78, 0, 10 } },
};

typedef struct {
    BYTE action;      // LFX_ACTION_*
    BYTE c1[3];       // RGB, already scaled by brightness
    BYTE c2[3];       // second colour for morph
    BYTE tempo;       // morph step time, ~16 ms units
} LightState;

static CRITICAL_SECTION g_lock;
static BOOL g_initialized;
static LightState g_pending[NUM_LIGHTS];    // what the game has set since the last update
static LightState g_committed[NUM_LIGHTS];  // what LFX_Update last asked for
static LFX_COLOR g_lastColor[NUM_LIGHTS];   // for LFX_GetLightColor
static BYTE g_tempo = 0x1E;                 // Dell's default

static HANDLE g_device = INVALID_HANDLE_VALUE;
static HANDLE g_thread, g_wake;
static volatile LONG g_quit;

// ---- logging -----------------------------------------------------------------------

static HANDLE g_log = INVALID_HANDLE_VALUE;

static void LogF(const char* fmt, ...)
{
    char buf[512];
    DWORD n, w;
    va_list ap;
    if (g_log == INVALID_HANDLE_VALUE) return;
    va_start(ap, fmt);
    n = (DWORD)wvsprintfA(buf, fmt, ap);
    va_end(ap);
    buf[n++] = '\r'; buf[n++] = '\n';
    WriteFile(g_log, buf, n, &w, NULL);
}

static void OpenLog(void)
{
    char path[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("AWFX_LOG", path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    g_log = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
}

// ---- device ------------------------------------------------------------------------

static const GUID HID_GUID = { 0x4d1e55b2, 0xf16f, 0x11cf, { 0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };

static BOOL ContainsNoCase(const WCHAR* s, const WCHAR* sub)
{
    int n = lstrlenW(sub);
    for (; *s; s++)
        if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, s, n, sub, n) == CSTR_EQUAL) return TRUE;
    return FALSE;
}

static HANDLE OpenBridge(void)
{
    ULONG len = 0;
    WCHAR* list;
    WCHAR* p;
    HANDLE h = INVALID_HANDLE_VALUE;
    if (CM_Get_Device_Interface_List_SizeW(&len, (LPGUID)&HID_GUID, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || len <= 1)
        return h;
    list = (WCHAR*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, len * sizeof(WCHAR));
    if (!list) return h;
    if (CM_Get_Device_Interface_ListW((LPGUID)&HID_GUID, NULL, list, len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS)
        for (p = list; *p && h == INVALID_HANDLE_VALUE; p += lstrlenW(p) + 1)
            if (ContainsNoCase(p, L"vid_0424&pid_274a"))
                h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    HeapFree(GetProcessHeap(), 0, list);
    return h;
}

// I2C write through the bridge: 00 92 addr len 00 data..., padded with FF to 65 bytes.
static BOOL WriteLights(const BYTE* data, BYTE len)
{
    BYTE report[65];
    DWORD written;
    FillMemory(report, sizeof report, 0xFF);
    report[0] = 0x00; report[1] = 0x92; report[2] = 0x48; report[3] = len; report[4] = 0x00;
    CopyMemory(report + 5, data, len);
    Sleep(10);  // Dell's driver waits 10 ms before every write
    return WriteFile(g_device, report, sizeof report, &written, NULL);
}

static BOOL SendState(BYTE mask, const LightState* s)
{
    BYTE cmd[12];
    switch (s->action) {
    case LFX_ACTION_MORPH:
        cmd[0] = 0x01; cmd[1] = mask;
        CopyMemory(cmd + 2, s->c1, 3); CopyMemory(cmd + 5, s->c2, 3);
        cmd[8] = s->tempo; cmd[9] = 0x64; cmd[10] = 0xFF; cmd[11] = 0xFF;
        return WriteLights(cmd, 12);
    case LFX_ACTION_PULSE:
        cmd[0] = 0x02; cmd[1] = mask;
        CopyMemory(cmd + 2, s->c1, 3);
        cmd[5] = 0x1E;
        return WriteLights(cmd, 6);
    default:
        cmd[0] = 0x04; cmd[1] = mask;
        CopyMemory(cmd + 2, s->c1, 3);
        return WriteLights(cmd, 5);
    }
}

static BOOL SameState(const LightState* a, const LightState* b)
{
    const BYTE* x = (const BYTE*)a;
    const BYTE* y = (const BYTE*)b;
    int i;
    for (i = 0; i < (int)sizeof(LightState); i++) if (x[i] != y[i]) return FALSE;
    return TRUE;
}

// Games call LFX_Update as often as every frame. The worker sends only what changed,
// and collapses a burst of updates into the latest one, so the game never waits on USB.
static DWORD WINAPI Worker(LPVOID unused)
{
    LightState sent[NUM_LIGHTS];
    BOOL valid[NUM_LIGHTS] = { FALSE, FALSE, FALSE, FALSE };
    (void)unused;
    for (;;) {
        LightState want[NUM_LIGHTS];
        int i, j;
        WaitForSingleObject(g_wake, INFINITE);
        if (g_quit) break;
        EnterCriticalSection(&g_lock);
        CopyMemory(want, g_committed, sizeof want);
        LeaveCriticalSection(&g_lock);
        for (i = 0; i < NUM_LIGHTS; i++) {
            BYTE mask = 0;
            if (valid[i] && SameState(&want[i], &sent[i])) continue;
            for (j = i; j < NUM_LIGHTS; j++)
                if (SameState(&want[j], &want[i]) && !(valid[j] && SameState(&want[j], &sent[j])))
                    mask |= (BYTE)(1 << j);
            if (SendState(mask, &want[i])) {
                for (j = i; j < NUM_LIGHTS; j++)
                    if (mask & (1 << j)) { sent[j] = want[i]; valid[j] = TRUE; }
            } else {
                LogF("write failed, error %d", GetLastError());
            }
        }
    }
    return 0;
}

// ---- helpers -----------------------------------------------------------------------

static BYTE ScaleByte(unsigned v, unsigned bright) { return (BYTE)(v * bright / 255); }

static void SetPending(unsigned light, unsigned action, const LFX_COLOR* a, const LFX_COLOR* b)
{
    LightState* s = &g_pending[light];
    if (action != LFX_ACTION_MORPH && action != LFX_ACTION_PULSE) action = LFX_ACTION_COLOR;
    ZeroMemory(s, sizeof *s);
    s->action = (BYTE)action;
    s->c1[0] = ScaleByte(a->red, a->brightness);
    s->c1[1] = ScaleByte(a->green, a->brightness);
    s->c1[2] = ScaleByte(a->blue, a->brightness);
    if (action == LFX_ACTION_MORPH) {
        if (b) {
            s->c2[0] = ScaleByte(b->red, b->brightness);
            s->c2[1] = ScaleByte(b->green, b->brightness);
            s->c2[2] = ScaleByte(b->blue, b->brightness);
        }
        s->tempo = g_tempo;
    }
    g_lastColor[light] = *a;
}

// Packed colour: brightness in the top byte, then red, green, blue.
static LFX_COLOR Unpack(unsigned int c)
{
    LFX_COLOR r;
    r.brightness = (BYTE)(c >> 24); r.red = (BYTE)(c >> 16); r.green = (BYTE)(c >> 8); r.blue = (BYTE)c;
    return r;
}

static unsigned int ByLocation(unsigned int location, unsigned int action, unsigned int c1, unsigned int c2)
{
    LFX_COLOR a = Unpack(c1), b = Unpack(c2);
    unsigned i, hits = 0;
    if (!g_initialized) return LFX_ERROR_NOINIT;
    EnterCriticalSection(&g_lock);
    for (i = 0; i < NUM_LIGHTS; i++)
        if (g_lights[i].location & location) { SetPending(i, action, &a, &b); hits++; }
    LeaveCriticalSection(&g_lock);
    return hits ? LFX_SUCCESS : LFX_ERROR_NOLIGHTS;
}

static unsigned int ByIndex(unsigned int dev, unsigned int light, unsigned int action, const LFX_COLOR* a, const LFX_COLOR* b)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (dev != 0) return LFX_ERROR_NODEVS;
    if (light >= NUM_LIGHTS) return LFX_ERROR_NOLIGHTS;
    if (!a) return LFX_FAILURE;
    EnterCriticalSection(&g_lock);
    SetPending(light, action, a, b);
    LeaveCriticalSection(&g_lock);
    return LFX_SUCCESS;
}

static unsigned int CopyString(const char* src, char* dst, unsigned int size)
{
    unsigned int n = (unsigned int)lstrlenA(src) + 1;
    if (!dst || size < n) return LFX_ERROR_BUFFSIZE;
    CopyMemory(dst, src, n);
    return LFX_SUCCESS;
}

// ---- LightFX 2.0 API ---------------------------------------------------------------

unsigned int LFX_Initialize(void)
{
    unsigned int result = LFX_SUCCESS;
    EnterCriticalSection(&g_lock);
    if (!g_initialized) {
        OpenLog();
        g_device = OpenBridge();
        if (g_device == INVALID_HANDLE_VALUE) {
            LogF("LFX_Initialize: monitor lighting controller not found");
            result = LFX_ERROR_NODEVS;
        } else {
            ZeroMemory(g_pending, sizeof g_pending);
            ZeroMemory(g_committed, sizeof g_committed);
            ZeroMemory(g_lastColor, sizeof g_lastColor);
            g_quit = 0;
            g_wake = CreateEventW(NULL, FALSE, FALSE, NULL);
            g_thread = CreateThread(NULL, 0, Worker, NULL, 0, NULL);
            g_initialized = TRUE;
            LogF("LFX_Initialize: ok");
        }
    }
    LeaveCriticalSection(&g_lock);
    return result;
}

unsigned int LFX_Release(void)
{
    HANDLE thread;
    EnterCriticalSection(&g_lock);
    if (!g_initialized) { LeaveCriticalSection(&g_lock); return LFX_SUCCESS; }
    g_initialized = FALSE;
    thread = g_thread;
    LeaveCriticalSection(&g_lock);
    InterlockedExchange(&g_quit, 1);
    SetEvent(g_wake);
    WaitForSingleObject(thread, 2000);
    CloseHandle(thread);
    CloseHandle(g_wake);
    CloseHandle(g_device);
    g_device = INVALID_HANDLE_VALUE;
    LogF("LFX_Release");
    return LFX_SUCCESS;
}

unsigned int LFX_Reset(void)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    EnterCriticalSection(&g_lock);
    ZeroMemory(g_pending, sizeof g_pending);
    ZeroMemory(g_lastColor, sizeof g_lastColor);
    { int i; for (i = 0; i < NUM_LIGHTS; i++) g_pending[i].action = LFX_ACTION_COLOR; }
    LeaveCriticalSection(&g_lock);
    return LFX_SUCCESS;
}

unsigned int LFX_Update(void)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    EnterCriticalSection(&g_lock);
    CopyMemory(g_committed, g_pending, sizeof g_committed);
    LeaveCriticalSection(&g_lock);
    SetEvent(g_wake);
    return LFX_SUCCESS;
}

unsigned int LFX_UpdateDefault(void) { return LFX_Update(); }

unsigned int LFX_GetNumDevices(unsigned int* count)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (!count) return LFX_FAILURE;
    *count = 1;
    return LFX_SUCCESS;
}

unsigned int LFX_GetDeviceDescription(unsigned int dev, char* desc, unsigned int size, unsigned char* type)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (dev != 0) return LFX_ERROR_NODEVS;
    if (type) *type = LFX_DEVTYPE_DISPLAY;
    return CopyString("Alienware AW3418DW", desc, size);
}

unsigned int LFX_GetNumLights(unsigned int dev, unsigned int* count)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (dev != 0) return LFX_ERROR_NODEVS;
    if (!count) return LFX_FAILURE;
    *count = NUM_LIGHTS;
    return LFX_SUCCESS;
}

unsigned int LFX_GetLightDescription(unsigned int dev, unsigned int light, char* desc, unsigned int size)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (dev != 0) return LFX_ERROR_NODEVS;
    if (light >= NUM_LIGHTS) return LFX_ERROR_NOLIGHTS;
    return CopyString(g_lights[light].name, desc, size);
}

unsigned int LFX_GetLightLocation(unsigned int dev, unsigned int light, LFX_POSITION* pos)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (dev != 0) return LFX_ERROR_NODEVS;
    if (light >= NUM_LIGHTS) return LFX_ERROR_NOLIGHTS;
    if (!pos) return LFX_FAILURE;
    *pos = g_lights[light].position;
    return LFX_SUCCESS;
}

unsigned int LFX_GetLightLocationMask(unsigned int dev, unsigned int light, unsigned int* mask)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (dev != 0) return LFX_ERROR_NODEVS;
    if (light >= NUM_LIGHTS) return LFX_ERROR_NOLIGHTS;
    if (!mask) return LFX_FAILURE;
    *mask = g_lights[light].location;
    return LFX_SUCCESS;
}

unsigned int LFX_GetLightColor(unsigned int dev, unsigned int light, LFX_COLOR* color)
{
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (dev != 0) return LFX_ERROR_NODEVS;
    if (light >= NUM_LIGHTS) return LFX_ERROR_NOLIGHTS;
    if (!color) return LFX_FAILURE;
    EnterCriticalSection(&g_lock);
    *color = g_lastColor[light];
    LeaveCriticalSection(&g_lock);
    return LFX_SUCCESS;
}

unsigned int LFX_SetLightColor(unsigned int dev, unsigned int light, LFX_COLOR* color)
{
    return ByIndex(dev, light, LFX_ACTION_COLOR, color, NULL);
}

unsigned int LFX_SetLightActionColor(unsigned int dev, unsigned int light, unsigned int action, LFX_COLOR* color)
{
    return ByIndex(dev, light, action, color, NULL);
}

unsigned int LFX_SetLightActionColorEx(unsigned int dev, unsigned int light, unsigned int action, LFX_COLOR* a, LFX_COLOR* b)
{
    return ByIndex(dev, light, action, a, b);
}

unsigned int LFX_Light(unsigned int location, unsigned int color)
{
    return ByLocation(location, LFX_ACTION_COLOR, color, 0);
}

unsigned int LFX_ActionColor(unsigned int location, unsigned int action, unsigned int color)
{
    return ByLocation(location, action, color, 0);
}

unsigned int LFX_ActionColorEx(unsigned int location, unsigned int action, unsigned int a, unsigned int b)
{
    return ByLocation(location, action, a, b);
}

// Timing is in milliseconds. The controller's morph step is about 16 ms per unit.
unsigned int LFX_SetTiming(int ms)
{
    int t = ms / 16;
    if (!g_initialized) return LFX_ERROR_NOINIT;
    if (t < 1) t = 1;
    if (t > 255) t = 255;
    g_tempo = (BYTE)t;
    return LFX_SUCCESS;
}

unsigned int LFX_SetActionDuration(int ms) { return LFX_SetTiming(ms); }

unsigned int LFX_GetVersion(char* version, unsigned int size)
{
    return CopyString("2.2.0.0", version, size);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_lock);
    }
    return TRUE;
}
