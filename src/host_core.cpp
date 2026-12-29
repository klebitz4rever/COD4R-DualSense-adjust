// Bridge core: config, logging, DualSense threads, virtual DS4 pump.
#include "host_core.h"
#include "dsh.h"
#include "vigem_host.h"
#include <setupapi.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <cstdarg>
#include <cstdio>
#include <string>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

Config g_cfg;
static FILE* g_logFile = nullptr;
static bool g_logEnabled = false;
static bool g_consoleOut = false;
static std::mutex g_logMutex;
static LARGE_INTEGER g_qpcFreq = {};

std::wstring ExeDir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&ExeDir, &self);
    wchar_t path[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameW(self, path, (DWORD)(sizeof(path) / sizeof(path[0])));
    std::wstring full(path, n);
    size_t pos = full.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : full.substr(0, pos);
}

std::wstring PathJoin(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    wchar_t last = a[a.size() - 1];
    if (last == L'\\' || last == L'/') return a + b;
    return a + L"\\" + b;
}

ULONGLONG NowMs() {
    if (!g_qpcFreq.QuadPart) QueryPerformanceFrequency(&g_qpcFreq);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (ULONGLONG)((c.QuadPart * 1000ULL) / (ULONGLONG)g_qpcFreq.QuadPart);
}

static int ClampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

void LogInit(bool enable, const std::wstring& path) {
    if (g_logFile) return;  // already opened; keep the existing log contents
    g_logEnabled = enable;
    if (!enable) return;
    _wfopen_s(&g_logFile, path.c_str(), L"w");
    if (!g_logFile) g_logEnabled = false;
}

void LogSetConsole(bool on) { g_consoleOut = on; }

void HostCore::InitLogging(const std::wstring& dir) {
    dir_ = dir;
    std::wstring ini = PathJoin(dir, L"dualsense_ds4.ini");
    int log = (int)GetPrivateProfileIntW(L"General", L"Log", 0, ini.c_str());
    LogInit(log != 0, PathJoin(dir, L"dualsense_ds4.log"));
    wchar_t exe[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, exe, (DWORD)(sizeof(exe) / sizeof(exe[0])));
    Log("bootstrap: proc=%ls dir=%ls", exe, dir.c_str());
}

void Log(const char* fmt, ...) {
    char line[1024];
    SYSTEMTIME st;
    GetLocalTime(&st);
    int prefix = sprintf_s(line, sizeof(line), "[%02d:%02d:%02d.%03d] ",
                           st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list args;
    va_start(args, fmt);
    vsprintf_s(line + prefix, sizeof(line) - prefix, fmt, args);
    va_end(args);
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logEnabled && g_logFile) {
        fputs(line, g_logFile);
        fputc('\n', g_logFile);
        fflush(g_logFile);
    }
    if (g_consoleOut) {
        fputs(line, stdout);
        fputc('\n', stdout);
        fflush(stdout);
    }
}

static int ParseMode(const wchar_t* s) {
    if (!s) return 0;
    if (_wcsicmp(s, L"feedback") == 0) return 1;
    if (_wcsicmp(s, L"weapon") == 0) return 2;
    if (_wcsicmp(s, L"auto") == 0 || _wcsicmp(s, L"vibration") == 0) return 3;
    return 0;
}

