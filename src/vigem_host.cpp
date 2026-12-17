#include "vigem_host.h"
#include "dsh.h"
#include <cstdio>

static const VIGEM_ERROR VIGEM_OK = 0x20000000UL;

// ViGEmClient.dll is embedded as a resource so the patch stays two files
// (xinput1_3.dll + dualsense_ds4.ini). On first use it is unpacked next to the
// user profile, then loaded from there.
#define IDR_VIGEMCLIENT 101

static std::wstring ExtractDir() {
    wchar_t base[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    std::wstring root = (n > 0 && n < MAX_PATH) ? std::wstring(base, n) : ExeDir();
    std::wstring dir = PathJoin(root, L"COD4R-DualSense");
    if (CreateDirectoryW(dir.c_str(), nullptr)) return dir;
    DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS) return dir;
    Log("CreateDirectory(%ls) failed %lu", dir.c_str(), err);

    // Fall back to TEMP, which is always writable.
    wchar_t tmp[MAX_PATH] = {};
    DWORD tn = GetEnvironmentVariableW(L"TEMP", tmp, MAX_PATH);
    if (tn > 0 && tn < MAX_PATH) {
        std::wstring tdir = PathJoin(std::wstring(tmp, tn), L"COD4R-DualSense");
        if (CreateDirectoryW(tdir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS)
            return tdir;
        Log("CreateDirectory(%ls) failed %lu", tdir.c_str(), GetLastError());
    }
    return ExeDir();
}

static HMODULE LoadVigemModule() {
    // Prefer a previously unpacked copy whose size matches the embedded blob.
    // Must resolve by address: the system xinput1_3.dll may be loaded in the
    // same process under the same base name, and GetModuleHandle would pick it.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(void*)&LoadVigemModule, &self);
    HRSRC res = self ? FindResourceW(self, MAKEINTRESOURCEW(IDR_VIGEMCLIENT),
                                    (LPCWSTR)RT_RCDATA)
                     : nullptr;
    if (!res) {
        Log("embedded vigemclient resource missing");
        return nullptr;
    }
    DWORD size = SizeofResource(self, res);
    HGLOBAL data = LoadResource(self, res);
    const void* bytes = data ? LockResource(data) : nullptr;
    if (!bytes || !size) {
        Log("embedded vigemclient resource unreadable");
        return nullptr;
    }

    std::wstring dir = ExtractDir();
    std::wstring path = PathJoin(dir, L"vigemclient.dll");
    bool needWrite = true;
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) &&
        fad.nFileSizeLow == size) {
        needWrite = false;
    }
    if (needWrite) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            Log("unpack: CreateFile(%ls) failed %lu", path.c_str(), GetLastError());
            // An old copy may be mapped by another process; use a unique name.
            path = PathJoin(dir, L"vigemclient_new.dll");
            h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        if (h == INVALID_HANDLE_VALUE) {
            Log("cannot unpack vigemclient.dll (error %lu)", GetLastError());
            return nullptr;
        }
        DWORD written = 0;
        BOOL ok = WriteFile(h, bytes, size, &written, nullptr);
        CloseHandle(h);
        if (!ok || written != size) {
            Log("cannot write vigemclient.dll (error %lu)", GetLastError());
            return nullptr;
        }
    }
    HMODULE mod = LoadLibraryW(path.c_str());
    if (!mod) Log("LoadLibrary(%ls) failed %lu", path.c_str(), GetLastError());
    return mod;
}

