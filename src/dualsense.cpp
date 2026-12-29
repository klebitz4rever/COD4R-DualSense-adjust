// DualSense HID device layer: open, read input, drive rumble/lightbar/triggers,
// plus optional 40 Hz audio-haptics on the DualSense 4-channel render endpoint.
#include "dsh.h"
#include <setupapi.h>
#include <hidclass.h>
#include <hidsdi.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cstdarg>
#include <cstdio>
#include <cmath>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "ole32.lib")

static const USHORT DS_VID = 0x054C;
static const USHORT DS_PID = 0x0CE6;
static const USHORT DS_EDGE_PID = 0x0DF2;

static int Clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

void DualSense::SetVibration(WORD left, WORD right) {
    rumbleLeft_.store(left, std::memory_order_relaxed);
    rumbleRight_.store(right, std::memory_order_relaxed);
    if (wake_) SetEvent(wake_);
}

void DualSense::SetLightbar(BYTE r, BYTE g, BYTE b) {
    lbR_.store(r, std::memory_order_relaxed);
    lbG_.store(g, std::memory_order_relaxed);
    lbB_.store(b, std::memory_order_relaxed);
    if (wake_) SetEvent(wake_);
}

bool DualSense::Start() {
    if (started_.exchange(true)) return true;
    stop_ = false;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stopEv_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    inputEv_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wake_ || !stopEv_ || !inputEv_) return false;
    lbR_ = (BYTE)Clamp255(g_cfg.lightR);
    lbG_ = (BYTE)Clamp255(g_cfg.lightG);
    lbB_ = (BYTE)Clamp255(g_cfg.lightB);
    CreateThread(nullptr, 0, &DualSense::ReaderThunk, this, 0, nullptr);
    CreateThread(nullptr, 0, &DualSense::WriterThunk, this, 0, nullptr);
    if (g_cfg.audioHaptics) CreateThread(nullptr, 0, &DualSense::AudioThunk, this, 0, nullptr);
    return true;
}

void DualSense::Stop() {
    if (!started_.exchange(false)) return;
    stop_ = true;
    if (stopEv_) SetEvent(stopEv_);
    if (wake_) SetEvent(wake_);
    if (inputEv_) SetEvent(inputEv_);
    {
        std::lock_guard<std::mutex> lock(devMutex_);
        if (device_ != INVALID_HANDLE_VALUE) CancelIoEx(device_, nullptr);
    }
    Sleep(250);
    {
        std::lock_guard<std::mutex> lock(devMutex_);
        DisconnectLocked();
    }
    if (wake_) CloseHandle(wake_);
    if (stopEv_) CloseHandle(stopEv_);
    if (inputEv_) CloseHandle(inputEv_);
    wake_ = stopEv_ = inputEv_ = nullptr;
}

DWORD WINAPI DualSense::ReaderThunk(LPVOID p) {
    static_cast<DualSense*>(p)->ReaderLoop();
    return 0;
}
DWORD WINAPI DualSense::WriterThunk(LPVOID p) {
    static_cast<DualSense*>(p)->WriterLoop();
    return 0;
}
DWORD WINAPI DualSense::AudioThunk(LPVOID p) {
    static_cast<DualSense*>(p)->AudioLoop();
    return 0;
}