static void LoadConfig(const std::wstring& path) {
    auto getInt = [&](const wchar_t* section, const wchar_t* key, int def) -> int {
        return (int)GetPrivateProfileIntW(section, key, def, path.c_str());
    };
    auto getStr = [&](const wchar_t* section, const wchar_t* key, const wchar_t* def,
                      wchar_t* buf, DWORD n) {
        GetPrivateProfileStringW(section, key, def, buf, n, path.c_str());
    };
    wchar_t buf[64];

    g_cfg.enable = getInt(L"General", L"Enable", 1) != 0;
    g_cfg.log = getInt(L"General", L"Log", 0) != 0;
    g_cfg.updateHz = getInt(L"General", L"UpdateHz", 0);
    if (g_cfg.updateHz < 0) g_cfg.updateHz = 0;
    if (g_cfg.updateHz > 1000) g_cfg.updateHz = 1000;

    getStr(L"VirtualPad", L"ProductId", L"09CC", buf, 64);
    unsigned long pid = wcstoul(buf, nullptr, 16);
    g_cfg.virtualPid = (USHORT)((pid == 0x05C4 || pid == 0x09CC) ? pid : 0x09CC);

    g_cfg.vibration = getInt(L"Vibration", L"Enable", 1) != 0;
    g_cfg.vibScale = getInt(L"Vibration", L"ScalePercent", 100);
    if (g_cfg.vibScale < 0) g_cfg.vibScale = 0;
    if (g_cfg.vibScale > 200) g_cfg.vibScale = 200;
    g_cfg.vibFreq = getInt(L"Vibration", L"FreqHz", 40);
    if (g_cfg.vibFreq < 20) g_cfg.vibFreq = 20;
    if (g_cfg.vibFreq > 300) g_cfg.vibFreq = 300;
    g_cfg.audioHaptics = getInt(L"Vibration", L"AudioHaptics", 1) != 0;

    g_cfg.lightbar = getInt(L"Lightbar", L"Enable", 1) != 0;
    g_cfg.lightR = getInt(L"Lightbar", L"Red", 0);
    g_cfg.lightG = getInt(L"Lightbar", L"Green", 200);
    g_cfg.lightB = getInt(L"Lightbar", L"Blue", 0);

    auto getHex = [&](const wchar_t* key, unsigned def) -> unsigned {
        wchar_t s[64] = {};
        GetPrivateProfileStringW(L"Health", key, L"", s, 64, path.c_str());
        if (!s[0]) return def;
        const wchar_t* p = s;
        while (*p == L' ' || *p == L'\t') ++p;
        const int base = (p[0] == L'0' && (p[1] == L'x' || p[1] == L'X')) ? 16 : 10;
        wchar_t* end = nullptr;
        const unsigned long v = wcstoul(p, &end, base);
        return end == p ? def : (unsigned)v;
    };
    auto getHealthColor = [&](const wchar_t* key, int def) -> int {
        return ClampInt(getInt(L"Health", key, def), 0, 255);
    };

    g_cfg.health = getInt(L"Health", L"Enable", 1) != 0;
    g_cfg.healthGlobalRva = (DWORD)getHex(L"GlobalOffset", 0x56DBA50);
    g_cfg.healthRva = (DWORD)getHex(L"HealthOffset", 0x184);
    g_cfg.healthMaxRva = (DWORD)getHex(L"MaxHealthOffset", 0x188);
    g_cfg.healthSampleMs = ClampInt(getInt(L"Health", L"SampleMs", 100), 20, 1000);
    g_cfg.healthAnimMs = ClampInt(getInt(L"Health", L"AnimMs", 50), 10, 250);
    g_cfg.healthFadeMs = ClampInt(getInt(L"Health", L"FadeMs", 250), 0, 2000);
    g_cfg.healthBreathPeriodMs =
        ClampInt(getInt(L"Health", L"BreathPeriodMs", 2000), 200, 10000);
    g_cfg.healthBreathMin = ClampInt(getInt(L"Health", L"BreathMin", 51), 0, 255);
    g_cfg.healthGreenFrom = ClampInt(getInt(L"Health", L"GreenFrom", 75), 0, 1000);
    g_cfg.healthYellowFrom = ClampInt(getInt(L"Health", L"YellowFrom", 50), 0, 1000);
    g_cfg.healthOrangeFrom = ClampInt(getInt(L"Health", L"OrangeFrom", 31), 0, 1000);
    g_cfg.healthRedFrom = ClampInt(getInt(L"Health", L"RedFrom", 2), 0, 1000);
    g_cfg.healthRedSteadyMs = ClampInt(getInt(L"Health", L"RedSteadyMs", 1000), 0, 10000);
    g_cfg.healthRedFlashCount = ClampInt(getInt(L"Health", L"RedFlashCount", 3), 0, 20);
    g_cfg.healthRedFlashOnMs = ClampInt(getInt(L"Health", L"RedFlashOnMs", 100), 10, 2000);
    g_cfg.healthRedFlashOffMs = ClampInt(getInt(L"Health", L"RedFlashOffMs", 100), 10, 2000);
    if (!(g_cfg.healthGreenFrom >= g_cfg.healthYellowFrom &&
          g_cfg.healthYellowFrom >= g_cfg.healthOrangeFrom &&
          g_cfg.healthOrangeFrom >= g_cfg.healthRedFrom)) {
        g_cfg.healthGreenFrom = 75;
        g_cfg.healthYellowFrom = 50;
        g_cfg.healthOrangeFrom = 31;
        g_cfg.healthRedFrom = 2;
    }
    g_cfg.healthFull.r = getHealthColor(L"FullR", 0);
    g_cfg.healthFull.g = getHealthColor(L"FullG", 255);
    g_cfg.healthFull.b = getHealthColor(L"FullB", 0);
    g_cfg.healthGreen.r = getHealthColor(L"GreenR", 0);
    g_cfg.healthGreen.g = getHealthColor(L"GreenG", 255);
    g_cfg.healthGreen.b = getHealthColor(L"GreenB", 0);
    g_cfg.healthYellow.r = getHealthColor(L"YellowR", 255);
    g_cfg.healthYellow.g = getHealthColor(L"YellowG", 255);
    g_cfg.healthYellow.b = getHealthColor(L"YellowB", 0);
    g_cfg.healthOrange.r = getHealthColor(L"OrangeR", 255);
    g_cfg.healthOrange.g = getHealthColor(L"OrangeG", 128);
    g_cfg.healthOrange.b = getHealthColor(L"OrangeB", 0);
    g_cfg.healthRed.r = getHealthColor(L"RedR", 255);
    g_cfg.healthRed.g = getHealthColor(L"RedG", 0);
    g_cfg.healthRed.b = getHealthColor(L"RedB", 0);

    g_cfg.trigger = getInt(L"AdaptiveTrigger", L"Enable", 1) != 0;
    getStr(L"AdaptiveTrigger", L"RightMode", L"weapon", buf, 64);
    g_cfg.rightMode = ParseMode(buf);
    g_cfg.rightStart = getInt(L"AdaptiveTrigger", L"RightStart", 15);
    g_cfg.rightEnd = getInt(L"AdaptiveTrigger", L"RightEnd", 100);
    g_cfg.rightStrength = getInt(L"AdaptiveTrigger", L"RightStrength", 230);
    g_cfg.rightFreq = getInt(L"AdaptiveTrigger", L"RightFreq", 10);
    getStr(L"AdaptiveTrigger", L"LeftMode", L"feedback", buf, 64);
    g_cfg.leftMode = ParseMode(buf);
    g_cfg.leftStart = getInt(L"AdaptiveTrigger", L"LeftStart", 15);
    g_cfg.leftEnd = getInt(L"AdaptiveTrigger", L"LeftEnd", 100);
    g_cfg.leftStrength = getInt(L"AdaptiveTrigger", L"LeftStrength", 240);
    g_cfg.leftFreq = getInt(L"AdaptiveTrigger", L"LeftFreq", 10);
    g_cfg.triggerGate = getInt(L"AdaptiveTrigger", L"TriggerGate", 0);
}

