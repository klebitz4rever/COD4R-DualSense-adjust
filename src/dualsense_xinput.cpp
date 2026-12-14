// ============================================================================
//  COD4 MWR DualSense -> XInput proxy DLL
//  ---------------------------------------------------------------------------
//  Drop xinput1_3.dll + xinput_dualsense.ini next to h1_sp64_ship.exe.
//  The game imports XINPUT1_3.dll ordinals 2 (XInputGetState) and
//  3 (XInputSetState), so a local proxy is loaded before the system DLL.
//
//  - Translates DualSense HID reports into XINPUT_GAMEPAD state
//  - Forwards XInput rumble into DualSense compatible vibration
//  - Drives adaptive-trigger effects from trigger positions (inference)
//  - Falls back to the real system xinput1_3.dll when no DualSense is present
//
//  Build: see build.ps1
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "ole32.lib")

// ---------------------------------------------------------------------------
// XInput ABI (kept local so the DLL defines, not imports, these symbols)
// ---------------------------------------------------------------------------
typedef struct _XINPUT_GAMEPAD {
    WORD  wButtons;
    BYTE  bLeftTrigger;
    BYTE  bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
} XINPUT_GAMEPAD;

typedef struct _XINPUT_STATE {
    DWORD          dwPacketNumber;
    XINPUT_GAMEPAD Gamepad;
} XINPUT_STATE;

typedef struct _XINPUT_VIBRATION {
    WORD wLeftMotorSpeed;
    WORD wRightMotorSpeed;
} XINPUT_VIBRATION;

typedef struct _XINPUT_CAPABILITIES {
    BYTE             Type;
    BYTE             SubType;
    WORD             Flags;
    XINPUT_GAMEPAD   Gamepad;
    XINPUT_VIBRATION Vibration;
} XINPUT_CAPABILITIES;

typedef struct _XINPUT_BATTERY_INFORMATION {
    BYTE BatteryType;
    BYTE BatteryLevel;
} XINPUT_BATTERY_INFORMATION;

typedef struct _XINPUT_KEYSTROKE {
    WORD  VirtualKey;
    WCHAR Unicode;
    WORD  Flags;
    BYTE  UserIndex;
    BYTE  HidCode;
} XINPUT_KEYSTROKE;

#define XINPUT_GAMEPAD_DPAD_UP        0x0001
#define XINPUT_GAMEPAD_DPAD_DOWN      0x0002
#define XINPUT_GAMEPAD_DPAD_LEFT      0x0004
#define XINPUT_GAMEPAD_DPAD_RIGHT     0x0008
#define XINPUT_GAMEPAD_START          0x0010
#define XINPUT_GAMEPAD_BACK           0x0020
#define XINPUT_GAMEPAD_LEFT_THUMB     0x0040
#define XINPUT_GAMEPAD_RIGHT_THUMB    0x0080
#define XINPUT_GAMEPAD_LEFT_SHOULDER  0x0100
#define XINPUT_GAMEPAD_RIGHT_SHOULDER 0x0200
#define XINPUT_GAMEPAD_GUIDE          0x0400
#define XINPUT_GAMEPAD_A              0x1000
#define XINPUT_GAMEPAD_B              0x2000
#define XINPUT_GAMEPAD_X              0x4000
#define XINPUT_GAMEPAD_Y              0x8000

#define XINPUT_DEVTYPE_GAMEPAD        0x01
#define XINPUT_DEVSUBTYPE_GAMEPAD     0x01
#define XINPUT_FLAG_GAMEPAD           0x00000001
#define BATTERY_TYPE_WIRED            0x01
#define BATTERY_LEVEL_FULL            0x03

#ifndef ERROR_DEVICE_NOT_CONNECTED
#define ERROR_DEVICE_NOT_CONNECTED    1167L
#endif
#ifndef ERROR_EMPTY
#define ERROR_EMPTY                   4306L
#endif
#ifndef ERROR_BAD_ARGUMENTS
#define ERROR_BAD_ARGUMENTS           160L
#endif

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static HMODULE       g_hModule  = nullptr;
static std::wstring  g_moduleDir;
static std::atomic<bool> g_enabled{true};

// Real system xinput1_3.dll, used as fallback.
static HMODULE g_sysXinput = nullptr;
typedef DWORD(WINAPI* PFN_GetState)(DWORD, XINPUT_STATE*);
typedef DWORD(WINAPI* PFN_SetState)(DWORD, XINPUT_VIBRATION*);
typedef DWORD(WINAPI* PFN_GetCaps)(DWORD, DWORD, XINPUT_CAPABILITIES*);
typedef VOID (WINAPI* PFN_Enable)(BOOL);
typedef DWORD(WINAPI* PFN_GetBattery)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*);
typedef DWORD(WINAPI* PFN_GetKeystroke)(DWORD, DWORD, XINPUT_KEYSTROKE*);
typedef DWORD(WINAPI* PFN_GetDSound)(DWORD, GUID*, GUID*);
static PFN_GetState     g_pGetState     = nullptr;
static PFN_SetState     g_pSetState     = nullptr;
static PFN_GetCaps      g_pGetCaps      = nullptr;
static PFN_Enable       g_pEnable       = nullptr;
static PFN_GetBattery   g_pGetBattery   = nullptr;
static PFN_GetKeystroke g_pGetKeystroke = nullptr;
static PFN_GetDSound    g_pGetDSound    = nullptr;

