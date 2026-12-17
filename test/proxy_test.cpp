// Verifies the shipping xinput1_3.dll: build as h1_sp64_ship.exe so the proxy's
// process filter lets it initialize, then check passthrough + virtual DS4.
#include <windows.h>
#include <setupapi.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <cstdio>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

static int CountVirtualDs4() {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr,
                                       DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return -1;
    int count = 0;
    for (DWORD i = 0;; ++i) {
        SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &did)) break;
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &need, nullptr);
        if (!need) continue;
        auto* d = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)malloc(need);
        d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(set, &did, d, need, &need, nullptr)) {
            HANDLE h = CreateFileW(d->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                HIDD_ATTRIBUTES a = { sizeof(a) };
                if (HidD_GetAttributes(h, &a) && a.VendorID == 0x054C && a.ProductID == 0x09CC)
                    ++count;
                CloseHandle(h);
            }
        }
        free(d);
    }
    SetupDiDestroyDeviceInfoList(set);
    return count;
}

typedef struct _XINPUT_STATE {
    DWORD dwPacketNumber;
    struct {
        WORD wButtons;
        BYTE bLeftTrigger, bRightTrigger;
        SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY;
    } Gamepad;
} XINPUT_STATE;

int main() {
    printf("process: %ls\n", L"h1_sp64_ship.exe (test)");
    printf("virtual DS4 before load: %d\n", CountVirtualDs4());

    ULONGLONG t0 = GetTickCount64();
    HMODULE h = LoadLibraryW(L"xinput1_3.dll");
    ULONGLONG t1 = GetTickCount64();
    printf("LoadLibrary(xinput1_3.dll) = %p after %llu ms\n", (void*)h,
           (unsigned long long)(t1 - t0));
    if (!h) { printf("FAIL: cannot load proxy\n"); return 1; }

    auto getState = (DWORD(WINAPI*)(DWORD, XINPUT_STATE*))GetProcAddress(h, "XInputGetState");
    auto setState = (DWORD(WINAPI*)(DWORD, LPVOID))GetProcAddress(h, "XInputSetState");
    printf("exports: GetState=%p SetState=%p\n", (void*)getState, (void*)setState);

    XINPUT_STATE st = {};
    DWORD r = 0;
    if (getState) {
        r = getState(0, &st);
        printf("XInputGetState(0) -> %lu (1167 = no system XInput device, passthrough OK)\n", r);
    }
    if (setState) {
        struct { WORD l, r; } vib = { 0, 0 };
        printf("XInputSetState(0) -> %lu\n", setState(0, &vib));
    }

    printf("virtual DS4 after load: %d\n", CountVirtualDs4());

    // Let the bridge run for a few seconds so reports flow.
    Sleep(3000);
    printf("virtual DS4 after 3s: %d\n", CountVirtualDs4());
    return 0;
}
