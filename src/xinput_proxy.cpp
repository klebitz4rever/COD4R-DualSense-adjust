// xinput1_3.dll proxy for COD4R.
//
// Only job on the XInput side: forward every call to the real system
// xinput1_3.dll unchanged, so XInput behaves exactly as if the patch were not
// installed (and stays out of the way while the game uses its native PS4 path).
//
// Its second job is to host the bridge: as soon as the game process loads this
// DLL, a virtual DualShock 4 is created and the DualSense is forwarded to it.
// No IAT patching, no code injection, no game file modification.
#include "host_core.h"
#include "dsh.h"
#include <mutex>
#include <cstdio>

// ---- minimal XInput ABI (avoid including XInput.h in a DLL that exports it) --
typedef struct _XINPUT_GAMEPAD {
    WORD wButtons;
    BYTE bLeftTrigger;
    BYTE bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
} XINPUT_GAMEPAD;

typedef struct _XINPUT_STATE {
    DWORD dwPacketNumber;
    XINPUT_GAMEPAD Gamepad;
} XINPUT_STATE;

typedef struct _XINPUT_VIBRATION {
    WORD wLeftMotorSpeed;
    WORD wRightMotorSpeed;
} XINPUT_VIBRATION;

typedef struct _XINPUT_CAPABILITIES {
    BYTE Type;
    BYTE SubType;
    WORD Flags;
    XINPUT_GAMEPAD Gamepad;
    XINPUT_VIBRATION Vibration;
} XINPUT_CAPABILITIES;

typedef struct _XINPUT_BATTERY_INFORMATION {
    BYTE BatteryType;
    BYTE BatteryLevel;
} XINPUT_BATTERY_INFORMATION;

typedef struct _XINPUT_KEYSTROKE {
    WORD VirtualKey;
    WCHAR Unicode;
    WORD Flags;
    BYTE UserIndex;
    BYTE HidCode;
} XINPUT_KEYSTROKE;

typedef DWORD(WINAPI* PFN_GetState)(DWORD, XINPUT_STATE*);
typedef DWORD(WINAPI* PFN_SetState)(DWORD, XINPUT_VIBRATION*);
typedef DWORD(WINAPI* PFN_GetCaps)(DWORD, DWORD, XINPUT_CAPABILITIES*);
typedef VOID(WINAPI* PFN_Enable)(BOOL);
typedef DWORD(WINAPI* PFN_GetBattery)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION*);
typedef DWORD(WINAPI* PFN_GetKeystroke)(DWORD, DWORD, XINPUT_KEYSTROKE*);
typedef DWORD(WINAPI* PFN_GetDSound)(DWORD, GUID*, GUID*);
typedef DWORD(WINAPI* PFN_WaitForGuideButton)(DWORD, DWORD, LPVOID);
typedef DWORD(WINAPI* PFN_CancelGuideButtonWait)(DWORD);
typedef DWORD(WINAPI* PFN_PowerOffController)(DWORD);

#ifndef ERROR_DEVICE_NOT_CONNECTED
#define ERROR_DEVICE_NOT_CONNECTED 1167L
#endif
#ifndef ERROR_EMPTY
#define ERROR_EMPTY 4306L
#endif

static HMODULE g_sysXinput = nullptr;
static PFN_GetState g_pGetState = nullptr;
static PFN_GetState g_pGetStateEx = nullptr;
static PFN_SetState g_pSetState = nullptr;
static PFN_GetCaps g_pGetCaps = nullptr;
static PFN_Enable g_pEnable = nullptr;
static PFN_GetBattery g_pGetBattery = nullptr;
static PFN_GetKeystroke g_pGetKeystroke = nullptr;
static PFN_GetDSound g_pGetDSound = nullptr;
static PFN_WaitForGuideButton g_pWaitForGuideButton = nullptr;
static PFN_CancelGuideButtonWait g_pCancelGuideButtonWait = nullptr;
static PFN_PowerOffController g_pPowerOffController = nullptr;