static void EnsureSystemXinput() {
    static std::once_flag once;
    std::call_once(once, [] {
        wchar_t path[MAX_PATH];
        UINT n = GetSystemDirectoryW(path, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return;
        wcscat_s(path, MAX_PATH, L"\\xinput1_3.dll");
        g_sysXinput = LoadLibraryW(path);
        if (!g_sysXinput) return;
        g_pGetState     = (PFN_GetState)GetProcAddress(g_sysXinput, "XInputGetState");
        g_pSetState     = (PFN_SetState)GetProcAddress(g_sysXinput, "XInputSetState");
        g_pGetCaps      = (PFN_GetCaps)GetProcAddress(g_sysXinput, "XInputGetCapabilities");
        g_pEnable       = (PFN_Enable)GetProcAddress(g_sysXinput, "XInputEnable");
        g_pGetBattery   = (PFN_GetBattery)GetProcAddress(g_sysXinput, "XInputGetBatteryInformation");
        g_pGetKeystroke = (PFN_GetKeystroke)GetProcAddress(g_sysXinput, "XInputGetKeystroke");
        g_pGetDSound    = (PFN_GetDSound)GetProcAddress(g_sysXinput, "XInputGetDSoundAudioDeviceGuids");
    });
}

// Fallback: a private copy of the system DLL (loaded from %TEMP%) so that
// passthrough still works after the original export prologues have been patched.
static void Log(const char* fmt, ...);
static HMODULE      g_xinputCopy = nullptr;
static PFN_GetState g_copyGet    = nullptr;
static PFN_SetState g_copySet    = nullptr;
static PFN_GetCaps  g_copyCaps   = nullptr;

static void LoadFallbackCopy() {
    if (g_xinputCopy) return;
    wchar_t sys[MAX_PATH] = {}, tmp[MAX_PATH] = {};
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return;
    wcscat_s(sys, MAX_PATH, L"\\xinput1_3.dll");
    DWORD t = GetTempPathW(MAX_PATH, tmp);
    if (t == 0) return;
    wcscat_s(tmp, MAX_PATH, L"dsh_xinput1_3_fallback.dll");
    CopyFileW(sys, tmp, FALSE);
    g_xinputCopy = LoadLibraryW(tmp);
    if (g_xinputCopy) {
        g_copyGet  = (PFN_GetState)GetProcAddress(g_xinputCopy, "XInputGetState");
        g_copySet  = (PFN_SetState)GetProcAddress(g_xinputCopy, "XInputSetState");
        g_copyCaps = (PFN_GetCaps)GetProcAddress(g_xinputCopy, "XInputGetCapabilities");
    }
    Log("fallback copy: module=%p get=%d set=%d caps=%d", (void*)g_xinputCopy,
        g_copyGet ? 1 : 0, g_copySet ? 1 : 0, g_copyCaps ? 1 : 0);
}

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------
struct Config {
    bool Enable       = true;
    bool Log          = false;
    bool ProcessFilter = true; // only take over inside the real game exe
    bool Vibration    = true;
    int  VibrationPct = 100;   // 0..200
    int  RumbleFreqHz = 40;    // voice-coil drive frequency; lower = deeper
    bool Adaptive     = true;  // adaptive trigger effects
    int  RtMode       = 2;     // 0=off 1=feedback 2=weapon 3=auto
    int  RtStart      = 15;    // raw position 0..255
    int  RtEnd        = 100;   // raw position 0..255 (weapon)
    int  RtStrength   = 230;   // raw strength 0..255
    int  RtFreq       = 10;    // auto mode frequency 0..255
    int  LtMode       = 1;     // 0=off 1=feedback 2=weapon 3=auto
    int  LtStart      = 15;    // raw position 0..255
    int  LtEnd        = 100;   // raw position 0..255 (weapon)
    int  LtStrength   = 240;   // raw strength 0..255
    int  LtFreq       = 10;    // auto mode frequency 0..255
    int  TriggerGate  = 0;     // 0 = effect always applied
    bool Lightbar     = true;  // drive the light bar at all
    int  LbR          = 0;     // light bar RGB, 0..255
    int  LbG          = 200;
    int  LbB          = 0;
};
static Config g_cfg;

static int Clamp255(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return v;
}

static void LoadConfig() {
    wchar_t ini[MAX_PATH];
    wcscpy_s(ini, MAX_PATH, g_moduleDir.c_str());
    wcscat_s(ini, MAX_PATH, L"\\xinput_dualsense.ini");
    if (GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES) {
        // write a default file so users can edit it
        FILE* f = _wfopen(ini, L"w, ccs=UTF-8");
        if (f) {
            fwprintf(f,
                L"; COD4 MWR DualSense -> XInput patch\n"
                L"[General]\n"
                L"Enable=1\n"
                L"Log=0\n"
                L"ProcessFilter=1\n"
                L"\n"
                L"[Vibration]\n"
                L"Enable=1\n"
                L"ScalePercent=100\n"
                L"FreqHz=40\n"
                L"\n"
                L"[Lightbar]\n"
                L"Enable=1\n"
                L"Red=0\n"
                L"Green=200\n"
                L"Blue=0\n"
                L"\n"
                L"[AdaptiveTrigger]\n"
                L"Enable=1\n"
                L"RightMode=weapon\n"
                L"RightStart=15\n"
                L"RightEnd=100\n"
                L"RightStrength=230\n"
                L"LeftMode=feedback\n"
                L"LeftStart=15\n"
                L"LeftEnd=100\n"
                L"LeftStrength=240\n"
                L"TriggerGate=0\n");
            fclose(f);
        }
        return;
    }
    auto getInt = [&](const wchar_t* sec, const wchar_t* key, int def) {
        return (int)GetPrivateProfileIntW(sec, key, def, ini);
    };
    auto getStr = [&](const wchar_t* sec, const wchar_t* key, const wchar_t* def, wchar_t* out, DWORD cch) {
        GetPrivateProfileStringW(sec, key, def, out, cch, ini);
    };
    g_cfg.Enable       = getInt(L"General", L"Enable", 1) != 0;
    g_cfg.Log          = getInt(L"General", L"Log", 0) != 0;
    g_cfg.ProcessFilter = getInt(L"General", L"ProcessFilter", 1) != 0;
    g_cfg.Vibration    = getInt(L"Vibration", L"Enable", 1) != 0;
    g_cfg.VibrationPct = getInt(L"Vibration", L"ScalePercent", 100);
    g_cfg.RumbleFreqHz = getInt(L"Vibration", L"FreqHz", 40);
    g_cfg.Adaptive     = getInt(L"AdaptiveTrigger", L"Enable", 1) != 0;
    g_cfg.TriggerGate  = getInt(L"AdaptiveTrigger", L"TriggerGate", 25);
    g_cfg.Lightbar     = getInt(L"Lightbar", L"Enable", 1) != 0;
    g_cfg.LbR          = getInt(L"Lightbar", L"Red", 0);
    g_cfg.LbG          = getInt(L"Lightbar", L"Green", 200);
    g_cfg.LbB          = getInt(L"Lightbar", L"Blue", 0);

    // Trigger mode names follow the ds.evua.cc toolbox (off/feedback/weapon/auto).
    auto parseMode = [](const wchar_t* s) {
        if (!s) return 0;
        if (_wcsicmp(s, L"off") == 0) return 0;
        if (_wcsicmp(s, L"feedback") == 0) return 1;
        if (_wcsicmp(s, L"weapon") == 0) return 2;
        if (_wcsicmp(s, L"auto") == 0) return 3;
        return 0;
    };

    wchar_t mode[32];
    getStr(L"AdaptiveTrigger", L"RightMode", L"weapon", mode, 32);
    g_cfg.RtMode = parseMode(mode);
    getStr(L"AdaptiveTrigger", L"LeftMode", L"feedback", mode, 32);
    g_cfg.LtMode = parseMode(mode);

    g_cfg.RtStart    = getInt(L"AdaptiveTrigger", L"RightStart", 15);
    g_cfg.RtEnd      = getInt(L"AdaptiveTrigger", L"RightEnd", 100);
    g_cfg.RtStrength = getInt(L"AdaptiveTrigger", L"RightStrength", 230);
    g_cfg.RtFreq     = getInt(L"AdaptiveTrigger", L"RightFreq", 10);
    g_cfg.LtStart    = getInt(L"AdaptiveTrigger", L"LeftStart", 15);
    g_cfg.LtEnd      = getInt(L"AdaptiveTrigger", L"LeftEnd", 100);
    g_cfg.LtStrength = getInt(L"AdaptiveTrigger", L"LeftStrength", 240);
    g_cfg.LtFreq     = getInt(L"AdaptiveTrigger", L"LeftFreq", 10);
    g_cfg.TriggerGate = getInt(L"AdaptiveTrigger", L"TriggerGate", 0);

    g_cfg.RtStart    = Clamp255(g_cfg.RtStart);
    g_cfg.RtEnd      = Clamp255(g_cfg.RtEnd);
    g_cfg.RtStrength = Clamp255(g_cfg.RtStrength);
    g_cfg.RtFreq     = Clamp255(g_cfg.RtFreq);
    g_cfg.LtStart    = Clamp255(g_cfg.LtStart);
    g_cfg.LtEnd      = Clamp255(g_cfg.LtEnd);
    g_cfg.LtStrength = Clamp255(g_cfg.LtStrength);
    g_cfg.LtFreq     = Clamp255(g_cfg.LtFreq);
    g_cfg.TriggerGate = Clamp255(g_cfg.TriggerGate);
    if (g_cfg.VibrationPct < 0) g_cfg.VibrationPct = 0;
    if (g_cfg.VibrationPct > 200) g_cfg.VibrationPct = 200;
    if (g_cfg.RumbleFreqHz < 20) g_cfg.RumbleFreqHz = 20;
    if (g_cfg.RumbleFreqHz > 300) g_cfg.RumbleFreqHz = 300;
    if (g_cfg.LbR < 0) g_cfg.LbR = 0;
    if (g_cfg.LbR > 255) g_cfg.LbR = 255;
    if (g_cfg.LbG < 0) g_cfg.LbG = 0;
    if (g_cfg.LbG > 255) g_cfg.LbG = 255;
    if (g_cfg.LbB < 0) g_cfg.LbB = 0;
    if (g_cfg.LbB > 255) g_cfg.LbB = 255;
}

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------
static std::mutex g_logMutex;
static void Log(const char* fmt, ...) {
    if (!g_cfg.Log) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lk(g_logMutex);
    wchar_t path[MAX_PATH];
    wcscpy_s(path, MAX_PATH, g_moduleDir.c_str());
    wcscat_s(path, MAX_PATH, L"\\xinput_dualsense.log");
    FILE* f = _wfopen(path, L"a, ccs=UTF-8");
    if (f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fwprintf(f, L"[%02u:%02u:%02u.%03u] %hs\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, buf);
        fclose(f);
    }
}

// ---------------------------------------------------------------------------
// DualSense driver
// ---------------------------------------------------------------------------
static const USHORT DS_VID         = 0x054C;
static const USHORT DS_PID         = 0x0CE6;  // DualSense
static const USHORT DS_EDGE_PID    = 0x0DF2;  // DualSense Edge

static SHORT AxisFromByte(BYTE v) {
    int x = ((int)v - 128) * 256;
    if (x > 32767)  x = 32767;
    if (x < -32768) x = -32768;
    return (SHORT)x;
}
static SHORT InvertedAxis(BYTE v) {
    int x = -((int)v - 128) * 256;
    if (x > 32767)  x = 32767;
    if (x < -32768) x = -32768;
    return (SHORT)x;
}
static void ClampCircular(SHORT& x, SHORT& y) {
    float fx = (float)x, fy = (float)y;
    float len = sqrtf(fx * fx + fy * fy);
    if (len > 32767.0f) {
        float s = 32767.0f / len;
        x = (SHORT)(fx * s);
        y = (SHORT)(fy * s);
    }
}

class DualSense {
public:
    void Start();
    void Stop();

    bool Active() {
        return connected_.load(std::memory_order_acquire) && g_cfg.Enable;
    }
    bool Enabled() { return g_enabled.load(std::memory_order_acquire); }

    XINPUT_STATE GetState() {
        std::lock_guard<std::mutex> lk(stateMutex_);
        return state_;
    }
    void SetVibration(WORD left, WORD right) {
        rumbleLeft_.store(left, std::memory_order_relaxed);
        rumbleRight_.store(right, std::memory_order_relaxed);
        if (wake_) SetEvent(wake_);
    }
    void Silence() {
        rumbleLeft_ = 0;
        rumbleRight_ = 0;
        if (wake_) SetEvent(wake_);
    }

private:
    HANDLE OpenDeviceLocked();
    void   DisconnectLocked();
    void   ReaderLoop();
    void   WriterLoop();
    void   OnInput(const BYTE* d);
    bool   SendReport(WORD left, WORD right, int rtMode, int ltMode);
    bool   WriteRaw(const BYTE* data, DWORD len);

    std::mutex     devMutex_;
    HANDLE         device_ = INVALID_HANDLE_VALUE;
    std::atomic<USHORT> outReportLen_{48};
    HANDLE         wake_   = nullptr;
    HANDLE         stopEv_ = nullptr;
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};

    std::mutex   stateMutex_;
    XINPUT_STATE state_{};
    bool         stateValid_ = false;

    std::atomic<WORD> rumbleLeft_{0};
    std::atomic<WORD> rumbleRight_{0};

    std::thread reader_;
    std::thread writer_;
    std::thread audio_;
    std::atomic<bool> audioStop_{false};
    void AudioLoop();
    void AudioSession();
};

HANDLE DualSense::OpenDeviceLocked() {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;

    HANDLE found = INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA did = {};
    did.cbSize = sizeof(did);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &did); ++i) {
        DWORD req = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &req, nullptr);
        if (req == 0) continue;
        std::vector<BYTE> buf(req);
        auto* detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &did, detail, req, &req, nullptr)) continue;

        HANDLE h = CreateFileW(detail->DevicePath,
                               GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;

        HIDD_ATTRIBUTES attr = {};
        attr.Size = sizeof(attr);
        bool match = HidD_GetAttributes(h, &attr) &&
                     attr.VendorID == DS_VID &&
                     (attr.ProductID == DS_PID || attr.ProductID == DS_EDGE_PID);
        if (!match) { CloseHandle(h); continue; }

        PHIDP_PREPARSED_DATA pp = nullptr;
        if (!HidD_GetPreparsedData(h, &pp)) { CloseHandle(h); continue; }
        HIDP_CAPS caps = {};
        NTSTATUS st = HidP_GetCaps(pp, &caps);
        HidD_FreePreparsedData(pp);
        if (st != HIDP_STATUS_SUCCESS || caps.UsagePage != 0x01 || caps.Usage != 0x05 ||
            caps.InputReportByteLength < 64 || caps.OutputReportByteLength < 48) {
            Log("DualSense candidate rejected: page=%04X usage=%04X in=%u out=%u st=%08lX",
                caps.UsagePage, caps.Usage, caps.InputReportByteLength,
                caps.OutputReportByteLength, (unsigned long)st);
            CloseHandle(h);
            continue;
        }
        outReportLen_ = caps.OutputReportByteLength;
        Log("DualSense device found: %ls", detail->DevicePath);
        found = h;
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

void DualSense::DisconnectLocked() {
    if (device_ != INVALID_HANDLE_VALUE) {
        CloseHandle(device_);
        device_ = INVALID_HANDLE_VALUE;
    }
    if (connected_.exchange(false)) Log("DualSense disconnected");
    stateValid_ = false;
}

void DualSense::OnInput(const BYTE* d) {
    // d points to the 63-byte common input payload (report id stripped)
    XINPUT_GAMEPAD g = {};
    static std::atomic<unsigned> lastLoggedButtons{0xFFFFFFFFu};

    g.sThumbLX = AxisFromByte(d[0]);
    g.sThumbLY = InvertedAxis(d[1]);
    g.sThumbRX = AxisFromByte(d[2]);
    g.sThumbRY = InvertedAxis(d[3]);
    ClampCircular(g.sThumbLX, g.sThumbLY);
    ClampCircular(g.sThumbRX, g.sThumbRY);

    g.bLeftTrigger  = d[4];
    g.bRightTrigger = d[5];

    const BYTE b0 = d[7];   // low nibble: hat / d-pad, high nibble: square/cross/circle/triangle
    const BYTE b1 = d[8];   // L1 R1 L2 R2 create options L3 R3
    const BYTE b2 = d[9];   // PS, touchpad, mic

    WORD buttons = 0;
    if (b0 & 0x10) buttons |= XINPUT_GAMEPAD_X;                // Square
    if (b0 & 0x20) buttons |= XINPUT_GAMEPAD_A;                // Cross
    if (b0 & 0x40) buttons |= XINPUT_GAMEPAD_B;                // Circle
    if (b0 & 0x80) buttons |= XINPUT_GAMEPAD_Y;                // Triangle
    if (b1 & 0x01) buttons |= XINPUT_GAMEPAD_LEFT_SHOULDER;    // L1
    if (b1 & 0x02) buttons |= XINPUT_GAMEPAD_RIGHT_SHOULDER;   // R1
    if (b1 & 0x10) buttons |= XINPUT_GAMEPAD_BACK;             // Create / Share
    if (b1 & 0x20) buttons |= XINPUT_GAMEPAD_START;            // Options
    if (b1 & 0x40) buttons |= XINPUT_GAMEPAD_LEFT_THUMB;       // L3
    if (b1 & 0x80) buttons |= XINPUT_GAMEPAD_RIGHT_THUMB;      // R3
    if (b2 & 0x01) buttons |= XINPUT_GAMEPAD_GUIDE;            // PS button

    static const WORD dpadMap[9] = {
        XINPUT_GAMEPAD_DPAD_UP,
        XINPUT_GAMEPAD_DPAD_UP    | XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_DOWN  | XINPUT_GAMEPAD_DPAD_RIGHT,
        XINPUT_GAMEPAD_DPAD_DOWN,
        XINPUT_GAMEPAD_DPAD_DOWN  | XINPUT_GAMEPAD_DPAD_LEFT,
        XINPUT_GAMEPAD_DPAD_LEFT,
        XINPUT_GAMEPAD_DPAD_UP    | XINPUT_GAMEPAD_DPAD_LEFT,
        0
    };
    int dv = b0 & 0x0F;
    if (dv < 9) buttons |= dpadMap[dv];

    g.wButtons = buttons;

    {
        std::lock_guard<std::mutex> lk(stateMutex_);
        state_.Gamepad = g;
        state_.dwPacketNumber++;
        stateValid_ = true;
    }
    if (g_cfg.Log) {
        unsigned b = buttons;
        if (b != lastLoggedButtons.load(std::memory_order_relaxed)) {
            Log("input: buttons=0x%04X LT=%u RT=%u LX=%d LY=%d RX=%d RY=%d", b,
                g.bLeftTrigger, g.bRightTrigger, g.sThumbLX, g.sThumbLY, g.sThumbRX, g.sThumbRY);
            lastLoggedButtons.store(b, std::memory_order_relaxed);
        }
    }
}

void DualSense::ReaderLoop() {
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    BYTE buf[128];

    while (!stop_.load(std::memory_order_acquire)) {
        {
            std::lock_guard<std::mutex> lk(devMutex_);
            if (device_ == INVALID_HANDLE_VALUE) {
                device_ = OpenDeviceLocked();
                if (device_ != INVALID_HANDLE_VALUE) {
                    connected_ = true;
                    Log("DualSense connected");
                }
            }
            if (device_ == INVALID_HANDLE_VALUE) {
                // unlock and wait for retry timer
            }
        }
        if (!connected_.load(std::memory_order_acquire)) {
            WaitForSingleObject(stopEv_, 1000);
            continue;
        }

        HANDLE h;
        {
            std::lock_guard<std::mutex> lk(devMutex_);
            h = device_;
        }
        if (h == INVALID_HANDLE_VALUE) continue;

        ResetEvent(ov.hEvent);
        DWORD n = 0;
        BOOL started = ReadFile(h, buf, sizeof(buf), &n, &ov);
        if (!started) {
            DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                std::lock_guard<std::mutex> lk(devMutex_);
                DisconnectLocked();
                continue;
            }
            bool done = false;
            while (!done && !stop_.load(std::memory_order_acquire)) {
                DWORD w = WaitForSingleObject(ov.hEvent, 200);
                if (w == WAIT_OBJECT_0) done = true;
                else if (w != WAIT_TIMEOUT) break;
            }
            if (stop_.load(std::memory_order_acquire) || !done) {
                CancelIoEx(h, &ov);
                WaitForSingleObject(ov.hEvent, 1000);
                std::lock_guard<std::mutex> lk(devMutex_);
                DisconnectLocked();
                continue;
            }
            if (!GetOverlappedResult(h, &ov, &n, FALSE)) {
                std::lock_guard<std::mutex> lk(devMutex_);
                DisconnectLocked();
                continue;
            }
        }
        if (n >= 64 && buf[0] == 0x01) {
            OnInput(buf + 1);
        }
    }
    if (ov.hEvent) CloseHandle(ov.hEvent);
}