// Poll the HID stack until the virtual DS4 shows up (PnP enumeration is async).
static bool PollVirtualPad(USHORT pid, DWORD timeoutMs) {
    ULONGLONG deadline = NowMs() + timeoutMs;
    do {
        GUID guid;
        HidD_GetHidGuid(&guid);
        HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr,
                                           DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set != INVALID_HANDLE_VALUE) {
            bool found = false;
            for (DWORD i = 0; !found; ++i) {
                SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
                if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &did)) break;
                DWORD need = 0;
                SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &need, nullptr);
                if (!need) continue;
                auto* d = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)malloc(need);
                if (!d) continue;
                d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
                if (SetupDiGetDeviceInterfaceDetailW(set, &did, d, need, &need, nullptr)) {
                    HANDLE h = CreateFileW(d->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                           nullptr, OPEN_EXISTING, 0, nullptr);
                    if (h != INVALID_HANDLE_VALUE) {
                        HIDD_ATTRIBUTES a = { sizeof(a) };
                        if (HidD_GetAttributes(h, &a) && a.VendorID == 0x054C &&
                            a.ProductID == pid) {
                            found = true;
                        }
                        CloseHandle(h);
                    }
                }
                free(d);
            }
            SetupDiDestroyDeviceInfoList(set);
            if (found) return true;
        }
        Sleep(25);
    } while (NowMs() < deadline);
    return false;
}