HANDLE DualSense::OpenDeviceLocked() {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr,
                                       DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;

    HANDLE found = INVALID_HANDLE_VALUE;
    for (DWORD i = 0; found == INVALID_HANDLE_VALUE; ++i) {
        SP_DEVICE_INTERFACE_DATA did = { sizeof(did) };
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &did)) break;
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &need, nullptr);
        if (!need) continue;
        auto* detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)malloc(need);
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &did, detail, need, &need, nullptr)) {
            free(detail);
            continue;
        }
        HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            HIDD_ATTRIBUTES attr = { sizeof(attr) };
            bool match = false;
            if (HidD_GetAttributes(h, &attr)) {
                match = (attr.VendorID == DS_VID &&
                         (attr.ProductID == DS_PID || attr.ProductID == DS_EDGE_PID));
            }
            if (match) {
                PHIDP_PREPARSED_DATA pp = nullptr;
                HIDP_CAPS caps = {};
                bool capsOk = false;
                if (HidD_GetPreparsedData(h, &pp) && pp) {
                    if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
                        capsOk = (caps.UsagePage == 0x01 && caps.Usage == 0x05 &&
                                  caps.InputReportByteLength >= 64 &&
                                  caps.OutputReportByteLength >= 48);
                    }
                    HidD_FreePreparsedData(pp);
                }
                if (capsOk) {
                    outReportLen_ = caps.OutputReportByteLength;
                    if (outReportLen_ < 48) outReportLen_ = 48;
                    if (outReportLen_ > 64) outReportLen_ = 64;
                    Log("DualSense opened: %04X:%04X in=%u out=%u",
                        attr.VendorID, attr.ProductID, caps.InputReportByteLength,
                        (unsigned)outReportLen_);
                    found = h;
                } else {
                    Log("DualSense candidate rejected: page=%04X usage=%04X in=%u out=%u",
                        caps.UsagePage, caps.Usage, caps.InputReportByteLength,
                        caps.OutputReportByteLength);
                    CloseHandle(h);
                }
            } else {
                CloseHandle(h);
            }
        }
        free(detail);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

void DualSense::DisconnectLocked() {
    if (device_ != INVALID_HANDLE_VALUE) {
        CloseHandle(device_);
        device_ = INVALID_HANDLE_VALUE;
    }
    if (connected_.exchange(false)) Log("DualSense disconnected");
}

void DualSense::ReaderLoop() {
    BYTE buf[128];
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    while (!stop_) {
        HANDLE h = INVALID_HANDLE_VALUE;
        {
            std::lock_guard<std::mutex> lock(devMutex_);
            if (device_ == INVALID_HANDLE_VALUE) device_ = OpenDeviceLocked();
            h = device_;
            if (h != INVALID_HANDLE_VALUE) connected_ = true;
        }
        if (h == INVALID_HANDLE_VALUE || !connected_) {
            WaitForSingleObject(stopEv_, 1000);
            continue;
        }

        ResetEvent(ov.hEvent);
        BOOL ok = ReadFile(h, buf, sizeof(buf), nullptr, &ov);
        DWORD err = ok ? ERROR_SUCCESS : GetLastError();
        if (!ok && err != ERROR_IO_PENDING) {
            std::lock_guard<std::mutex> lock(devMutex_);
            DisconnectLocked();
            continue;
        }
        DWORD n = 0;
        bool done = false;
        while (!done && !stop_) {
            DWORD w = WaitForSingleObject(ov.hEvent, 200);
            if (w == WAIT_OBJECT_0) done = true;
            else if (w != WAIT_TIMEOUT) break;
        }
        if (!done) {
            CancelIoEx(h, &ov);
            WaitForSingleObject(ov.hEvent, 500);
            std::lock_guard<std::mutex> lock(devMutex_);
            DisconnectLocked();
            continue;
        }
        if (!GetOverlappedResult(h, &ov, &n, FALSE)) {
            std::lock_guard<std::mutex> lock(devMutex_);
            DisconnectLocked();
            continue;
        }
        if (n >= 64 && buf[0] == 0x01) {
            DsInput in;
            in.lx = buf[1];
            in.ly = buf[2];
            in.rx = buf[3];
            in.ry = buf[4];
            in.l2 = buf[5];
            in.r2 = buf[6];
            in.btn0 = buf[8];
            in.btn1 = buf[9];
            in.btn2 = buf[10];
            {
                std::lock_guard<std::mutex> lock(inputMutex_);
                latest_ = in;
                hasInput_ = true;
            }
            reportCount_.fetch_add(1, std::memory_order_relaxed);
            SetEvent(inputEv_);
        }
    }
    if (ov.hEvent) CloseHandle(ov.hEvent);
}