// Raw trigger effects as sent by https://ds.evua.cc/ (p2 in its bundle):
//   feedback (阻力)    0x01, params [start, strength]
//   weapon   (扳机)    0x02, params [start, end, strength]
//   auto     (自动扳机) 0x06, params [frequency, strength, start]
// All values are raw 0..255; no 0-9 zone quantization is involved.
static void FillTrigger(BYTE* dst, int mode, int start, int end, int strength, int freq) {
    // dst -> mode byte followed by 10 parameter bytes
    memset(dst, 0, 11);
    switch (mode) {
    case 1: // feedback
        dst[0] = 0x01;
        dst[1] = (BYTE)Clamp255(start);
        dst[2] = (BYTE)Clamp255(strength);
        break;
    case 2: // weapon
        if (end <= start) end = start + 1;
        dst[0] = 0x02;
        dst[1] = (BYTE)Clamp255(start);
        dst[2] = (BYTE)Clamp255(end);
        dst[3] = (BYTE)Clamp255(strength);
        break;
    case 3: // auto trigger
        dst[0] = 0x06;
        dst[1] = (BYTE)Clamp255(freq);
        dst[2] = (BYTE)Clamp255(strength);
        dst[3] = (BYTE)Clamp255(start);
        break;
    default: // off
        dst[0] = 0x00;
        break;
    }
}

