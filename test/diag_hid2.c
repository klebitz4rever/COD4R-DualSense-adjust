// Enumerate HID devices to diagnose DualSense detection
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
    if (set == INVALID_HANDLE_VALUE) { wprintf(L"SetupDiGetClassDevs failed\n"); return 1; }

    SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &guid, i, &did); ++i) {
        DWORD req = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, NULL, 0, &req, NULL);
        if (!req) continue;
        BYTE* buf = (BYTE*)malloc(req);
        PSP_DEVICE_INTERFACE_DETAIL_DATA_W detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)buf;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &did, detail, req, &req, NULL)) { free(buf); continue; }

        HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) { DWORD e1 = GetLastError(); wprintf(L"  open1_err=%lu ", e1);
            // retry exclusive
            h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL); if (h == INVALID_HANDLE_VALUE) { DWORD e2 = GetLastError(); wprintf(L"open2_err=%lu ", e2); }
        }
        HIDD_ATTRIBUTES attr = { sizeof(attr) };
        USHORT vid = 0, pid = 0;
        BOOL ok = (h != INVALID_HANDLE_VALUE) && HidD_GetAttributes(h, &attr);
        if (ok) { vid = attr.VendorID; pid = attr.ProductID; }
        if (vid == 0x054C || vid == 0x045E || (h == INVALID_HANDLE_VALUE)) {
            wprintf(L"PATH %ls\n  open=%d vid=%04X pid=%04X\n", detail->DevicePath,
                    h != INVALID_HANDLE_VALUE, vid, pid);
            if (h != INVALID_HANDLE_VALUE) {
                PHIDP_PREPARSED_DATA pp = NULL;
                if (HidD_GetPreparsedData(h, &pp)) {
                    HIDP_CAPS caps = {0};
                    NTSTATUS st = HidP_GetCaps(pp, &caps);
                    wprintf(L"  usagePage=%04X usage=%04X in=%u out=%u status=0x%08lX\n",
                            caps.UsagePage, caps.Usage, caps.InputReportByteLength,
                            caps.OutputReportByteLength, (unsigned long)st);
                    HidD_FreePreparsedData(pp);
                }
                CloseHandle(h);
            }
        }
        free(buf);
    }
    SetupDiDestroyDeviceInfoList(set);
    return 0;
}