// Called on the ViGEm notification thread; must stay quick.
static void OnGameOutput(BYTE largeMotor, BYTE smallMotor, Ds4LightbarColor color, void* user) {
    static std::atomic<unsigned> logged{0};
    if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
        Log("game output: large=%u small=%u lightbar=(%u,%u,%u)", largeMotor, smallMotor,
            color.r, color.g, color.b);
    }
    auto* pad = (DualSense*)user;
    if (pad) pad->SetVibration((WORD)(largeMotor * 257), (WORD)(smallMotor * 257));
}

bool HostCore::CreateVirtualPad(const std::wstring& dir) {
    dir_ = dir;
    LoadConfig(PathJoin(dir, L"dualsense_ds4.ini"));
    LogInit(g_cfg.log, PathJoin(dir, L"dualsense_ds4.log"));
    Log("health light: enabled=%d global=%#x hp=%#x max=%#x",
        (int)g_cfg.health, (unsigned)g_cfg.healthGlobalRva,
        (unsigned)g_cfg.healthRva, (unsigned)g_cfg.healthMaxRva);
    if (!g_cfg.enable) {
        Log("disabled by config");
        return false;
    }
    pad_ = new DualSense();
    vigem_ = new VirtualDs4();
    if (!vigem_->Start(g_cfg.virtualPid, OnGameOutput, pad_)) {
        Log("virtual DS4 failed: %s", vigem_->LastError());
        delete vigem_;
        vigem_ = nullptr;
        delete pad_;
        pad_ = nullptr;
        return false;
    }
    bool visible = PollVirtualPad(g_cfg.virtualPid, 1200);
    Log("virtual DS4 created (PID %04X), visible=%d", g_cfg.virtualPid, (int)visible);
    return true;
}

bool HostCore::StartDevices() {
    if (!pad_) return false;
    padReady_ = pad_->Start();
    pumpStop_ = false;
    pump_ = CreateThread(nullptr, 0, &HostCore::PumpThunk, this, 0, nullptr);
    return padReady_;
}

// Enumerates HID interfaces without keeping a handle open. Returns true only
// when a DualSense (or DualSense Edge) gamepad is currently present.
static bool DualSensePresent() {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr,
                                       DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    for (DWORD i = 0; !found; ++i) {
        SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &did)) break;
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &need, nullptr);
        if (!need) continue;
        auto* d = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)malloc(need);
        if (!d) continue;
        d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(set, &did, d, need, &need, nullptr)) {
            HANDLE h = CreateFileW(d->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                HIDD_ATTRIBUTES a = { sizeof(a) };
                if (HidD_GetAttributes(h, &a) && a.VendorID == 0x054C &&
                    (a.ProductID == 0x0CE6 || a.ProductID == 0x0DF2)) {
                    PHIDP_PREPARSED_DATA pp = nullptr;
                    HIDP_CAPS caps = {};
                    if (HidD_GetPreparsedData(h, &pp) && pp) {
                        if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS &&
                            caps.UsagePage == 0x01 && caps.Usage == 0x05 &&
                            caps.InputReportByteLength >= 64) {
                            found = true;
                        }
                        HidD_FreePreparsedData(pp);
                    }
                }
                CloseHandle(h);
            }
        }
        free(d);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

bool HostCore::Start() {
    if (supervisor_) return true;
    if (!stopEv_) stopEv_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    supervisor_ = CreateThread(nullptr, 0, &HostCore::SupervisorThunk, this, 0, nullptr);
    return supervisor_ != nullptr;
}