bool DualSense::WriteRaw(const BYTE* data, DWORD len) {
    std::lock_guard<std::mutex> lk(devMutex_);
    if (device_ == INVALID_HANDLE_VALUE) return false;
    // HidD_SetOutputReport is the canonical way to push an output report on
    // Windows; WriteFile on an overlapped HID handle can report success while
    // the report never reaches the device (seen with DualSense vibration).
    if (HidD_SetOutputReport(device_, (PVOID)data, len)) {
        return true;
    }
    DWORD setErr = GetLastError();

    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) {
        Log("WriteRaw failed: SetOutputReport=%lu, no event", setErr);
        return false;
    }
    BOOL ok = WriteFile(device_, data, len, nullptr, &ov);
    bool sent = false;
    DWORD lastErr = 0;
    if (ok) {
        sent = true;
    } else {
        DWORD err = GetLastError();
        lastErr = err;
        if (err == ERROR_IO_PENDING) {
            DWORD w = WaitForSingleObject(ov.hEvent, 50);
            if (w == WAIT_OBJECT_0) {
                DWORD n = 0;
                sent = GetOverlappedResult(device_, &ov, &n, FALSE) && n == len;
            } else {
                CancelIoEx(device_, &ov);
            }
        }
    }
    CloseHandle(ov.hEvent);
    if (!sent) Log("WriteRaw failed: len=%u setReport=%lu write=%lu", len, setErr, lastErr);
    return sent;
}

