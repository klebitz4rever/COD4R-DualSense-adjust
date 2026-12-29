// COD4R DualSense -> DS4 host: shared declarations.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <mutex>
#include <string>

struct Rgb {
    int r = 0, g = 0, b = 0;
};

struct Config {
    bool enable = true;
    bool log = false;
    int updateHz = 0;   // 0 = follow the pad report rate

    USHORT virtualPid = 0x09CC;   // 09CC = DualShock 4 v2, 05C4 = v1

    bool vibration = true;
    int vibScale = 100;           // 0-200
    int vibFreq = 40;             // Hz, audio haptics only
    bool audioHaptics = true;

    bool lightbar = true;
    int lightR = 0, lightG = 200, lightB = 0;

    // Health-driven lightbar ([Health])
    bool health = true;
    DWORD healthGlobalRva = 0x56DBA50;
    DWORD healthRva = 0x184;
    DWORD healthMaxRva = 0x188;
    int healthSampleMs = 100;
    int healthAnimMs = 50;
    int healthFadeMs = 250;
    int healthBreathPeriodMs = 2000;
    int healthBreathMin = 51;
    int healthGreenFrom = 75;
    int healthYellowFrom = 50;
    int healthOrangeFrom = 31;
    int healthRedFrom = 2;
    int healthRedSteadyMs = 1000;
    int healthRedFlashCount = 3;
    int healthRedFlashOnMs = 100;
    int healthRedFlashOffMs = 100;
    Rgb healthFull{0, 255, 0};
    Rgb healthGreen{0, 255, 0};
    Rgb healthYellow{255, 255, 0};
    Rgb healthOrange{255, 128, 0};
    Rgb healthRed{255, 0, 0};

    bool trigger = true;
    int rightMode = 2, rightStart = 15, rightEnd = 100, rightStrength = 230, rightFreq = 10;
    int leftMode = 1, leftStart = 15, leftEnd = 100, leftStrength = 240, leftFreq = 10;
    int triggerGate = 0;
};

extern Config g_cfg;

void LogInit(bool enable, const std::wstring& path);
void LogSetConsole(bool on);
void Log(const char* fmt, ...);
std::wstring ExeDir();
std::wstring PathJoin(const std::wstring& a, const std::wstring& b);
// Monotonic millisecond clock (QPC based; GetTickCount64 is too coarse at ~15.6 ms).
ULONGLONG NowMs();

// Latest DualSense report, already split into the fields the DS4 layout needs.
struct DsInput {
    BYTE lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    BYTE l2 = 0, r2 = 0;
    BYTE btn0 = 0x08;  // dpad + face buttons (DS4 byte 5 layout)
    BYTE btn1 = 0;     // shoulders + system (DS4 byte 6 layout)
    BYTE btn2 = 0;     // PS / touchpad (DS4 byte 7 layout)
};

class DualSense {
public:
    bool Start();
    void Stop();

    // 0..65535 per motor, matching the DS4 notification range.
    void SetVibration(WORD left, WORD right);
    void SetLightbar(BYTE r, BYTE g, BYTE b);

    // Waits up to ms for a fresh input report. Returns false on timeout.
    bool WaitInput(DWORD ms);
    bool CopyInput(DsInput& out);

    bool Connected() const { return connected_.load(std::memory_order_relaxed); }
    unsigned ReportCount() const { return reportCount_.load(std::memory_order_relaxed); }
    bool AudioActive() const { return audioActive_.load(std::memory_order_relaxed); }

private:
    static DWORD WINAPI ReaderThunk(LPVOID p);
    static DWORD WINAPI WriterThunk(LPVOID p);
    static DWORD WINAPI AudioThunk(LPVOID p);
    void ReaderLoop();
    void WriterLoop();
    void AudioLoop();

    HANDLE OpenDeviceLocked();
    void DisconnectLocked();
    bool SendReport();
    bool WriteRaw(const BYTE* data, DWORD len);

    std::mutex devMutex_;
    HANDLE device_ = INVALID_HANDLE_VALUE;
    HANDLE wake_ = nullptr;
    HANDLE stopEv_ = nullptr;
    HANDLE inputEv_ = nullptr;
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> started_{false};
    std::atomic<unsigned> reportCount_{0};
    std::atomic<bool> audioActive_{false};

    std::mutex inputMutex_;
    DsInput latest_{};
    bool hasInput_ = false;

    std::atomic<WORD> rumbleLeft_{0};
    std::atomic<WORD> rumbleRight_{0};
    std::atomic<BYTE> lbR_{0}, lbG_{200}, lbB_{0};

    DWORD outReportLen_ = 48;
    bool featureProbed_ = false;
};