DWORD WINAPI HostCore::SupervisorThunk(LPVOID param) {
    static_cast<HostCore*>(param)->SupervisorLoop();
    return 0;
}

// Keeps the virtual pad in sync with the physical pad state: no DualSense,
// no virtual controller (so keyboard/mouse sessions never see a gamepad).
void HostCore::SupervisorLoop() {
    bool announcedWait = false;
    while (!stop_) {
        bool present = DualSensePresent();
        if (present && !virtualActive_.load()) {
            Log("DualSense detected -> creating virtual DS4");
            if (CreateVirtualPad(dir_) && StartDevices()) {
                virtualActive_ = true;
                announcedWait = false;
            } else {
                Log("bridge bring-up failed, retrying");
                Teardown();
            }
        } else if (!present && virtualActive_.load()) {
            Log("DualSense removed -> destroying virtual DS4");
            Teardown();
            announcedWait = false;
        } else if (!present && !announcedWait) {
            Log("no DualSense present, waiting (virtual pad stays hidden)");
            announcedWait = true;
        }
        DWORD wait = virtualActive_.load() ? 1000 : 1500;
        WaitForSingleObject(stopEv_, wait);
    }
    Teardown();
}

void HostCore::Teardown() {
    pumpStop_ = true;
    if (pump_) {
        WaitForSingleObject(pump_, 600);
        CloseHandle(pump_);
        pump_ = nullptr;
    }
    if (pad_) {
        pad_->SetVibration(0, 0);
        Sleep(80);
        pad_->Stop();
        totalReports_.fetch_add(pad_->ReportCount(), std::memory_order_relaxed);
        delete pad_;
        pad_ = nullptr;
    }
    if (vigem_) {
        totalNotifications_.fetch_add(vigem_->Notifications(), std::memory_order_relaxed);
        vigem_->Stop();
        delete vigem_;
        vigem_ = nullptr;
    }
    virtualActive_ = false;
}

void HostCore::Stop() {
    if (stop_.exchange(true)) return;
    if (stopEv_) SetEvent(stopEv_);
    if (supervisor_) {
        WaitForSingleObject(supervisor_, 3000);
        CloseHandle(supervisor_);
        supervisor_ = nullptr;
    }
    Teardown();
    if (stopEv_) {
        CloseHandle(stopEv_);
        stopEv_ = nullptr;
    }
}

unsigned HostCore::Reports() const {
    return totalReports_.load() + (pad_ ? pad_->ReportCount() : 0);
}
unsigned HostCore::Notifications() const {
    return totalNotifications_.load() + (vigem_ ? vigem_->Notifications() : 0);
}
unsigned HostCore::Updates() const { return updates_.load(std::memory_order_relaxed); }

DWORD WINAPI HostCore::PumpThunk(LPVOID param) {
    static_cast<HostCore*>(param)->PumpLoop();
    return 0;
}

void HostCore::PumpLoop() {
    const DWORD interval = g_cfg.updateHz > 0 ? (DWORD)(1000 / g_cfg.updateHz) : 0;
    ULONGLONG lastUpdate = 0;
    while (!stop_ && !pumpStop_) {
        const bool hasInput = pad_->WaitInput(8);
        const ULONGLONG now = NowMs();
        healthLight_.Tick(now, pad_);
        if (!hasInput) continue;
        if (interval && lastUpdate && now - lastUpdate < interval) continue;
        DsInput in;
        if (!pad_->CopyInput(in)) continue;
        Ds4Report report{};
        report.lx = in.lx;
        report.ly = in.ly;
        report.rx = in.rx;
        report.ry = in.ry;
        report.buttons = (USHORT)(in.btn0 | (in.btn1 << 8));
        report.special = (BYTE)(in.btn2 & 0x03);
        report.trigL = in.l2;
        report.trigR = in.r2;
        if (vigem_ && vigem_->Update(report)) {
            lastUpdate = now;
            updates_.fetch_add(1, std::memory_order_relaxed);
        }
    }
}