bool DualSense::SendReport(WORD left, WORD right, int rtMode, int ltMode) {
    BYTE rep[64] = {};
    rep[0] = 0x02;  // USB output report id
    // Always enable both trigger-effect blocks: mode 0x00 then acts as an
    // explicit "off" so a previously applied effect cannot stick.
    rep[1] = 0x01 | 0x04 | 0x08;  // compatible vibration + R/L trigger motor enable
    rep[2] = 0x40;  // valid_flag1: vibration attenuation control enable
    rep[37] = 0x00; // reduce_motor_power: 0 = full strength

    // Light bar: common[44..46] = R/G/B, gated by LIGHTBAR_CONTROL_ENABLE (bit 2).
    if (g_cfg.Lightbar) {
        rep[2] |= 0x04;
        rep[45] = (BYTE)g_cfg.LbR;
        rep[46] = (BYTE)g_cfg.LbG;
        rep[47] = (BYTE)g_cfg.LbB;
    }

    int amp = g_cfg.VibrationPct;
    if (amp > 200) amp = 200;
    int l = (int)left  * 255 / 65535;
    int r = (int)right * 255 / 65535;
    l = l * amp / 100;
    r = r * amp / 100;
    if (l > 255) l = 255;
    if (r > 255) r = 255;
    rep[3] = (BYTE)r;  // common[2] motor_right (high frequency)
    rep[4] = (BYTE)l;  // common[3] motor_left  (low frequency)

    FillTrigger(&rep[11], rtMode, g_cfg.RtStart, g_cfg.RtEnd, g_cfg.RtStrength, g_cfg.RtFreq); // common[10..20]
    FillTrigger(&rep[22], ltMode, g_cfg.LtStart, g_cfg.LtEnd, g_cfg.LtStrength, g_cfg.LtFreq); // common[21..31]
    USHORT len = outReportLen_.load(std::memory_order_relaxed);
    if (len < 48) len = 48;
    if (len > sizeof(rep)) len = (USHORT)sizeof(rep);
    return WriteRaw(rep, len);
}

void DualSense::WriterLoop() {
    WORD lastL = 0xFFFF, lastR = 0xFFFF;
    int  lastRt = -1, lastLt = -1;
    ULONGLONG lastBeat = 0;

    while (!stop_.load(std::memory_order_acquire)) {
        DWORD w = WaitForSingleObject(wake_, 8);
        (void)w;
        if (stop_.load(std::memory_order_acquire)) break;
        if (!connected_.load(std::memory_order_acquire)) continue;

        XINPUT_GAMEPAD g = {};
        {
            std::lock_guard<std::mutex> lk(stateMutex_);
            g = state_.Gamepad;
        }

        int rtMode = 0, ltMode = 0;
        static bool rtHeld = false, ltHeld = false;
        if (g_cfg.Adaptive && g_enabled.load()) {
            int gate = g_cfg.TriggerGate;
            if (gate <= 0) {
                // Keep the effect applied at all times; the effect's own start
                // position (0..255) decides where the resistance begins.
                rtHeld = true;
                ltHeld = true;
            } else {
                int on = gate + 10;
                int off = gate > 10 ? gate - 10 : 0;
                if (g.bRightTrigger >= on) rtHeld = true;
                else if (g.bRightTrigger <= off) rtHeld = false;
                if (g.bLeftTrigger >= on) ltHeld = true;
                else if (g.bLeftTrigger <= off) ltHeld = false;
            }
            if (rtHeld) rtMode = g_cfg.RtMode;
            if (ltHeld) ltMode = g_cfg.LtMode;
        } else {
            rtHeld = false;
            ltHeld = false;
        }

        WORD l = 0, r = 0;
        if (g_cfg.Vibration && g_enabled.load()) {
            l = rumbleLeft_.load(std::memory_order_relaxed);
            r = rumbleRight_.load(std::memory_order_relaxed);
        }

        ULONGLONG now = GetTickCount64();
        bool changed = (l != lastL) || (r != lastR) || (rtMode != lastRt) || (ltMode != lastLt);
        bool rumbleActive = (l != 0 || r != 0);
        ULONGLONG interval = rumbleActive ? 16 : 500;
        bool due = (now - lastBeat) >= interval;
        if (changed || due) {
            SendReport(l, r, rtMode, ltMode);
            lastL = l; lastR = r; lastRt = rtMode; lastLt = ltMode; lastBeat = now;
            if (changed) Log("report: rumble L=%u R=%u trigger RT=%d LT=%d", l, r, rtMode, ltMode);
        }
    }
}

