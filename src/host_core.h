// Bridge core shared by the standalone host EXE and the xinput1_3.dll proxy.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <atomic>
#include <string>
#include "health.h"

class DualSense;
class VirtualDs4;

class HostCore {
public:
    // Opens the log early (before the game image is mapped) so bootstrap
    // failures are visible. Idempotent.
    void InitLogging(const std::wstring& dir);

    // Starts the supervisor: the virtual DS4 exists only while a DualSense is
    // actually plugged in. Hotplug is handled at runtime.
    bool Start();

    // Loads config from <dir>\dualsense_ds4.ini and creates the virtual DS4.
    // Safe to call from DllMain: only LoadLibrary + ViGEm IOCTL, no COM.
    bool CreateVirtualPad(const std::wstring& dir);

    // Starts DualSense HID threads and the input pump. Call outside DllMain.
    bool StartDevices();

    void Stop();

    bool PadReady() const { return padReady_; }
    bool PadActive() const { return virtualActive_.load(); }
    unsigned Reports() const;
    unsigned Notifications() const;
    unsigned Updates() const;

private:
    static DWORD WINAPI SupervisorThunk(LPVOID param);
    static DWORD WINAPI PumpThunk(LPVOID param);
    void SupervisorLoop();
    void Teardown();
    void PumpLoop();

    DualSense* pad_ = nullptr;
    VirtualDs4* vigem_ = nullptr;
    HANDLE pump_ = nullptr;
    HANDLE supervisor_ = nullptr;
    HANDLE stopEv_ = nullptr;
    std::atomic<bool> stop_{false};
    std::atomic<bool> pumpStop_{false};
    std::atomic<bool> virtualActive_{false};
    std::atomic<unsigned> updates_{0};
    std::atomic<unsigned> totalReports_{0};
    std::atomic<unsigned> totalNotifications_{0};
    bool padReady_ = false;
    std::wstring dir_;
    HealthLight healthLight_;
};
