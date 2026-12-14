// Minimal smoke test for the xinput1_3 proxy DLL
#include <windows.h>
#include <stdio.h>

#pragma pack(push, 1)
typedef struct {
    WORD  wButtons;
    BYTE  bLeftTrigger;
    BYTE  bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
} GP;
typedef struct {
    DWORD pkt;
    GP    gp;
} ST;
#pragma pack(pop)

typedef DWORD(WINAPI* PFN_GET)(DWORD, ST*);
typedef DWORD(WINAPI* PFN_SET)(DWORD, WORD*, WORD*);

int wmain(int argc, wchar_t** argv) {
    const wchar_t* dll = argc > 1 ? argv[1] : L"xinput1_3.dll";
    HMODULE h = LoadLibraryW(dll);
    if (!h) {
        wprintf(L"LoadLibrary failed: %lu\n", GetLastError());
        return 1;
    }
    PFN_GET get = (PFN_GET)GetProcAddress(h, MAKEINTRESOURCEA(2));
    PFN_SET set = (PFN_SET)GetProcAddress(h, MAKEINTRESOURCEA(3));
    if (!get || !set) {
        wprintf(L"GetProcAddress failed: %lu\n", GetLastError());
        return 1;
    }
    wprintf(L"DLL loaded, polling XInputGetState(0)...\n");
    for (int i = 0; i < 20; ++i) {
        ST s = {0};
        DWORD r = get(0, &s);
        wprintf(L"[%2d] ret=%lu pkt=%lu btn=0x%04X LT=%3u RT=%3u LX=%6d LY=%6d RX=%6d RY=%6d\n",
                i, r, s.pkt, s.gp.wButtons, s.gp.bLeftTrigger, s.gp.bRightTrigger,
                s.gp.sThumbLX, s.gp.sThumbLY, s.gp.sThumbRX, s.gp.sThumbRY);
        Sleep(200);
    }
    if (argc > 2) {
        WORD l = (WORD)_wtoi(argv[2]);
        WORD rr = (WORD)_wtoi(argv[3]);
        wprintf(L"XInputSetState(0, %u, %u)\n", l, rr);
        set(0, &l, &rr);
        Sleep(2000);
        WORD z = 0;
        set(0, &z, &z);
    }
    FreeLibrary(h);
    return 0;
}