// ---------------------------------------------------------------------------
// Audio-channel haptics: the DualSense exposes a 4-channel render endpoint
// where Rear Left/Right drive the voice-coil actuators. Some firmware ignores
// HID motor reports, so low-frequency audio is fed into the Rear channels too.
// ---------------------------------------------------------------------------
// The render endpoint disappears when the controller is unplugged, so the
// session is created in a loop: haptics must come back after a reconnect.
void DualSense::AudioLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!stop_.load(std::memory_order_acquire) && !audioStop_.load(std::memory_order_acquire)) {
        AudioSession();
        if (stop_.load(std::memory_order_acquire) || audioStop_.load(std::memory_order_acquire)) break;
        Log("audio haptics: endpoint unavailable, retrying");
        Sleep(1000);
    }
    CoUninitialize();
}

void DualSense::AudioSession() {
    IMMDeviceEnumerator* enumr = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumr)))) {
        Log("audio haptics: device enumerator failed");
        Sleep(1000);
        return;
    }
    IMMDevice* dev = nullptr;
    IMMDeviceCollection* coll = nullptr;
    if (SUCCEEDED(enumr->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll))) {
        UINT n = 0;
        coll->GetCount(&n);
        for (UINT i = 0; i < n && !dev; ++i) {
            IMMDevice* d = nullptr;
            if (FAILED(coll->Item(i, &d))) continue;
            IPropertyStore* ps = nullptr;
            d->OpenPropertyStore(STGM_READ, &ps);
            PROPVARIANT pv;
            PropVariantInit(&pv);
            bool match = false;
            if (ps) {
                ps->GetValue(PKEY_Device_FriendlyName, &pv);
                match = pv.pwszVal && wcsstr(pv.pwszVal, L"DualSense");
                ps->Release();
            }
            PropVariantClear(&pv);
            if (match) {
                dev = d;
            } else {
                d->Release();
            }
        }
        coll->Release();
    }
    enumr->Release();
    if (!dev) {
        Log("audio haptics: DualSense render endpoint not found");
        Sleep(1000);
        return;
    }

    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    WAVEFORMATEX* mix = nullptr;
    UINT32 frames = 0;
    bool ready = false;
    if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client)) &&
        SUCCEEDED(client->GetMixFormat(&mix)) && mix->nChannels == 4 &&
        // 50 ms buffer: 1 s was causing a huge rumble latency
        SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 500000, 0, mix, nullptr)) &&
        SUCCEEDED(client->GetService(IID_PPV_ARGS(&render))) &&
        SUCCEEDED(client->GetBufferSize(&frames)) &&
        SUCCEEDED(client->Start())) {
        ready = true;
        Log("audio haptics: started (ch=%u rate=%u frames=%u)", mix->nChannels, mix->nSamplesPerSec, frames);
    } else {
        Log("audio haptics: init failed");
    }

    double phase = 0.0;
    const double freq = (double)g_cfg.RumbleFreqHz;
    while (ready && !audioStop_.load(std::memory_order_acquire) && !stop_.load()) {
        UINT32 pad = 0;
        if (FAILED(client->GetCurrentPadding(&pad))) break;
        UINT32 avail = frames - pad;
        if (avail > 0) {
            BYTE* buf = nullptr;
            if (SUCCEEDED(render->GetBuffer(avail, &buf))) {
                float* p = (float*)buf;
                float l = rumbleLeft_.load(std::memory_order_relaxed) / 65535.0f;
                float r = rumbleRight_.load(std::memory_order_relaxed) / 65535.0f;
                if (g_cfg.VibrationPct > 0) {
                    float scale = g_cfg.VibrationPct / 100.0f;
                    l *= scale;
                    r *= scale;
                }
                double step = 2.0 * 3.141592653589793 * freq / (double)mix->nSamplesPerSec;
                for (UINT32 i = 0; i < avail; ++i) {
                    // Square wave has rich low harmonics; on the voice-coil
                    // actuators it feels like classic "rough" ERM rumble.
                    float s = (phase < 3.141592653589793) ? 1.0f : -1.0f;
                    p[i * 4 + 0] = 0.0f;
                    p[i * 4 + 1] = 0.0f;
                    p[i * 4 + 2] = s * l;
                    p[i * 4 + 3] = s * r;
                    phase += step;
                    if (phase > 6.283185307179586) phase -= 6.283185307179586;
                }
                render->ReleaseBuffer(avail, 0);
            }
        }
        Sleep(4);
    }

    if (ready) {
        client->Stop();
        if (render) render->Release();
    }
    if (mix) CoTaskMemFree(mix);
    if (client) client->Release();
    dev->Release();
    Log("audio haptics: stopped");
}

void DualSense::Start() {
    wake_   = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stopEv_ = CreateEventW(nullptr, TRUE,  FALSE, nullptr);
    stop_ = false;
    reader_ = std::thread(&DualSense::ReaderLoop, this);
    writer_ = std::thread(&DualSense::WriterLoop, this);
    audio_  = std::thread(&DualSense::AudioLoop, this);
}

void DualSense::Stop() {
    stop_ = true;
    audioStop_ = true;
    if (stopEv_) SetEvent(stopEv_);
    if (wake_)   SetEvent(wake_);
    {
        std::lock_guard<std::mutex> lk(devMutex_);
        if (device_ != INVALID_HANDLE_VALUE) {
            CancelIoEx(device_, nullptr);
        }
    }
    if (reader_.joinable()) reader_.join();
    if (writer_.joinable()) writer_.join();
    if (audio_.joinable())  audio_.join();
    {
        std::lock_guard<std::mutex> lk(devMutex_);
        if (device_ != INVALID_HANDLE_VALUE) {
            CloseHandle(device_);
            device_ = INVALID_HANDLE_VALUE;
        }
    }
    if (wake_)   { CloseHandle(wake_);   wake_ = nullptr; }
    if (stopEv_) { CloseHandle(stopEv_); stopEv_ = nullptr; }
}

// ---------------------------------------------------------------------------
// Init + system-DLL hook
// ---------------------------------------------------------------------------
static DualSense* g_ds = nullptr;
static std::atomic<bool> g_inited{false};
static std::atomic<bool> g_sysHooked{false};
// Addresses patched by InstallHooks(); the watchdog re-checks them so a hot-plug
// induced DLL reload cannot silently bypass our hooks.
static void* g_patchGet   = nullptr;
static void* g_patchSet   = nullptr;
static void* g_patchGetEx = nullptr;
static std::atomic<unsigned> g_getCalls{0};
static std::atomic<unsigned> g_setCalls{0};