static void EnsureSystemXinput() {
    static std::once_flag once;
    std::call_once(once, [] {
        wchar_t path[MAX_PATH] = {};
        UINT n = GetSystemDirectoryW(path, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) return;
        wcscat_s(path, MAX_PATH, L"\\xinput1_3.dll");
        g_sysXinput = LoadLibraryW(path);
        if (!g_sysXinput) return;
        g_pGetState = (PFN_GetState)GetProcAddress(g_sysXinput, "XInputGetState");
        g_pGetStateEx = (PFN_GetState)GetProcAddress(g_sysXinput, MAKEINTRESOURCEA(100));
        g_pSetState = (PFN_SetState)GetProcAddress(g_sysXinput, "XInputSetState");
        g_pGetCaps = (PFN_GetCaps)GetProcAddress(g_sysXinput, "XInputGetCapabilities");
        g_pEnable = (PFN_Enable)GetProcAddress(g_sysXinput, "XInputEnable");
        g_pGetBattery =
            (PFN_GetBattery)GetProcAddress(g_sysXinput, "XInputGetBatteryInformation");
        g_pGetKeystroke = (PFN_GetKeystroke)GetProcAddress(g_sysXinput, "XInputGetKeystroke");
        g_pGetDSound = (PFN_GetDSound)GetProcAddress(g_sysXinput, "XInputGetDSoundAudioDeviceGuids");
        g_pWaitForGuideButton = (PFN_WaitForGuideButton)GetProcAddress(
            g_sysXinput, MAKEINTRESOURCEA(101));
        g_pCancelGuideButtonWait = (PFN_CancelGuideButtonWait)GetProcAddress(
            g_sysXinput, MAKEINTRESOURCEA(102));
        g_pPowerOffController = (PFN_PowerOffController)GetProcAddress(
            g_sysXinput, MAKEINTRESOURCEA(103));
    });
}

