// Standalone DualSense vibration test: sends report 0x02 with full motor power.
#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>
#include <stdio.h>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

int wmain(void) {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    HANDLE dev = INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &guid, i, &did); ++i) {
        DWORD req = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, NULL, 0, &req, NULL);
        BYTE* b = (BYTE*)malloc(req);
        PSP_DEVICE_INTERFACE_DETAIL_DATA_W d = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)b;
        d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &did, d, req, &req, NULL)) { free(b); continue; }
        HANDLE h = CreateFileW(d->DevicePath, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            HIDD_ATTRIBUTES a = { sizeof(a) };
            if (HidD_GetAttributes(h, &a) && a.VendorID == 0x054C &&
                (a.ProductID == 0x0CE6 || a.ProductID == 0x0DF2)) {
                wprintf(L"opened: %ls\n", d->DevicePath);
                dev = h;
                free(b);
                break;
            }
            CloseHandle(h);
        }
        free(b);
    }
    SetupDiDestroyDeviceInfoList(set);
    if (dev == INVALID_HANDLE_VALUE) { wprintf(L"no DualSense\n"); return 1; }

    BYTE rep[48] = {0};
    rep[0] = 0x02;  // report id
    rep[1] = 0x01;  // valid_flag0: compatible vibration
    rep[2] = 0x40;  // valid_flag1: attenuation enable
    rep[3] = 255;   // motor right
    rep[4] = 255;   // motor left
    wprintf(L"vibrating 3s...\n");
    for (int i = 0; i < 180; ++i) {
        DWORD written = 0; if (!WriteFile(dev, rep, sizeof(rep), &written, NULL) || written != sizeof(rep)) { wprintf(L"WriteFile failed: %lu written=%lu\n", GetLastError(), written); break; }
        Sleep(16);
    }
    BYTE off[48] = {0};
    off[0] = 0x02; off[1] = 0x01; off[2] = 0x40;
    DWORD w2 = 0; WriteFile(dev, off, sizeof(off), &w2, NULL);
    CloseHandle(dev);
    wprintf(L"done\n");
    return 0;
}