extern "C" DWORD WINAPI XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState);
extern "C" DWORD WINAPI XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration);
extern "C" DWORD WINAPI XInputGetStateEx(DWORD dwUserIndex, XINPUT_STATE* pState);
extern "C" DWORD WINAPI XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCapabilities);

static bool IsGameProcess() {
    // The real game always has d3d11.dll loaded by the time the first XInput
    // call happens. h1-mod.exe (launcher) loads xinput1_3.dll too, but not d3d11.
    if (GetModuleHandleW(L"d3d11.dll") != nullptr) {
        return true;
    }
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, L"h1_sp64_ship.exe") == 0 ||
           _wcsicmp(name, L"h1_mp64_ship.exe") == 0;
}

// Overwrite the prologue of a function with "mov rax, hook; jmp rax".
static bool PatchJump(void* target, void* hook) {
    if (!target || !hook) return false;
    BYTE patch[12] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0 };
    memcpy(&patch[2], &hook, 8);
    DWORD oldProtect = 0;
    if (!VirtualProtect(target, sizeof(patch), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        return false;
    }
    memcpy(target, patch, sizeof(patch));
    VirtualProtect(target, sizeof(patch), oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), target, sizeof(patch));
    return true;
}

static void PatchModule(HMODULE mod, const char* tag) {
    if (!mod) return;
    void* pGet   = (void*)GetProcAddress(mod, "XInputGetState");
    void* pSet   = (void*)GetProcAddress(mod, "XInputSetState");
    void* pCaps  = (void*)GetProcAddress(mod, "XInputGetCapabilities");
    void* pGetEx = (void*)GetProcAddress(mod, MAKEINTRESOURCEA(100));
    bool ok = false;
    ok |= PatchJump(pGet, (void*)&XInputGetState);
    ok |= PatchJump(pSet, (void*)&XInputSetState);
    ok |= PatchJump(pCaps, (void*)&XInputGetCapabilities);
    if (pGetEx) ok |= PatchJump(pGetEx, (void*)&XInputGetStateEx);
    g_sysHooked = g_sysHooked.load() || ok;
    Log("hook %s: get=%d set=%d caps=%d stateEx=%d", tag, pGet ? 1 : 0, pSet ? 1 : 0,
        pCaps ? 1 : 0, pGetEx ? 1 : 0);
}

static void InstallHooks() {
    EnsureSystemXinput();
    if (!g_sysXinput) {
        Log("hook: system xinput1_3.dll not available");
        return;
    }
    void* pGet   = (void*)GetProcAddress(g_sysXinput, "XInputGetState");
    void* pSet   = (void*)GetProcAddress(g_sysXinput, "XInputSetState");
    void* pGetEx = (void*)GetProcAddress(g_sysXinput, MAKEINTRESOURCEA(100));
    bool ok = false;
    ok |= PatchJump(pGet, (void*)&XInputGetState);
    ok |= PatchJump(pSet, (void*)&XInputSetState);
    if (pGetEx) ok |= PatchJump(pGetEx, (void*)&XInputGetStateEx);
    g_patchGet   = pGet;
    g_patchSet   = pSet;
    g_patchGetEx = pGetEx;
    g_sysHooked = ok;
    Log("hook: installed get=%d set=%d stateEx=%d", pGet ? 1 : 0, pSet ? 1 : 0, pGetEx ? 1 : 0);
}

static bool HookIntact(void* target, void* hook) {
    if (!target) return true;
    const BYTE* p = (const BYTE*)target;
    return p[0] == 0x48 && p[1] == 0xB8 && p[10] == 0xFF && p[11] == 0xE0 &&
           *(void* const*)(p + 2) == hook;
}

static void VerifyHooks() {
    if (!g_patchGet) return;
    if (HookIntact(g_patchGet, (void*)&XInputGetState) &&
        HookIntact(g_patchSet, (void*)&XInputSetState) &&
        HookIntact(g_patchGetEx, (void*)&XInputGetStateEx)) {
        return;
    }
    Log("watchdog: xinput1_3 hooks were overwritten -> reinstalling");
    g_patchGet = g_patchSet = g_patchGetEx = nullptr;
    InstallHooks();
}

static DWORD WINAPI FallbackThread(LPVOID);

static DWORD WINAPI WatchdogThread(LPVOID) {
    unsigned last = 0;
    unsigned silent = 0;
    for (;;) {
        Sleep(2000);
        VerifyHooks();
        unsigned cur = g_getCalls.load();
        if (cur == last) {
            if ((++silent % 15) == 0) {
                Log("watchdog: no XInputGetState calls for %us (total=%u) - game stopped polling or hook bypassed",
                    silent * 2, cur);
            }
        } else {
            silent = 0;
        }
        last = cur;
    }
}

static void Initialize() {
    if (g_inited.load()) return;
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(g_hModule, path, MAX_PATH);
    std::wstring s(path);
    size_t pos = s.find_last_of(L"\\/");
    g_moduleDir = (pos == std::wstring::npos) ? L"." : s.substr(0, pos);
    LoadConfig();

    if (g_cfg.ProcessFilter && !IsGameProcess()) {
        g_cfg.Enable = false;
        Log("process filter: not the game process -> passthrough only");
    }
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!g_cfg.Enable) {
        Log("init: proc=%ls enable=0 -> passthrough, device untouched", exe);
        g_inited = true;
        return;
    }
    Log("init: proc=%ls dir=%ls enable=1 hook-mode", exe, g_moduleDir.c_str());

    // The game may resolve XInput against the system DLL instead of our local
    // proxy (h1-mod loads the game image itself). Hook the system exports so
    // every XInputGetState/SetState call lands in this file.
    InstallHooks();

    g_ds = new DualSense();
    g_ds->Start();
    g_inited = true;
    CreateThread(nullptr, 0, FallbackThread, nullptr, 0, nullptr);
    CreateThread(nullptr, 0, WatchdogThread, nullptr, 0, nullptr);
}

// Load the passthrough copy on a worker thread a few seconds after the game
// has started. Doing it inside the first XInput call can deadlock because
// h1-mod may still hold the loader lock while mapping the game image.
static DWORD WINAPI FallbackThread(LPVOID) {
    Sleep(4000);
    LoadFallbackCopy();
    return 0;
}

static void EnsureInit() {
    static std::once_flag once;
    std::call_once(once, [] { Initialize(); });
}

