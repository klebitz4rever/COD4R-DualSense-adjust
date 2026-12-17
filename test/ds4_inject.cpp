// Test helper: act like the game by writing a DS4 output report to the virtual pad.
#include <windows.h>
#include <setupapi.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <cstdio>
#include <string>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

static std::wstring Find(unsigned short vid, unsigned short pid) {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr,
                                       DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    std::wstring found;
    for (DWORD i = 0;; ++i) {
        SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &did)) break;
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &need, nullptr);
        if (!need) continue;
        auto* d = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)malloc(need);
        d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &did, d, need, &need, nullptr)) { free(d); continue; }
        HANDLE h = CreateFileW(d->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            HIDD_ATTRIBUTES a = { sizeof(a) };
            if (HidD_GetAttributes(h, &a) && a.VendorID == vid && a.ProductID == pid) {
                found = d->DevicePath;
            }
            CloseHandle(h);
        }
        free(d);
        if (!found.empty()) break;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

int main(int argc, char** argv) {
    unsigned short pid = (argc > 1) ? (unsigned short)strtoul(argv[1], nullptr, 16) : 0x09CC;
    std::wstring path = Find(0x054C, pid);
    if (path.empty()) { printf("virtual DS4 054C:%04X not found\n", pid); return 1; }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { printf("open failed %lu\n", GetLastError()); return 1; }

    BYTE out[32] = {};
    out[0] = 0x05;
    out[1] = 0xFF;
    out[4] = 0x33;  // small motor
    out[5] = 0x99;  // large motor
    out[6] = 0x00; out[7] = 0xC8; out[8] = 0x00;
    DWORD written = 0;
    printf("send rumble large=0x99 small=0x33: ok=%d\n",
           WriteFile(h, out, sizeof(out), &written, nullptr));
    Sleep(1500);

    memset(out, 0, sizeof(out));
    out[0] = 0x05;
    out[1] = 0xFF;
    printf("send rumble stop: ok=%d\n", WriteFile(h, out, sizeof(out), &written, nullptr));
    Sleep(300);
    CloseHandle(h);
    return 0;
}