bool DualSense::WaitInput(DWORD ms) {
    if (!inputEv_) return false;
    return WaitForSingleObject(inputEv_, ms) == WAIT_OBJECT_0;
}

bool DualSense::CopyInput(DsInput& out) {
    std::lock_guard<std::mutex> lock(inputMutex_);
    if (!hasInput_) return false;
    out = latest_;
    return true;
}

// 11-byte trigger effect block: mode + 10 parameter bytes.
static void FillTrigger(BYTE* dst, int mode, int start, int end, int strength, int freq) {
    memset(dst, 0, 11);
    switch (mode) {
    case 1: // feedback
        dst[0] = 0x01;
        dst[1] = (BYTE)Clamp255(start);
        dst[2] = (BYTE)Clamp255(strength);
        break;
    case 2: // weapon
        if (end <= start) end = start + 1;
        dst[0] = 0x02;
        dst[1] = (BYTE)Clamp255(start);
        dst[2] = (BYTE)Clamp255(end);
        dst[3] = (BYTE)Clamp255(strength);
        break;
    case 3: // auto / vibration
        dst[0] = 0x06;
        dst[1] = (BYTE)Clamp255(freq);
        dst[2] = (BYTE)Clamp255(strength);
        dst[3] = (BYTE)Clamp255(start);
        break;
    default:
        dst[0] = 0x00;
        break;
    }
}

bool DualSense::SendReport() {
    BYTE rep[64] = {};
    DWORD len = outReportLen_;
    rep[0] = 0x02;
    rep[1] = 0x01 | 0x04 | 0x08;  // compatible rumble + both trigger motors
    rep[2] = 0x40;                // rumble decay control

    WORD l = rumbleLeft_.load(std::memory_order_relaxed);
    WORD r = rumbleRight_.load(std::memory_order_relaxed);
    int amp = g_cfg.vibScale;
    if (amp < 0) amp = 0;
    if (amp > 200) amp = 200;
    int leftOut = (int)((l * 255ULL) / 65535ULL);
    int rightOut = (int)((r * 255ULL) / 65535ULL);
    leftOut = leftOut * amp / 100;
    rightOut = rightOut * amp / 100;
    rep[3] = (BYTE)Clamp255(rightOut);
    rep[4] = (BYTE)Clamp255(leftOut);
    rep[37] = 0x00;

    if (g_cfg.lightbar) {
        rep[2] |= 0x04;  // lightbar control enable
        rep[45] = lbR_.load(std::memory_order_relaxed);
        rep[46] = lbG_.load(std::memory_order_relaxed);
        rep[47] = lbB_.load(std::memory_order_relaxed);
    }

    // Adaptive trigger effects are position-gated approximations (game gives no
    // weapon/fire state). L2/R2 raw values come from the DualSense report.
    int rtMode = 0, ltMode = 0;
    if (g_cfg.trigger) {
        DsInput in;
        bool has = CopyInput(in);
        BYTE r2 = has ? in.r2 : 0;
        BYTE l2 = has ? in.l2 : 0;
        static bool rtHeld = true, ltHeld = true;
        if (g_cfg.triggerGate > 0) {
            int on = g_cfg.triggerGate + 10;
            int off = g_cfg.triggerGate > 10 ? g_cfg.triggerGate - 10 : 0;
            if (r2 >= on) rtHeld = true;
            else if (r2 <= off) rtHeld = false;
            if (l2 >= on) ltHeld = true;
            else if (l2 <= off) ltHeld = false;
        } else {
            rtHeld = ltHeld = true;
        }
        rtMode = rtHeld ? g_cfg.rightMode : 0;
        ltMode = ltHeld ? g_cfg.leftMode : 0;
    }
    FillTrigger(rep + 11, rtMode, g_cfg.rightStart, g_cfg.rightEnd,
                g_cfg.rightStrength, g_cfg.rightFreq);
    FillTrigger(rep + 22, ltMode, g_cfg.leftStart, g_cfg.leftEnd,
                g_cfg.leftStrength, g_cfg.leftFreq);
    return WriteRaw(rep, len);
}

