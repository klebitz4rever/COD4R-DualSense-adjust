// Round-trip check: push a known DS4_REPORT and read back the raw HID report,
// verifying the byte layout the game's PS4 parser will see.
#include <windows.h>
#include <setupapi.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <cstdio>
#include <string>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

typedef PVOID PVIGEM_CLIENT;
typedef PVOID PVIGEM_TARGET;
typedef ULONG VIGEM_ERROR;
static const VIGEM_ERROR VIGEM_OK = 0x20000000UL;

typedef struct _DS4_REPORT {
    BYTE lx, ly, rx, ry;
    USHORT buttons;
    BYTE special;
    BYTE trigL, trigR;
} DS4_REPORT;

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
            if (HidD_GetAttributes(h, &a) && a.VendorID == vid && a.ProductID == pid) found = d->DevicePath;
            CloseHandle(h);
        }
        free(d);
        if (!found.empty()) break;
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

int main() {
    HMODULE m = LoadLibraryW(L"vigemclient.dll");
    auto alloc = (PVIGEM_CLIENT(*)())GetProcAddress(m, "vigem_alloc");
    auto connect = (VIGEM_ERROR(*)(PVIGEM_CLIENT))GetProcAddress(m, "vigem_connect");
    auto disconnect = (void(*)(PVIGEM_CLIENT))GetProcAddress(m, "vigem_disconnect");
    auto vfree = (void(*)(PVIGEM_CLIENT))GetProcAddress(m, "vigem_free");
    auto ds4alloc = (PVIGEM_TARGET(*)())GetProcAddress(m, "vigem_target_ds4_alloc");
    auto add = (VIGEM_ERROR(*)(PVIGEM_CLIENT, PVIGEM_TARGET))GetProcAddress(m, "vigem_target_add");
    auto remove = (VIGEM_ERROR(*)(PVIGEM_CLIENT, PVIGEM_TARGET))GetProcAddress(m, "vigem_target_remove");
    auto tfree = (void(*)(PVIGEM_TARGET))GetProcAddress(m, "vigem_target_free");
    auto update = (VIGEM_ERROR(*)(PVIGEM_CLIENT, PVIGEM_TARGET, DS4_REPORT))
                      GetProcAddress(m, "vigem_target_ds4_update");
    auto setPid = (void(*)(PVIGEM_TARGET, USHORT))GetProcAddress(m, "vigem_target_set_pid");

    PVIGEM_CLIENT c = alloc();
    if (connect(c) != VIGEM_OK) { printf("connect failed\n"); return 1; }
    PVIGEM_TARGET t = ds4alloc();
    setPid(t, 0x09CC);
    if (add(c, t) != VIGEM_OK) { printf("add failed\n"); return 1; }
    Sleep(900);

    DS4_REPORT r = {};
    r.lx = 0x11; r.ly = 0x22; r.rx = 0x33; r.ry = 0x44;
    r.buttons = 0xFFA8;   // dpad neutral + cross + triangle; all shoulders/system
    r.special = 0x03;     // PS + touchpad
    r.trigL = 0x55;
    r.trigR = 0xAA;
    for (int i = 0; i < 20; ++i) { update(c, t, r); Sleep(5); }

    std::wstring path = Find(0x054C, 0x09CC);
    if (path.empty()) { printf("virtual DS4 not found\n"); return 1; }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) { printf("open failed %lu\n", GetLastError()); return 1; }

    BYTE buf[64] = {};
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD n = 0;
    BOOL ok = ReadFile(h, buf, sizeof(buf), nullptr, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        WaitForSingleObject(ov.hEvent, 1000);
        ok = GetOverlappedResult(h, &ov, &n, FALSE);
    }
    printf("read ok=%d bytes=%lu\n", ok, n);
    printf("raw:");
    for (DWORD i = 0; i < (n < 12 ? n : 12); ++i) printf(" %02X", buf[i]);
    printf("\n");

    bool pass = ok && n >= 64 && buf[0] == 0x01 && buf[1] == 0x11 && buf[2] == 0x22 &&
                buf[3] == 0x33 && buf[4] == 0x44 && buf[5] == 0xA8 && buf[6] == 0xFF &&
                buf[7] == 0x03 && buf[8] == 0x55 && buf[9] == 0xAA;
    printf("layout test: %s\n", pass ? "PASS" : "FAIL");

    CloseHandle(ov.hEvent);
    CloseHandle(h);
    remove(c, t);
    tfree(t);
    disconnect(c);
    vfree(c);
    return pass ? 0 : 1;
}
