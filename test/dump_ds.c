// Dump raw DualSense HID input reports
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
    SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
    HANDLE dev = INVALID_HANDLE_VALUE;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &guid, i, &did); ++i) {
        DWORD req = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, NULL, 0, &req, NULL);
        BYTE* buf = (BYTE*)malloc(req);
        PSP_DEVICE_INTERFACE_DETAIL_DATA_W d = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)buf;
        d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &did, d, req, &req, NULL)) { free(buf); continue; }
        HANDLE h = CreateFileW(d->DevicePath, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            HIDD_ATTRIBUTES a = { sizeof(a) };
            if (HidD_GetAttributes(h, &a) && a.VendorID == 0x054C &&
                (a.ProductID == 0x0CE6 || a.ProductID == 0x0DF2)) {
                dev = h;
                d->DevicePath[0] = 0;
                wprintf(L"opened %ls\n", d->DevicePath);
                break;
            }
            CloseHandle(h);
        }
        free(buf);
    }
    SetupDiDestroyDeviceInfoList(set);
    if (dev == INVALID_HANDLE_VALUE) { wprintf(L"no DualSense\n"); return 1; }

    BYTE buf[128];
    for (int r = 0; r < 5; ++r) {
        DWORD n = 0;
        if (!ReadFile(dev, buf, sizeof(buf), &n, NULL)) { wprintf(L"read failed %lu\n", GetLastError()); break; }
        wprintf(L"report %d len=%lu: ", r, n);
        for (DWORD i = 0; i < n && i < 20; ++i) wprintf(L"%02X ", buf[i]);
        wprintf(L"\n");
    }
    CloseHandle(dev);
    return 0;
}
