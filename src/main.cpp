// Standalone host build, mainly for selftest/diagnostics.
// The shipping patch is xinput1_3.dll (see xinput_proxy.cpp).
#include "host_core.h"
#include "dsh.h"
#include <cstdio>
#include <cwchar>

static std::atomic<bool> g_stop{false};
static HANDLE g_stopEvent = nullptr;

static BOOL WINAPI ConsoleHandler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        g_stop = true;
        if (g_stopEvent) SetEvent(g_stopEvent);
        return TRUE;
    }
    return FALSE;
}

int wmain(int argc, wchar_t** argv) {
    bool selftest = false;
    int seconds = 10;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--selftest") == 0) selftest = true;
        else if (wcsncmp(argv[i], L"--seconds=", 10) == 0) {
            int s = _wtoi(argv[i] + 10);
            if (s > 0) seconds = s;
        }
    }

    LogSetConsole(true);
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(ConsoleHandler, TRUE);

    HostCore core;
    core.InitLogging(ExeDir());
    if (!core.Start()) {
        printf("Cannot start bridge supervisor\n");
        return 2;
    }
    printf("Bridge ready. Virtual DualShock 4 appears only while a DualSense is connected.\n");
    printf("Press Ctrl+C to quit.\n");
    fflush(stdout);

    if (selftest) {
        for (int i = 0; i < seconds * 10 && !g_stop; ++i) Sleep(100);
        g_stop = true;
    }
    while (!g_stop) {
        if (WaitForSingleObject(g_stopEvent, 500) == WAIT_OBJECT_0) break;
    }

    printf("Shutting down...\n");
    core.Stop();
    printf("selftest summary: dualsense reports=%u, DS4 output notifications=%u, input updates=%u\n",
           core.Reports(), core.Notifications(), core.Updates());
    return 0;
}