extern "C" {

DWORD WINAPI XInputGetState(DWORD dwUserIndex, XINPUT_STATE* pState) {
    EnsureSystemXinput();
    return g_pGetState ? g_pGetState(dwUserIndex, pState) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputSetState(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration) {
    EnsureSystemXinput();
    return g_pSetState ? g_pSetState(dwUserIndex, pVibration) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputGetCapabilities(DWORD dwUserIndex, DWORD dwFlags,
                                   XINPUT_CAPABILITIES* pCapabilities) {
    EnsureSystemXinput();
    return g_pGetCaps ? g_pGetCaps(dwUserIndex, dwFlags, pCapabilities)
                      : ERROR_DEVICE_NOT_CONNECTED;
}

void WINAPI XInputEnable(BOOL enable) {
    EnsureSystemXinput();
    if (g_pEnable) g_pEnable(enable);
}

DWORD WINAPI XInputGetBatteryInformation(DWORD dwUserIndex, BYTE devType,
                                         XINPUT_BATTERY_INFORMATION* pBatteryInformation) {
    EnsureSystemXinput();
    return g_pGetBattery ? g_pGetBattery(dwUserIndex, devType, pBatteryInformation)
                         : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputGetKeystroke(DWORD dwUserIndex, DWORD dwReserved,
                                XINPUT_KEYSTROKE* pKeystroke) {
    EnsureSystemXinput();
    return g_pGetKeystroke ? g_pGetKeystroke(dwUserIndex, dwReserved, pKeystroke) : ERROR_EMPTY;
}

DWORD WINAPI XInputGetDSoundAudioDeviceGuids(DWORD dwUserIndex, GUID* pDSoundRenderGuid,
                                             GUID* pDSoundCaptureGuid) {
    EnsureSystemXinput();
    return g_pGetDSound ? g_pGetDSound(dwUserIndex, pDSoundRenderGuid, pDSoundCaptureGuid)
                        : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputGetStateEx(DWORD dwUserIndex, XINPUT_STATE* pState) {
    EnsureSystemXinput();
    if (g_pGetStateEx) return g_pGetStateEx(dwUserIndex, pState);
    return g_pGetState ? g_pGetState(dwUserIndex, pState) : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputWaitForGuideButton(DWORD dwUserIndex, DWORD dwFlag, LPVOID pVoid) {
    EnsureSystemXinput();
    return g_pWaitForGuideButton ? g_pWaitForGuideButton(dwUserIndex, dwFlag, pVoid)
                                 : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputCancelGuideButtonWait(DWORD dwUserIndex) {
    EnsureSystemXinput();
    return g_pCancelGuideButtonWait ? g_pCancelGuideButtonWait(dwUserIndex)
                                    : ERROR_DEVICE_NOT_CONNECTED;
}

DWORD WINAPI XInputPowerOffController(DWORD dwUserIndex) {
    EnsureSystemXinput();
    return g_pPowerOffController ? g_pPowerOffController(dwUserIndex)
                                 : ERROR_DEVICE_NOT_CONNECTED;
}

}  // extern "C"

// ---------------------------------------------------------------------------
// Bridge host
// ---------------------------------------------------------------------------

static HostCore* g_core = nullptr;
static std::atomic<bool> g_shutdown{false};

static std::wstring BaseModuleName() {
    wchar_t path[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameW(nullptr, path, (DWORD)(sizeof(path) / sizeof(path[0])));
    if (!n) return std::wstring();
    const wchar_t* name = wcsrchr(path, L'\\');
    return std::wstring(name ? name + 1 : path);
}

// h1-mod maps h1_sp64_ship.exe / h1_mp64_ship.exe into its own process, so on a
// launcher-driven start the game image appears as a loaded module rather than as
// the process itself. When the game is started directly, the main module name
// matches instead.
static bool GameImagePresent() {
    return GetModuleHandleW(L"h1_sp64_ship.exe") != nullptr ||
           GetModuleHandleW(L"h1_mp64_ship.exe") != nullptr ||
           // Fallback used by the old patch too: once the game brings up its
           // D3D11 renderer the game image is definitely resident, even if the
           // mapper registered it under a different module name.
           GetModuleHandleW(L"d3d11.dll") != nullptr;
}

static bool IsH1Process() {
    std::wstring name = BaseModuleName();
    return name.size() >= 2 && _wcsnicmp(name.c_str(), L"h1", 2) == 0;
}

// h1_sp64_ship.exe / h1_mp64_ship.exe started directly: the process itself is
// the game, so no need to wait for a mapped image.
static bool IsGameExe() {
    std::wstring name = BaseModuleName();
    return name.size() > 8 && _wcsnicmp(name.c_str(), L"h1_", 3) == 0 &&
           wcsstr(name.c_str(), L"_ship") != nullptr;
}

static DWORD WINAPI BootstrapThread(LPVOID) {
    bool immediate = IsGameExe() || GameImagePresent();
    if (!immediate && !IsH1Process()) return 0;  // unrelated process

    // Let DllMain return and release the loader lock before touching ViGEm/COM.
    Sleep(100);
    HostCore* core = new HostCore();
    core->InitLogging(ExeDir());

    // Wait for the launcher to map the game image (user may sit in the h1-mod
    // menu for a while). Only then create the virtual pad, so it exists before
    // the game enumerates HID devices.
    int waited = 0;
    if (!immediate) {
        while (!g_shutdown && !GameImagePresent()) {
            Sleep(100);
            waited += 100;
            if (waited % 10000 == 0) Log("waiting for game image (%d s)", waited / 1000);
        }
    }
    if (g_shutdown) {
        delete core;
        return 0;
    }
    Log("starting bridge (mode=%s, waited=%d ms)",
        immediate ? "game process" : "launcher mapped image", waited);

    g_core = core;
    if (!core->Start()) {
        Log("bridge supervisor failed to start");
        delete core;
        g_core = nullptr;
        return 0;
    }
    Log("bridge supervisor running");
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        // Never do real work (COM, IOCTL, waits) under the loader lock: the
        // launcher may map the game image later, so bootstrap runs on a thread.
        CreateThread(nullptr, 0, BootstrapThread, nullptr, 0, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_shutdown = true;
        if (g_core) {
            g_core->Stop();
            delete g_core;
            g_core = nullptr;
        }
        if (g_sysXinput) {
            FreeLibrary(g_sysXinput);
            g_sysXinput = nullptr;
        }
    }
    return TRUE;
}