bool DualSense::WriteRaw(const BYTE* data, DWORD len) {
    std::lock_guard<std::mutex> lock(devMutex_);
    if (device_ == INVALID_HANDLE_VALUE) return false;
    if (HidD_SetOutputReport(device_, (PVOID)data, len)) return true;
    DWORD err = GetLastError();
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) return false;
    OVERLAPPED ov = {};
    ov.hEvent = ev;
    DWORD written = 0;
    BOOL ok = WriteFile(device_, data, len, &written, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ev, 50) == WAIT_OBJECT_0) {
            ok = GetOverlappedResult(device_, &ov, &written, FALSE);
        } else {
            CancelIoEx(device_, &ov);
            ok = FALSE;
        }
    }
    if (!ok) {
        DWORD err2 = GetLastError();
        static std::atomic<unsigned> fails{ 0 };
        if (fails.fetch_add(1) < 10)
            Log("output report failed: set=%lu write=%lu len=%lu", err, err2, len);
    }
    CloseHandle(ev);
    return ok != FALSE;
}

void DualSense::WriterLoop() {
    int lastL = -1, lastR = -1, lastLbR = -1, lastLbG = -1, lastLbB = -1;
    ULONGLONG lastSend = 0;
    while (!stop_) {
        WaitForSingleObject(wake_, 8);
        if (stop_) break;
        if (!connected_.load(std::memory_order_relaxed)) continue;

        int l = rumbleLeft_.load(std::memory_order_relaxed);
        int r = rumbleRight_.load(std::memory_order_relaxed);
        int lbR = lbR_.load(std::memory_order_relaxed);
        int lbG = lbG_.load(std::memory_order_relaxed);
        int lbB = lbB_.load(std::memory_order_relaxed);
        if (!g_cfg.vibration) {
            l = 0;
            r = 0;
        }
        ULONGLONG now = NowMs();
        bool changed = (l != lastL || r != lastR ||
                        lbR != lastLbR || lbG != lastLbG || lbB != lastLbB);
        // Trigger mode changes are detected inside SendReport; keep the
        // keepalive cadence conservative so effects survive without game input.
        ULONGLONG keepalive = (l || r) ? 16 : 500;
        if (!changed && lastSend && now - lastSend < keepalive) continue;

        if (SendReport()) {
            lastL = l;
            lastR = r;
            lastLbR = lbR;
            lastLbG = lbG;
            lastLbB = lbB;
            lastSend = now;
        } else {
            lastSend = now;
        }
    }
}

// ---------------- audio haptics (40 Hz) ----------------

