// ============================================================================
//  trigger_test.exe - standalone DualSense adaptive-trigger probe
//
//  Sends raw trigger effects (same bytes as https://ds.evua.cc/) so the feel
//  can be verified without launching the game.  USB only.
//
//  Usage:
//    trigger_test.exe                 left feedback 15/240 + right weapon 15-100/230, 10s
//    trigger_test.exe off             clear both trigger effects
//    trigger_test.exe left  feedback 15 240
//    trigger_test.exe right weapon   15 100 230
//    trigger_test.exe both  auto     20 255 10        (start strength freq)
//    [seconds] can be appended to keep the effect applied (default 10)
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

static const USHORT DS_VID      = 0x054C;
static const USHORT DS_PID      = 0x0CE6;
static const USHORT DS_EDGE_PID = 0x0DF2;

static void BuildEffect(BYTE* dst, const char* mode, int a, int b, int c, int freq) {
    memset(dst, 0, 11);
    if (!_stricmp(mode, "feedback")) {
        dst[0] = 0x01;
        dst[1] = (BYTE)a;   // start
        dst[2] = (BYTE)b;   // strength
    } else if (!_stricmp(mode, "weapon")) {
        if (c <= a) c = a + 1;
        dst[0] = 0x02;
        dst[1] = (BYTE)a;   // start
        dst[2] = (BYTE)c;   // end
        dst[3] = (BYTE)b;   // strength
    } else if (!_stricmp(mode, "auto")) {
        dst[0] = 0x06;
        dst[1] = (BYTE)freq;
        dst[2] = (BYTE)b;   // strength
        dst[3] = (BYTE)a;   // start
    } else {
        dst[0] = 0x00;      // off
    }
}

static HANDLE OpenDualSense(USHORT* outLen) {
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
        if (!req) continue;
        std::vector<BYTE> buf(req);
        auto* detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &did, detail, req, &req, nullptr)) continue;

        HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES attr = {};
        attr.Size = sizeof(attr);
        bool match = HidD_GetAttributes(h, &attr) && attr.VendorID == DS_VID &&
                     (attr.ProductID == DS_PID || attr.ProductID == DS_EDGE_PID);
        if (!match) { CloseHandle(h); continue; }
        PHIDP_PREPARSED_DATA pp = nullptr;
        HIDP_CAPS caps = {};
        if (!HidD_GetPreparsedData(h, &pp)) { CloseHandle(h); continue; }
        NTSTATUS st = HidP_GetCaps(pp, &caps);
        HidD_FreePreparsedData(pp);
        if (st != HIDP_STATUS_SUCCESS || caps.UsagePage != 0x01 || caps.Usage != 0x05 ||
            caps.OutputReportByteLength < 48) {
            CloseHandle(h);
            continue;
        }
        *outLen = caps.OutputReportByteLength;
        wprintf(L"device: %ls\n", detail->DevicePath);
        found = h;
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

static bool Send(HANDLE dev, BYTE* rep, DWORD len) {
    if (HidD_SetOutputReport(dev, rep, len)) return true;
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    BOOL ok = WriteFile(dev, rep, len, nullptr, &ov);
    bool sent = false;
    if (ok) {
        sent = true;
    } else if (GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, 100) == WAIT_OBJECT_0) {
            DWORD n = 0;
            sent = GetOverlappedResult(dev, &ov, &n, FALSE) && n == len;
        } else {
            CancelIoEx(dev, &ov);
        }
    }
    CloseHandle(ov.hEvent);
    return sent;
}

int main(int argc, char** argv) {
    USHORT outLen = 48;
    HANDLE dev = OpenDualSense(&outLen);
    if (dev == INVALID_HANDLE_VALUE) {
        printf("DualSense (USB HID) not found.\n");
        return 1;
    }
    if (outLen < 48) outLen = 48;
    if (outLen > 64) outLen = 64;

    BYTE rep[64] = {};
    rep[0] = 0x02;
    rep[1] = 0x01 | 0x04 | 0x08;  // compatible rumble + both trigger effects
    rep[2] = 0x40;                // vibration attenuation enable

    auto sendBoth = [&](const char* lmode, int la, int lb, int lc, int lf,
                        const char* rmode, int ra, int rb, int rc, int rf) {
        BuildEffect(&rep[11], rmode, ra, rb, rc, rf);   // right trigger
        BuildEffect(&rep[22], lmode, la, lb, lc, lf);   // left trigger
        return Send(dev, rep, outLen);
    };

    auto clear = [&]() {
        for (int i = 0; i < (int)outLen; ++i) rep[i] = 0;
        rep[0] = 0x02;
        rep[1] = 0x01 | 0x04 | 0x08;
        rep[2] = 0x40;
        BuildEffect(&rep[11], "off", 0, 0, 0, 0);
        BuildEffect(&rep[22], "off", 0, 0, 0, 0);
        Send(dev, rep, outLen);
    };

    int seconds = 10;
    if (argc >= 2 && !_stricmp(argv[1], "off")) {
        clear();
        printf("trigger effects cleared\n");
        CloseHandle(dev);
        return 0;
    }
    if (argc >= 2 && !_stricmp(argv[1], "left")) {
        const char* mode = argc >= 3 ? argv[2] : "feedback";
        int a = argc >= 4 ? atoi(argv[3]) : 15;
        int b = argc >= 5 ? atoi(argv[4]) : 240;
        int c = argc >= 6 ? atoi(argv[5]) : 100;
        int f = argc >= 7 ? atoi(argv[6]) : 10;
        if (argc >= 8) seconds = atoi(argv[7]);
        printf("left=%s start=%d strength=%d end=%d freq=%d\n", mode, a, b, c, f);
        sendBoth(mode, a, b, c, f, "off", 0, 0, 0, 0);
    } else if (argc >= 2 && !_stricmp(argv[1], "right")) {
        const char* mode = argc >= 3 ? argv[2] : "weapon";
        int a = argc >= 4 ? atoi(argv[3]) : 15;
        int b = argc >= 5 ? atoi(argv[4]) : 230;
        int c = argc >= 6 ? atoi(argv[5]) : 100;
        int f = argc >= 7 ? atoi(argv[6]) : 10;
        if (argc >= 8) seconds = atoi(argv[7]);
        printf("right=%s start=%d strength=%d end=%d freq=%d\n", mode, a, b, c, f);
        sendBoth("off", 0, 0, 0, 0, mode, a, b, c, f);
    } else if (argc >= 2 && !_stricmp(argv[1], "both")) {
        const char* mode = argc >= 3 ? argv[2] : "weapon";
        int a = argc >= 4 ? atoi(argv[3]) : 15;
        int b = argc >= 5 ? atoi(argv[4]) : 230;
        int c = argc >= 6 ? atoi(argv[5]) : 100;
        int f = argc >= 7 ? atoi(argv[6]) : 10;
        if (argc >= 8) seconds = atoi(argv[7]);
        printf("both=%s start=%d strength=%d end=%d freq=%d\n", mode, a, b, c, f);
        sendBoth(mode, a, b, c, f, mode, a, b, c, f);
    } else {
        printf("default: L2 feedback 15/240, R2 weapon 15-100/230, %d s\n", seconds);
        sendBoth("feedback", 15, 240, 100, 10, "weapon", 15, 230, 100, 10);
    }
    printf("keep the effect for %d seconds (Ctrl+C to stop early)\n", seconds);
    Sleep((DWORD)seconds * 1000);
    clear();
    printf("done\n");
    CloseHandle(dev);
    return 0;
}
