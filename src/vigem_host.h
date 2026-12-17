// Minimal ViGEmClient wrapper: exposes one virtual DualShock 4 HID device.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

typedef PVOID PVIGEM_CLIENT;
typedef PVOID PVIGEM_TARGET;
typedef ULONG VIGEM_ERROR;

struct Ds4Report {
    BYTE lx;
    BYTE ly;
    BYTE rx;
    BYTE ry;
    USHORT buttons;
    BYTE special;
    BYTE trigL;
    BYTE trigR;
};

struct Ds4LightbarColor {
    BYTE r, g, b;
};

// large/small motor values are 0..255 as delivered by the game's DS4 output report.
typedef void (*Ds4OutputCb)(BYTE largeMotor, BYTE smallMotor, Ds4LightbarColor color, void* user);

typedef void (CALLBACK* Ds4NotifyFn)(PVIGEM_CLIENT, PVIGEM_TARGET, unsigned char,
                                     unsigned char, Ds4LightbarColor, PVOID);

class VirtualDs4 {
public:
    bool Start(USHORT pid, Ds4OutputCb cb, void* user);
    void Stop();
    bool Update(const Ds4Report& report);
    bool IsAttached() const { return attached_; }
    const char* LastError() const { return lastError_; }
    unsigned Notifications() const { return notifications_; }

private:
    bool Resolve();
    static void CALLBACK StaticNotify(PVIGEM_CLIENT client, PVIGEM_TARGET target,
                                      unsigned char largeMotor, unsigned char smallMotor,
                                      Ds4LightbarColor color, PVOID user);
    void OnNotify(unsigned char largeMotor, unsigned char smallMotor, Ds4LightbarColor color);

    HMODULE module_ = nullptr;
    PVIGEM_CLIENT client_ = nullptr;
    PVIGEM_TARGET target_ = nullptr;
    bool attached_ = false;
    char lastError_[192] = {};
    Ds4OutputCb userCb_ = nullptr;
    void* user_ = nullptr;
    unsigned notifications_ = 0;

    PVIGEM_CLIENT (*pAlloc_)() = nullptr;
    VIGEM_ERROR (*pConnect_)(PVIGEM_CLIENT) = nullptr;
    void (*pDisconnect_)(PVIGEM_CLIENT) = nullptr;
    void (*pFree_)(PVIGEM_CLIENT) = nullptr;
    PVIGEM_TARGET (*pDs4Alloc_)() = nullptr;
    VIGEM_ERROR (*pAdd_)(PVIGEM_CLIENT, PVIGEM_TARGET) = nullptr;
    VIGEM_ERROR (*pRemove_)(PVIGEM_CLIENT, PVIGEM_TARGET) = nullptr;
    void (*pTargetFree_)(PVIGEM_TARGET) = nullptr;
    VIGEM_ERROR (*pUpdate_)(PVIGEM_CLIENT, PVIGEM_TARGET, Ds4Report) = nullptr;
    void (*pSetPid_)(PVIGEM_TARGET, USHORT) = nullptr;
    VIGEM_ERROR (*pRegisterNotify_)(PVIGEM_CLIENT, PVIGEM_TARGET, Ds4NotifyFn, PVOID) = nullptr;
    VIGEM_ERROR (*pUnregisterNotify_)(PVIGEM_TARGET, Ds4NotifyFn) = nullptr;
};