// ---------------------------------------------------------------------------
// Exported XInput API
// ---------------------------------------------------------------------------
extern "C" DWORD WINAPI XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState) {
    EnsureInit();
    unsigned calls = ++g_getCalls;
    if (g_cfg.Log && (calls % 1000) == 1) {
        Log("XInputGetState calls=%u user=%u hooked=%d ds=%d", calls, dwUserIndex,
            (int)g_sysHooked.load(), (g_ds && g_ds->Active()) ? 1 : 0);
    }
    if (!pState) return ERROR_BAD_ARGUMENTS;
    if (g_ds && g_ds->Active()) {
        if (!g_enabled.load()) {
            memset(pState, 0, sizeof(*pState));
        } else {
            *pState = g_ds->GetState();
        }
        return ERROR_SUCCESS;
    }
    if (g_copyGet) return g_copyGet(dwUserIndex, pState);
    if (g_sysHooked.load()) return ERROR_DEVICE_NOT_CONNECTED;
    EnsureSystemXinput();
    if (g_pGetState) return g_pGetState(dwUserIndex, pState);
    return ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration) {
    EnsureInit();
    unsigned calls = ++g_setCalls;
    if (g_cfg.Log) {
        Log("XInputSetState calls=%u user=%u L=%u R=%u", calls, dwUserIndex,
            pVibration ? (unsigned)pVibration->wLeftMotorSpeed : 0,
            pVibration ? (unsigned)pVibration->wRightMotorSpeed : 0);
    }
    if (!pVibration) return ERROR_BAD_ARGUMENTS;
    if (g_ds && g_ds->Active()) {
        if (g_enabled.load()) {
            g_ds->SetVibration(pVibration->wLeftMotorSpeed, pVibration->wRightMotorSpeed);
        }
        return ERROR_SUCCESS;
    }
    if (g_copySet) return g_copySet(dwUserIndex, pVibration);
    if (g_sysHooked.load()) return ERROR_DEVICE_NOT_CONNECTED;
    EnsureSystemXinput();
    if (g_pSetState) return g_pSetState(dwUserIndex, pVibration);
    return ERROR_DEVICE_NOT_CONNECTED;
}

static void FillGamepadCaps(XINPUT_CAPABILITIES* pCapabilities) {
    memset(pCapabilities, 0, sizeof(*pCapabilities));
    pCapabilities->Type    = XINPUT_DEVTYPE_GAMEPAD;
    pCapabilities->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    pCapabilities->Flags   = 0;
    pCapabilities->Gamepad.wButtons        = 0xF3FF;
    pCapabilities->Gamepad.bLeftTrigger    = 0xFF;
    pCapabilities->Gamepad.bRightTrigger   = 0xFF;
    pCapabilities->Gamepad.sThumbLX        = 0x7FFF;
    pCapabilities->Gamepad.sThumbLY        = 0x7FFF;
    pCapabilities->Gamepad.sThumbRX        = 0x7FFF;
    pCapabilities->Gamepad.sThumbRY        = 0x7FFF;
    pCapabilities->Vibration.wLeftMotorSpeed  = 0xFF;
    pCapabilities->Vibration.wRightMotorSpeed = 0xFF;
}

extern "C" DWORD WINAPI XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags, XINPUT_CAPABILITIES* pCapabilities) {
    EnsureInit();
    if (g_cfg.Log) {
        Log("XInputGetCapabilities user=%u ds=%d", dwUserIndex, (g_ds && g_ds->Active()) ? 1 : 0);
    }
    if (!pCapabilities) return ERROR_BAD_ARGUMENTS;
    if (g_ds && g_ds->Active()) {
        if (dwFlags & ~XINPUT_FLAG_GAMEPAD) return ERROR_BAD_ARGUMENTS;
        FillGamepadCaps(pCapabilities);
        return ERROR_SUCCESS;
    }
    if (g_copyCaps) return g_copyCaps(dwUserIndex, dwFlags, pCapabilities);
    return ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" VOID WINAPI XInputEnable(BOOL enable) {
    EnsureInit();
    g_enabled = enable != FALSE;
    Log("XInputEnable(%d)", (int)enable);
    if (!enable && g_ds) g_ds->Silence();
    EnsureSystemXinput();
    if (g_pEnable) g_pEnable(enable);
}

extern "C" DWORD WINAPI XInputGetBatteryInformation(DWORD dwUserIndex, BYTE devType, XINPUT_BATTERY_INFORMATION* pBatteryInformation) {
    EnsureInit();
    if (!pBatteryInformation) return ERROR_BAD_ARGUMENTS;
    if (dwUserIndex == 0 && g_ds && g_ds->Active()) {
        pBatteryInformation->BatteryType  = BATTERY_TYPE_WIRED;
        pBatteryInformation->BatteryLevel = BATTERY_LEVEL_FULL;
        return ERROR_SUCCESS;
    }
    EnsureSystemXinput();
    if (g_pGetBattery) return g_pGetBattery(dwUserIndex, devType, pBatteryInformation);
    return ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI XInputGetKeystroke(DWORD dwUserIndex, DWORD dwReserved, XINPUT_KEYSTROKE* pKeystroke) {
    EnsureInit();
    (void)dwReserved;
    (void)pKeystroke;
    EnsureSystemXinput();
    if (g_pGetKeystroke) return g_pGetKeystroke(dwUserIndex, dwReserved, pKeystroke);
    return ERROR_EMPTY;
}

extern "C" DWORD WINAPI XInputGetDSoundAudioDeviceGuids(DWORD dwUserIndex, GUID* pDSoundRenderGuid, GUID* pDSoundCaptureGuid) {
    EnsureSystemXinput();
    if (g_pGetDSound) return g_pGetDSound(dwUserIndex, pDSoundRenderGuid, pDSoundCaptureGuid);
    return ERROR_DEVICE_NOT_CONNECTED;
}

// Hidden XInput 1.3 exports (ordinals 100..103)
extern "C" DWORD WINAPI XInputGetStateEx(DWORD dwUserIndex, XINPUT_STATE* pState) {
    return XInputGetState(dwUserIndex, pState);
}

extern "C" DWORD WINAPI XInputWaitForGuideButton(DWORD dwUserIndex, DWORD dwFlag, LPVOID pVoid) {
    (void)dwUserIndex; (void)dwFlag; (void)pVoid;
    return ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI XInputCancelGuideButtonWait(DWORD dwUserIndex) {
    (void)dwUserIndex;
    return ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI XInputPowerOffController(DWORD dwUserIndex) {
    (void)dwUserIndex;
    return ERROR_DEVICE_NOT_CONNECTED;
}

// ---------------------------------------------------------------------------
// DllMain
// ---------------------------------------------------------------------------
BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        break;
    case DLL_PROCESS_DETACH:
        if (g_ds) {
            g_ds->Stop();
            delete g_ds;
            g_ds = nullptr;
        }
        break;
    }
    return TRUE;
}