static bool IsFloatFormat(const WAVEFORMATEX* wf) {
    if (!wf) return false;
    if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (wf->wFormatTag != WAVE_FORMAT_EXTENSIBLE || wf->cbSize < 22) return false;
    auto* ext = (const WAVEFORMATEXTENSIBLE*)wf;
    GUID f = ext->SubFormat;
    static const GUID kFloat = { 0x00000003, 0x0000, 0x0010,
                                 { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
    return IsEqualGUID(f, kFloat);
}

void DualSense::AudioLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!stop_) {
        IMMDeviceEnumerator* enumerator = nullptr;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      IID_PPV_ARGS(&enumerator));
        if (FAILED(hr)) {
            Sleep(1000);
            continue;
        }
        IMMDevice* device = nullptr;
        bool bound = false;
        IMMDeviceCollection* col = nullptr;
        if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) && col) {
            UINT count = 0;
            col->GetCount(&count);
            for (UINT i = 0; i < count && !bound; ++i) {
                IMMDevice* cand = nullptr;
                if (FAILED(col->Item(i, &cand)) || !cand) continue;
                IPropertyStore* props = nullptr;
                std::wstring name;
                if (SUCCEEDED(cand->OpenPropertyStore(STGM_READ, &props)) && props) {
                    PROPVARIANT v;
                    PropVariantInit(&v);
                    if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) &&
                        v.vt == VT_LPWSTR && v.pwszVal) {
                        name = v.pwszVal;
                    }
                    PropVariantClear(&v);
                    props->Release();
                }
                if (name.find(L"DualSense") != std::wstring::npos) {
                    device = cand;
                    bound = true;
                } else {
                    cand->Release();
                }
            }
            col->Release();
        }
        if (!bound || !device) {
            static std::atomic<unsigned> once{ 0 };
            if (once.fetch_add(1) == 0) Log("audio haptics: DualSense render endpoint not found");
            enumerator->Release();
            Sleep(1000);
            continue;
        }

        IAudioClient* client = nullptr;
        IAudioRenderClient* render = nullptr;
        WAVEFORMATEX* mix = nullptr;
        UINT32 bufFrames = 0;
        bool started = false;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client)) &&
            client && SUCCEEDED(client->GetMixFormat(&mix)) && mix && mix->nChannels == 4 &&
            SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 500000, 0, mix, nullptr)) &&
            SUCCEEDED(client->GetBufferSize(&bufFrames)) &&
            SUCCEEDED(client->GetService(IID_PPV_ARGS(&render)))) {
            if (SUCCEEDED(client->Start())) {
                started = true;
                audioActive_ = true;
                Log("audio haptics: started ch=%u rate=%u frames=%u", mix->nChannels,
                    mix->nSamplesPerSec, bufFrames);
            }
        } else {
            static std::atomic<unsigned> once{ 0 };
            if (once.fetch_add(1) == 0) Log("audio haptics: init failed");
        }

        if (started && render && mix) {
            const int rate = (int)mix->nSamplesPerSec;
            const bool isFloat = IsFloatFormat(mix);
            const int bytesPerSample = mix->wBitsPerSample / 8;
            const int frameBytes = mix->nBlockAlign;
            double phase = 0.0;
            double step = 2.0 * 3.14159265358979323846 *
                          (double)(g_cfg.vibFreq > 0 ? g_cfg.vibFreq : 40) / (double)rate;
            while (!stop_) {
                UINT32 padding = 0;
                if (FAILED(client->GetCurrentPadding(&padding))) break;
                UINT32 avail = bufFrames - padding;
                if (avail == 0) {
                    Sleep(4);
                    continue;
                }
                BYTE* data = nullptr;
                if (FAILED(render->GetBuffer(avail, &data)) || !data) break;
                double left = rumbleLeft_.load(std::memory_order_relaxed) / 65535.0;
                double right = rumbleRight_.load(std::memory_order_relaxed) / 65535.0;
                if (!g_cfg.vibration) { left = right = 0.0; }
                if (g_cfg.vibScale > 0) {
                    left *= g_cfg.vibScale / 100.0;
                    right *= g_cfg.vibScale / 100.0;
                }
                for (UINT32 f = 0; f < avail; ++f) {
                    double square = (phase < 3.14159265358979323846) ? 1.0 : -1.0;
                    phase += step;
                    if (phase >= 2.0 * 3.14159265358979323846) phase -= 2.0 * 3.14159265358979323846;
                    BYTE* frame = data + (size_t)f * frameBytes;
                    for (int ch = 0; ch < 4; ++ch) {
                        double v = (ch == 2) ? square * left : ((ch == 3) ? square * right : 0.0);
                        if (isFloat && bytesPerSample == 4) {
                            ((float*)frame)[ch] = (float)v;
                        } else if (bytesPerSample == 2) {
                            ((short*)frame)[ch] = (short)(v * 32767.0);
                        }
                    }
                }
                render->ReleaseBuffer(avail, 0);
                Sleep(4);
            }
            audioActive_ = false;
            client->Stop();
        }

        if (render) render->Release();
        if (client) client->Release();
        if (mix) CoTaskMemFree(mix);
        device->Release();
        enumerator->Release();
        if (!stop_) Sleep(1000);
    }
    CoUninitialize();
}