bool VirtualDs4::Resolve() {
    module_ = LoadVigemModule();
    if (!module_) {
        snprintf(lastError_, sizeof(lastError_), "vigemclient runtime unavailable");
        return false;
    }
    pAlloc_ = (decltype(pAlloc_))GetProcAddress(module_, "vigem_alloc");
    pConnect_ = (decltype(pConnect_))GetProcAddress(module_, "vigem_connect");
    pDisconnect_ = (decltype(pDisconnect_))GetProcAddress(module_, "vigem_disconnect");
    pFree_ = (decltype(pFree_))GetProcAddress(module_, "vigem_free");
    pDs4Alloc_ = (decltype(pDs4Alloc_))GetProcAddress(module_, "vigem_target_ds4_alloc");
    pAdd_ = (decltype(pAdd_))GetProcAddress(module_, "vigem_target_add");
    pRemove_ = (decltype(pRemove_))GetProcAddress(module_, "vigem_target_remove");
    pTargetFree_ = (decltype(pTargetFree_))GetProcAddress(module_, "vigem_target_free");
    pUpdate_ = (decltype(pUpdate_))GetProcAddress(module_, "vigem_target_ds4_update");
    pSetPid_ = (decltype(pSetPid_))GetProcAddress(module_, "vigem_target_set_pid");
    pRegisterNotify_ = (decltype(pRegisterNotify_))GetProcAddress(
        module_, "vigem_target_ds4_register_notification");
    pUnregisterNotify_ = (decltype(pUnregisterNotify_))GetProcAddress(
        module_, "vigem_target_ds4_unregister_notification");
    if (!pAlloc_ || !pConnect_ || !pDisconnect_ || !pFree_ || !pDs4Alloc_ || !pAdd_ ||
        !pRemove_ || !pTargetFree_ || !pUpdate_) {
        snprintf(lastError_, sizeof(lastError_), "vigemclient.dll missing required exports");
        return false;
    }
    return true;
}

void CALLBACK VirtualDs4::StaticNotify(PVIGEM_CLIENT client, PVIGEM_TARGET target,
                                       unsigned char largeMotor, unsigned char smallMotor,
                                       Ds4LightbarColor color, PVOID user) {
    (void)client;
    (void)target;
    auto* self = (VirtualDs4*)user;
    if (self) self->OnNotify(largeMotor, smallMotor, color);
}

void VirtualDs4::OnNotify(unsigned char largeMotor, unsigned char smallMotor,
                          Ds4LightbarColor color) {
    ++notifications_;
    if (userCb_) userCb_(largeMotor, smallMotor, color, user_);
}

bool VirtualDs4::Start(USHORT pid, Ds4OutputCb cb, void* user) {
    userCb_ = cb;
    user_ = user;
    notifications_ = 0;
    if (!Resolve()) return false;
    if (!pRegisterNotify_) {
        snprintf(lastError_, sizeof(lastError_), "notification exports unavailable");
        return false;
    }

    client_ = pAlloc_();
    if (!client_) {
        snprintf(lastError_, sizeof(lastError_), "vigem_alloc failed");
        return false;
    }
    VIGEM_ERROR e = pConnect_(client_);
    if (e != VIGEM_OK) {
        snprintf(lastError_, sizeof(lastError_),
                 "vigem_connect failed 0x%08lX (ViGEmBus driver missing or not running?)",
                 (unsigned long)e);
        pFree_(client_);
        client_ = nullptr;
        return false;
    }

    target_ = pDs4Alloc_();
    if (!target_) {
        snprintf(lastError_, sizeof(lastError_), "vigem_target_ds4_alloc failed");
        Stop();
        return false;
    }
    if (pSetPid_) pSetPid_(target_, pid);
    e = pAdd_(client_, target_);
    if (e != VIGEM_OK) {
        snprintf(lastError_, sizeof(lastError_), "vigem_target_add failed 0x%08lX",
                 (unsigned long)e);
        Stop();
        return false;
    }
    attached_ = true;

    e = pRegisterNotify_(client_, target_, &VirtualDs4::StaticNotify, this);
    if (e != VIGEM_OK) {
        Log("warning: DS4 output notification registration failed 0x%08lX", (unsigned long)e);
    }
    return true;
}

void VirtualDs4::Stop() {
    if (target_ && pUnregisterNotify_) pUnregisterNotify_(target_, &VirtualDs4::StaticNotify);
    if (client_ && target_ && pRemove_) pRemove_(client_, target_);
    if (target_ && pTargetFree_) pTargetFree_(target_);
    if (client_) {
        if (pDisconnect_) pDisconnect_(client_);
        if (pFree_) pFree_(client_);
    }
    target_ = nullptr;
    client_ = nullptr;
    attached_ = false;
}

bool VirtualDs4::Update(const Ds4Report& report) {
    if (!attached_ || !client_ || !target_ || !pUpdate_) return false;
    return pUpdate_(client_, target_, report) == VIGEM_OK;
}
