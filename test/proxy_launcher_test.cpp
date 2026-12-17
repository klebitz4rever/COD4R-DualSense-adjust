// Simulates the real launch chain: h1-mod.exe loads the proxy DLL first, then
// maps the game image (h1_sp64_ship.exe) later, exactly like the launcher does.
#include <windows.h>
#include <setupapi.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <cstdio>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

static int CountDs4() {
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

int main() {
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    printf("launcher process: %ls\n", self);
    printf("virtual DS4 at start: %d\n", CountDs4());

    HMODULE proxy = LoadLibraryW(L"xinput1_3.dll");
    printf("proxy loaded: %p\n", (void*)proxy);
    printf("game image present right after load: %d\n",
           GetModuleHandleW(L"h1_sp64_ship.exe") != nullptr);

    // Sit in the "launcher menu" for a while: the bridge must NOT start yet.
    Sleep(1500);
    printf("virtual DS4 before game image: %d (expect 0)\n", CountDs4());

    HMODULE game = LoadLibraryW(L"h1_sp64_ship.exe");
    printf("game image mapped: %p\n", (void*)game);

    for (int i = 1; i <= 6; ++i) {
        Sleep(500);
        printf("  +%d ms -> virtual DS4: %d\n", i * 500, CountDs4());
    }
    Sleep(800);
    return 0;
}
